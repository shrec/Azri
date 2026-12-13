// Tests of `judge --probe` (bench/ai/suites.hpp, card OWN-3): the classification of a probe
// case (a sanitizer report wins over the message), the summary line, the pytest argv, the
// results of probe node ids, the command line, and both refusals (a suite without probe/, a
// step without its reference). Real judgements: a fake local suite whose probe fails with
// known messages, the azri-objgraph reference on steps 1-3, a python program with one case
// per class, and a C++ use-after-free under --sanitize address. `probe self-test` runs the
// probe's selftest.py. Every path the judge uses holds a space; files live under
// `.scratch/ai_probe_test-*` of the source tree, removed when each case ends.
//
// This file is its own executable (azri_probe_tests, ctest azri_tests_probe). Its main runs
// the `probe judge*` and `probe self-test*` cases only when `<python> -c "import pytest"`
// works; otherwise it prints why, runs the other cases and exits with skip_return_code.

#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest.h>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ai/files.hpp"
#include "ai/lang.hpp"
#include "ai/process.hpp"
#include "ai/suites.hpp"
#include "scratch_dir.hpp"

namespace {

namespace fs = std::filesystem;
using azri::ai::CaseResult;
using azri::ai::ProbeClass;

constexpr int skip_return_code = 77;  // the SKIP_RETURN_CODE of ctest azri_tests_probe
const std::string objgraph_suite = AZRI_SOURCE_DIR "/bench/ai/suites/azri-objgraph";
const std::string objgraph_reference =
    AZRI_SOURCE_DIR "/bench/ai/problems/azri-objgraph/solutions/checkpoint_1/objgraph.py";

std::string slash(const fs::path& path) {
    return azri::ai::slash_path(path);
}

void write(const fs::path& path, std::string_view text) {
    fs::create_directories(path.parent_path());
    REQUIRE(azri::ai::write_file(path, text));
}

// A probe shaped like the real one (its options, one test per seed) whose seeds fail with
// fixed messages: 2-4 with a class word, 5 without one.
const std::string fake_conftest = R"py(import pytest


def pytest_addoption(parser):
    parser.addoption("--entrypoint", action="store", required=True)
    parser.addoption("--checkpoint", action="store", required=True)
    parser.addoption("--probe-seeds", action="store", type=int, required=True)


def pytest_generate_tests(metafunc):
    if "seed" in metafunc.fixturenames:
        seeds = metafunc.config.getoption("--probe-seeds")
        metafunc.parametrize("seed", range(1, seeds + 1))
)py";

const std::string fake_probe = R"py(import pytest

MESSAGES = {
    2: "MISMATCH stdout line 1: expected 'a', got 'b'",
    3: "CRASH exit code 3",
    4: "EXCEPTION exit code 1: 'RuntimeError: x'",
    5: "the reference failed on seed 5",
}


def test_probe(seed):
    if seed in MESSAGES:
        pytest.fail(MESSAGES[seed])
)py";

// The local suite "echo-probe" (2 steps) in the source tree, under a path with a space: the
// reference of checkpoint 1 only, and probe/ once add_probe() wrote it.
struct ProbeFixture {
    azri_test::ScratchDir scratch{"ai_probe_test"};
    fs::path root = scratch.path() / "with space";
    fs::path suite_dir = root / "suites" / "echo-probe";
    fs::path problem = root / "echo problem";
    fs::path scratch_dir = root / "scratch dir";
    std::string local = slash(problem.lexically_relative(fs::path(AZRI_SOURCE_DIR)));

    ProbeFixture() {
        write(problem / "solutions" / "checkpoint_1" / "echoer.py", "print('hi')\n");
        write(suite_dir / "suite.json", "{\"id\": \"echo-probe\", \"local\": \"" + local +
                                            "\", \"command\": \"echoer\", \"steps\": 2}\n");
    }
    void add_probe() const {
        write(problem / "probe" / "conftest.py", fake_conftest);
        write(problem / "probe" / "test_probe.py", fake_probe);
    }
};

struct Output {
    int code = 0;
    std::string out;
    std::string err;
};

Output judge(const std::vector<std::string>& args) {
    const std::vector<std::string_view> views(args.begin(), args.end());
    std::ostringstream out;
    std::ostringstream err;
    Output result;
    result.code = azri::ai::judge_main(views, out, err);
    result.out = out.str();
    result.err = err.str();
    return result;
}

// --suite, --scratch and --step, then `more`.
std::vector<std::string> judge_args(const fs::path& suite_dir, const fs::path& scratch,
                                    std::string_view step, const std::vector<std::string>& more) {
    std::vector<std::string> args{"--suite",   slash(suite_dir), "--scratch",
                                  slash(scratch), "--step",       std::string(step)};
    args.insert(args.end(), more.begin(), more.end());
    return args;
}

CaseResult case_result(bool passed, std::string reason, std::string sanitizer = {}) {
    CaseResult result;
    result.name = "test_probe.py::test_probe[1]";
    result.passed = passed;
    result.reason = std::move(reason);
    result.sanitizer = std::move(sanitizer);
    return result;
}

std::string summary(std::string_view head, std::string_view counts) {
    return std::string(head) + " probe: " + std::string(counts) + "\n";
}

// Why the judging cases cannot run here: no Python, or one that cannot import pytest.
std::optional<std::string> pytest_missing() {
    const azri::ai::Toolchain tools = azri::ai::default_toolchain();
    if (tools.python.empty()) {
        return std::string("no Python interpreter was found at configure time");
    }
    const std::string python = azri::ai::path_utf8(tools.python);
    azri::ai::Environment environment;
    environment.emplace_back("PYTHONDONTWRITEBYTECODE", "1");
    const azri::ai::ProcessResult probe = azri::ai::run_process(
        {python, "-c", "import pytest"}, {}, {}, std::chrono::seconds(60), environment);
    if (probe.exit_code == 0) {
        return std::nullopt;
    }
    return python + " -c \"import pytest\" failed (exit " + std::to_string(probe.exit_code) +
           "): " + azri::ai::cut(probe.err, 500);
}

}  // namespace

TEST_CASE("probe classifies a case by its sanitizer report, its pass or its class word") {
    using azri::ai::probe_class;
    CHECK(probe_class(case_result(true, "")) == ProbeClass::ok);
    CHECK(probe_class(case_result(true, "skipped")) == ProbeClass::ok);
    const std::vector<std::pair<std::string, ProbeClass>> classed{
        {"failed: Failed: MISMATCH stdout line 2: expected '1#1', got '1#2'", ProbeClass::mismatch},
        {"failed: Failed: CRASH exit code 3221225477", ProbeClass::crash},
        {"failed: Failed: PANIC 'panic[AZ-P0002]: main.azr:1:1-1:2: index'", ProbeClass::panic},
        {"failed: Failed: EXCEPTION exit code 1: 'KeyError: 3'", ProbeClass::exception},
        {"failed: Failed: TIMEOUT no exit within 10 s", ProbeClass::timeout},
        {"failed: AssertionError: TIMEOUT any one name before the word", ProbeClass::timeout},
        {"failed: MISMATCH without a prefix", ProbeClass::mismatch},
        {"failed: Failed: CRASH", ProbeClass::crash},
    };
    for (const auto& [reason, kind] : classed) {
        INFO(reason);
        CHECK(probe_class(case_result(false, reason)) == kind);
    }
    // A sanitizer report wins over any message, also over a pass.
    const std::string report = "==7==ERROR: AddressSanitizer: heap-use-after-free";
    CHECK(probe_class(case_result(false, "sanitizer: AddressSanitizer: heap-use-after-free",
                                  report)) == ProbeClass::sanitizer);
    CHECK(probe_class(case_result(false, "failed: Failed: MISMATCH x", report)) ==
          ProbeClass::sanitizer);
    CHECK(probe_class(case_result(true, "", report)) == ProbeClass::sanitizer);
    // Without a class word the failure is not the program's.
    for (const std::string reason :
         {"failed", "failed: Failed: the reference failed on seed 3", "failed: Failed: mismatch",
          "failed: two words: MISMATCH", "failed: Failed: MISMATCHED x", "sanitizer: x"}) {
        INFO(reason);
        CHECK_FALSE(probe_class(case_result(false, reason)).has_value());
    }
}

TEST_CASE("probe counts every case and prints the summary line") {
    azri::ai::SuiteJudgement judgement;
    std::vector<CaseResult>& results = judgement.evaluation.results;
    results = {case_result(true, ""), case_result(true, ""),
               case_result(false, "failed: Failed: MISMATCH a"),
               case_result(false, "failed: Failed: CRASH b"),
               case_result(false, "sanitizer: c", "report"),
               case_result(false, "failed: Failed: PANIC d"),
               case_result(false, "failed: Failed: EXCEPTION e"),
               case_result(false, "failed: Failed: TIMEOUT f")};
    std::string unclassified;
    const std::optional<azri::ai::ProbeCounts> counts =
        azri::ai::count_probe(judgement, unclassified);
    REQUIRE(counts.has_value());
    CHECK(unclassified.empty());
    CHECK(azri::ai::probe_summary("azri-objgraph", 3, "cpp", *counts) + "\n" ==
          summary("azri-objgraph step 3 cpp", "cases 8, ok 2, mismatch 1, crash 1, sanitizer 1, "
                                              "panic 1, exception 1, timeout 1"));
    CHECK(azri::ai::probe_summary("s", 1, "reference", azri::ai::ProbeCounts{}) ==
          "s step 1 reference probe: cases 0, ok 0, mismatch 0, crash 0, sanitizer 0, panic 0, "
          "exception 0, timeout 0");

    results.push_back(case_result(false, "failed: Failed: the reference failed"));
    results.back().name = "test_probe.py::test_probe[9]";
    CHECK_FALSE(azri::ai::count_probe(judgement, unclassified).has_value());
    CHECK(unclassified == "test_probe.py::test_probe[9]: failed: Failed: the reference failed");
}

TEST_CASE("probe runs probe/test_probe.py alone with --probe-seeds after --checkpoint") {
    const ProbeFixture fixture;
    fixture.add_probe();
    std::string error;
    const std::optional<azri::ai::Suite> suite = azri::ai::load_suite(fixture.suite_dir, error);
    INFO(error);
    REQUIRE(suite.has_value());
    azri::ai::JudgeRequest request;
    request.suite = *suite;
    request.step = 1;
    request.reference = true;
    request.probe = 3;
    request.eval_dir = fixture.root / "eval dir";
    request.tools = azri::ai::default_toolchain();
    const std::string eval = slash(fs::absolute(request.eval_dir));
    const std::string problem =
        slash(fs::absolute(azri::ai::suite_problem_dir(request.suite, request.data)));
    const std::vector<std::string> argv{azri::ai::path_utf8(request.tools.python),
                                        "-m",
                                        "pytest",
                                        problem + "/probe/test_probe.py",
                                        "--entrypoint",
                                        azri::ai::entrypoint_text(
                                            azri::ai::judge_entry_argv(request)),
                                        "--checkpoint",
                                        "checkpoint_1",
                                        "--probe-seeds",
                                        "3",
                                        "-p",
                                        "no:cacheprovider",
                                        "-p",
                                        "azri_judge",
                                        "--basetemp",
                                        eval + "/pytest-tmp",
                                        "-q"};
    CHECK(azri::ai::judge_pytest_argv(request) == argv);
}

TEST_CASE("probe reads probe node ids as cases of the step judged") {
    azri::ai::JudgeRequest request;
    request.step = 3;
    request.probe = 2;
    const std::string passed = R"({"nodeid": "test_probe.py::test_probe[1]", "outcome": )"
                               R"("passed", "markers": [], "longrepr": "", "sanitizer": ""})";
    const std::string failed =
        R"({"nodeid": "test_probe.py::test_probe[2]", "outcome": "failed", "markers": [], )"
        R"("longrepr": "def test_probe():\nE       Failed: CRASH exit code 3", "sanitizer": ""})";
    azri::ai::SuiteJudgement judgement;
    const std::optional<std::string> reason =
        azri::ai::read_judge_results(passed + "\n" + failed + "\n", request, judgement);
    INFO(reason.value_or(""));
    REQUIRE_FALSE(reason.has_value());
    REQUIRE(judgement.tests.size() == 2);
    CHECK(judgement.tests[0].checkpoint == 3);
    CHECK(judgement.tests[1].checkpoint == 3);
    CHECK(judgement.evaluation.results[1].reason == "failed: Failed: CRASH exit code 3");
    CHECK(azri::ai::probe_class(judgement.evaluation.results[1]) == ProbeClass::crash);

    // In probe mode a test of another file is a malformed results file.
    const std::string other =
        R"({"nodeid": "test_checkpoint_1.py::test_x", "outcome": "passed", "markers": [], )"
        R"("longrepr": "", "sanitizer": ""})";
    azri::ai::SuiteJudgement rejected;
    CHECK(azri::ai::read_judge_results(other, request, rejected).value_or("") ==
          "results.jsonl line 1: test 'test_checkpoint_1.py::test_x' is not in test_probe.py");
}

TEST_CASE("probe command line refuses a --probe that is not an integer in 1..10000") {
    for (const std::vector<std::string>& more :
         {std::vector<std::string>{"--probe", "0"}, std::vector<std::string>{"--probe", "x"},
          std::vector<std::string>{"--probe", "10001"}, std::vector<std::string>{"--probe", "-1"}}) {
        std::vector<std::string> args{"--suite", "x", "--step", "1", "--reference"};
        args.insert(args.end(), more.begin(), more.end());
        const Output output = judge(args);
        INFO(more[1]);
        CHECK(output.code == 2);
        CHECK(output.out.empty());
        CHECK(output.err.starts_with("azri_ai_bench: --probe needs an integer in 1..10000\n"));
        CHECK(output.err.find("[--probe <n>]") != std::string::npos);
    }
    const Output twice =
        judge({"--suite", "x", "--step", "1", "--reference", "--probe", "1", "--probe", "2"});
    CHECK(twice.code == 2);
    CHECK(twice.err.starts_with("azri_ai_bench: option '--probe' is given twice\n"));
}

TEST_CASE("probe refuses a suite without probe/ and a step without its reference, by name") {
    const ProbeFixture fixture;
    const Output no_probe =
        judge(judge_args(fixture.suite_dir, fixture.scratch_dir, "1", {"--reference", "--probe", "2"}));
    CHECK(no_probe.code == 2);
    CHECK(no_probe.out.empty());
    CHECK(no_probe.err == "echo-probe step 1: no probe/\n");

    fixture.add_probe();
    const std::string missing = "echo-probe step 2: no solutions/checkpoint_2/echoer.py\n";
    const Output reference =
        judge(judge_args(fixture.suite_dir, fixture.scratch_dir, "2", {"--reference", "--probe", "2"}));
    CHECK(reference.code == 2);
    CHECK(reference.err == missing);
    // A program is compared with the reference too, so it is refused the same way.
    const fs::path program = fixture.root / "program";
    write(program / "main.py", "print('hi')\n");
    const Output python = judge(judge_args(fixture.suite_dir, fixture.scratch_dir, "2",
                                           {"--lang", "python", "--program", slash(program),
                                            "--probe", "2"}));
    CHECK(python.code == 2);
    CHECK(python.err == missing);
    CHECK_FALSE(fs::exists(fixture.scratch_dir));
}

TEST_CASE("probe judge prints the FAIL lines and the counts of a fake probe") {
    const ProbeFixture fixture;
    fixture.add_probe();
    const Output output =
        judge(judge_args(fixture.suite_dir, fixture.scratch_dir, "1", {"--reference", "--probe", "4"}));
    INFO(output.err);
    CHECK(output.code == 1);
    CHECK(output.out.starts_with("FAIL test_probe.py::test_probe[2] [core] failed: "));
    CHECK(output.out.find("MISMATCH stdout line 1: expected 'a', got 'b'\n") != std::string::npos);
    CHECK(output.out.find("\nFAIL test_probe.py::test_probe[3] [core] failed: ") !=
          std::string::npos);
    CHECK(output.out.find("\nFAIL test_probe.py::test_probe[4] [core] failed: ") !=
          std::string::npos);
    CHECK(output.out.ends_with(summary("\necho-probe step 1 reference",
                                       "cases 4, ok 1, mismatch 1, crash 1, sanitizer 0, panic 0, "
                                       "exception 1, timeout 0")));
    CHECK(output.err.empty());

    // A failure without a class word is a harness error, never a program's count.
    const Output harness =
        judge(judge_args(fixture.suite_dir, fixture.scratch_dir, "1", {"--reference", "--probe", "5"}));
    CHECK(harness.code == 2);
    CHECK(harness.out.empty());
    CHECK(harness.err.starts_with("harness error: a probe case failed without a class word: "
                                  "test_probe.py::test_probe[5]: failed: "));
    CHECK_FALSE(fs::exists(fixture.scratch_dir));
}

TEST_CASE("probe judge finds the azri-objgraph reference ok on steps 1-3") {
    const azri_test::ScratchDir scratch("ai_probe_test");
    for (const std::string step : {"1", "2", "3"}) {
        const Output output = judge(judge_args(objgraph_suite, scratch.path() / "scratch dir",
                                               step, {"--reference", "--probe", "5"}));
        INFO(output.out);
        INFO(output.err);
        CHECK(output.code == 0);
        CHECK(output.out == summary("azri-objgraph step " + step + " reference",
                                    "cases 5, ok 5, mismatch 0, crash 0, sanitizer 0, panic 0, "
                                    "exception 0, timeout 0"));
    }
}

TEST_CASE("probe judge gives a python program one case of every class it can show") {
    // The seed comment of each script picks the behaviour: 1 runs the reference, 2 prints a
    // wrong line, 3 raises, 4 exits 3, 5 writes an AZRI panic report and exits 4, 6 hangs.
    const azri_test::ScratchDir scratch("ai_probe_test");
    const fs::path program = scratch.path() / "python program";
    write(program / "main.py", R"py(import io
import os
import runpy
import sys
import time

REFERENCE = r")py" + objgraph_reference + R"py("
data = sys.stdin.buffer.read()
seed = int(data.split(b"\n", 1)[0].split()[3])
if seed == 2:
    sys.stdout.write("1#1\n")
elif seed == 3:
    raise RuntimeError("probe fixture")
elif seed == 4:
    sys.stdout.flush()
    os._exit(3)
elif seed == 5:
    sys.stderr.write("panic[AZ-P0002]: main.azr:1:1-1:2: index out of bounds\n")
    sys.exit(4)
elif seed == 6:
    time.sleep(30)
else:
    sys.stdin = io.TextIOWrapper(io.BytesIO(data))
    sys.argv = [REFERENCE]
    runpy.run_path(REFERENCE, run_name="__main__")
)py");
    const Output output =
        judge(judge_args(objgraph_suite, scratch.path() / "scratch dir", "1",
                         {"--lang", "python", "--program", slash(program), "--probe", "6"}));
    INFO(output.out);
    INFO(output.err);
    CHECK(output.code == 1);
    for (const std::string_view word : {"MISMATCH", "EXCEPTION", "CRASH", "PANIC", "TIMEOUT"}) {
        INFO(word);
        CHECK(output.out.find(std::string(word) + " ") != std::string::npos);
    }
    CHECK(output.out.ends_with(summary("\nazri-objgraph step 1 python",
                                       "cases 6, ok 1, mismatch 1, crash 1, sanitizer 0, panic 1, "
                                       "exception 1, timeout 1")));
}

TEST_CASE("probe judge counts a C++ use-after-free as sanitizer whatever its message") {
    const azri_test::ScratchDir scratch("ai_probe_test");
    const fs::path program = scratch.path() / "cpp program";
    write(program / "main.cpp", R"cpp(#include <cstdio>
#include <vector>

int main() {
    while (std::getchar() != EOF) {
    }
    std::vector<int> values{1, 2, 3};
    int& first = values[0];
    for (int i = 0; i < 100; ++i) {
        values.push_back(i);
    }
    volatile int sink = first;  // reads the freed first buffer
    (void)sink;
    return 0;
}
)cpp");
    const Output output = judge(judge_args(
        objgraph_suite, scratch.path() / "scratch dir", "1",
        {"--lang", "cpp", "--program", slash(program), "--sanitize", "address", "--probe", "1"}));
    INFO(output.out);
    INFO(output.err);
    CHECK(output.code == 1);
    CHECK(output.out.starts_with("FAIL test_probe.py::test_probe[1] [core] sanitizer: "
                                 "AddressSanitizer: heap-use-after-free"));
    CHECK(output.out.ends_with(summary("\nazri-objgraph step 1 cpp",
                                       "cases 1, ok 0, mismatch 0, crash 0, sanitizer 1, panic 0, "
                                       "exception 0, timeout 0")));
}

TEST_CASE("probe self-test: the generator is deterministic and the references agree") {
    const azri::ai::Toolchain tools = azri::ai::default_toolchain();
    azri::ai::Environment environment;
    environment.emplace_back("PYTHONDONTWRITEBYTECODE", "1");
    const azri::ai::ProcessResult run = azri::ai::run_process(
        {azri::ai::path_utf8(tools.python),
         AZRI_SOURCE_DIR "/bench/ai/problems/azri-objgraph/probe/selftest.py"},
        {}, {}, std::chrono::seconds(600), environment);
    INFO(run.out);
    INFO(run.err);
    CHECK(run.exit_code == 0);
    CHECK(run.out.find("selftest: ok") != std::string::npos);
}

int main(int argc, char** argv) {
    doctest::Context context(argc, argv);
    const std::optional<std::string> missing = pytest_missing();
    if (!missing) {
        return context.run();
    }
    std::cout << "azri_tests_probe: SKIP the `probe judge*` and `probe self-test*` cases: "
              << *missing << '\n'
              << std::flush;
    context.addFilter("test-case-exclude", "probe judge*,probe self-test*");
    const int result = context.run();
    if (context.shouldExit() || result != 0) {
        return result;
    }
    return skip_return_code;
}
