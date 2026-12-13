// Tests of the external pytest-judged suites (bench/ai/suites.hpp, card SCB-1): the tracked
// suite.json and every refusal of the loader, the not-fetched message, the pytest argv and
// environment, the command line, and real judgements of a fake fetched problem "echo" (2
// checkpoints, an SCB-shaped conftest) by its reference, by a python program with a carried
// failure, by a cpp program with a use-after-free with and without --sanitize address, and
// of a collection error. The local form (OWN-1): the tracked azri-objgraph suite and its
// reference on steps 1-3, a fake local suite's load, refusals and judgement. Every path the
// judge uses holds a space. Files live under `.scratch/ai_suites_test-*` of the source tree,
// removed when each case ends.
//
// This file is its own executable (azri_suites_tests, ctest azri_tests_suites). Its main runs
// the `suites judge*` cases only when `<python> -c "import pytest"` works; otherwise it prints
// why, runs the other cases and exits with skip_return_code (ctest SKIP_RETURN_CODE).

#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "ai/files.hpp"
#include "ai/lang.hpp"
#include "ai/process.hpp"
#include "ai/suites.hpp"
#include "scratch_dir.hpp"

namespace {

namespace fs = std::filesystem;
using azri::ai::JudgeFailure;
using azri::ai::Lang;

constexpr int skip_return_code = 77;  // the SKIP_RETURN_CODE of ctest azri_tests_suites
constexpr std::string_view commit = "0123456789abcdef0123456789abcdef01234567";

std::string slash(const fs::path& path) {
    return azri::ai::slash_path(path);
}

void write(const fs::path& path, std::string_view text) {
    fs::create_directories(path.parent_path());
    REQUIRE(azri::ai::write_file(path, text));
}

std::string suite_text(std::string_view id, std::string_view problem, int steps) {
    return "{\"id\": \"" + std::string(id) +
           "\", \"source\": \"https://example.invalid/echo\", \"commit\": \"" +
           std::string(commit) + "\", \"problem\": \"" + std::string(problem) +
           "\", \"command\": \"echoer\", \"steps\": " + std::to_string(steps) + "}\n";
}

// The shape of an SCB conftest: required --entrypoint and --checkpoint, and the entrypoint
// split by POSIX shlex.
const std::string conftest = R"py(import shlex

import pytest


def pytest_addoption(parser):
    parser.addoption("--entrypoint", action="store", required=True)
    parser.addoption("--checkpoint", action="store", required=True)


@pytest.fixture
def entrypoint_argv(request):
    return shlex.split(request.config.getoption("--entrypoint"))


@pytest.fixture
def checkpoint(request):
    return request.config.getoption("--checkpoint")
)py";

const std::string tests_1 = R"py(import subprocess

import pytest


def run(argv, args, cwd):
    return subprocess.run(argv + args, capture_output=True, text=True, cwd=cwd, timeout=10)


def test_echo_word(entrypoint_argv, tmp_path):
    result = run(entrypoint_argv, ["hello"], tmp_path)
    assert result.returncode == 0
    assert result.stdout == "hello\n"


@pytest.mark.functionality
def test_echo_two(entrypoint_argv, tmp_path):
    result = run(entrypoint_argv, ["a", "b"], tmp_path)
    assert result.stdout == "a b\n"
)py";

const std::string tests_2 = R"py(import subprocess


def test_upper(entrypoint_argv, tmp_path):
    result = subprocess.run(entrypoint_argv + ["--upper", "hi"], capture_output=True,
                            text=True, cwd=tmp_path, timeout=10)
    assert result.stdout == "HI\n"


def test_checkpoint_name(checkpoint):
    assert checkpoint == "checkpoint_2"
)py";

const std::string echoer_1 = "import sys\n\nprint(\" \".join(sys.argv[1:]))\n";

const std::string echoer_2 = R"py(import sys

args = sys.argv[1:]
if args and args[0] == "--upper":
    print(" ".join(args[1:]).upper())
else:
    print(" ".join(args))
)py";

// Right at checkpoint 2 but joins two words with a comma: breaks a checkpoint-1 test.
const std::string carried_python = R"py(import sys

args = sys.argv[1:]
if args and args[0] == "--upper":
    print(" ".join(args[1:]).upper())
elif len(args) > 1:
    print(",".join(args))
else:
    print(" ".join(args))
)py";

// Right at both checkpoints; with --upper it then reads the freed first buffer of a vector
// that grew (the dangling reference of ai_sanitize_test.cpp), after its output is flushed.
const std::string dangling_cpp = R"cpp(#include <cctype>
#include <cstdio>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    const bool upper = argc > 1 && std::string(argv[1]) == "--upper";
    std::string line;
    for (int i = upper ? 2 : 1; i < argc; ++i) {
        if (!line.empty()) {
            line += ' ';
        }
        line += argv[i];
    }
    for (char& c : line) {
        if (upper) {
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }
    }
    std::printf("%s\n", line.c_str());
    std::fflush(stdout);
    if (upper) {
        std::vector<int> values{1, 2, 3};
        int& first = values[0];
        for (int i = 0; i < 100; ++i) {
            values.push_back(i);
        }
        volatile int sink = first;  // reads the freed first buffer
        (void)sink;
    }
    return 0;
}
)cpp";

// The fetched data of `problem` below `data`: the conftest, the echo tests of both checkpoints
// (a test_checkpoint_1.py with a syntax error when `broken`), the specs and the solutions.
void write_problem(const fs::path& data, std::string_view problem, bool broken) {
    const fs::path dir = data / std::string(commit) / std::string(problem);
    write(dir / "tests" / "conftest.py", conftest);
    write(dir / "tests" / "test_checkpoint_1.py", broken ? "def broken(:\n" : tests_1);
    write(dir / "tests" / "test_checkpoint_2.py", tests_2);
    write(dir / "checkpoint_1.md", "# Checkpoint 1\n");
    write(dir / "checkpoint_2.md", "# Checkpoint 2\n");
    write(dir / "solutions" / "checkpoint_1" / "echoer.py", echoer_1);
    write(dir / "solutions" / "checkpoint_2" / "echoer.py", echoer_2);
}

struct Fixture {
    azri_test::ScratchDir scratch{"ai_suites_test"};
    fs::path root = scratch.path() / "with space";
    fs::path suite_dir = root / "suites" / "echo-suite";
    fs::path data = root / "data dir";
    fs::path problem = data / std::string(commit) / "echo";
    fs::path eval = root / "eval dir";
    fs::path scratch_dir = root / "scratch dir";

    Fixture() {
        write(suite_dir / "suite.json", suite_text("echo-suite", "echo", 2));
        write_problem(data, "echo", false);
    }
};

azri::ai::JudgeRequest judge_request(const Fixture& fixture, std::size_t step) {
    std::string error;
    const std::optional<azri::ai::Suite> suite = azri::ai::load_suite(fixture.suite_dir, error);
    INFO(error);
    REQUIRE(suite.has_value());
    azri::ai::JudgeRequest request;
    request.suite = *suite;
    request.step = step;
    request.data = fixture.data;
    request.eval_dir = fixture.eval;
    request.tools = azri::ai::default_toolchain();
    return request;
}

// A local-form suite.json of "echo-local" (2 steps): `local` is the raw JSON of its value and
// `extra` goes before the closing brace.
std::string local_text(std::string_view local, std::string_view extra = "") {
    return "{\"id\": \"echo-local\", \"local\": " + std::string(local) +
           ", \"command\": \"echoer\", \"steps\": 2" + std::string(extra) + "}\n";
}

// The local suite "echo-local": its problem directory lies in the source tree (as a local
// suite's must), under a path with a space, and holds checkpoint 1 only.
struct LocalFixture {
    azri_test::ScratchDir scratch{"ai_suites_test"};
    fs::path root = scratch.path() / "with space";
    fs::path suite_dir = root / "suites" / "echo-local";
    fs::path problem = root / "echo problem";
    fs::path eval = root / "eval dir";
    std::string local = slash(problem.lexically_relative(fs::path(AZRI_SOURCE_DIR)));

    LocalFixture() {
        write(problem / "tests" / "conftest.py", conftest);
        write(problem / "tests" / "test_checkpoint_1.py", tests_1);
        write(problem / "checkpoint_1.md", "# Checkpoint 1\n");
        write(problem / "solutions" / "checkpoint_1" / "echoer.py", echoer_1);
        write(suite_dir / "suite.json", local_text(quoted()));
    }
    std::string quoted() const { return "\"" + local + "\""; }
};

// The reference of step `step` of the local suite in `suite_dir`, judged in `eval`.
azri::ai::JudgeRequest local_request(const fs::path& suite_dir, const fs::path& eval,
                                     std::size_t step) {
    std::string error;
    const std::optional<azri::ai::Suite> suite = azri::ai::load_suite(suite_dir, error);
    INFO(error);
    REQUIRE(suite.has_value());
    azri::ai::JudgeRequest request;
    request.suite = *suite;
    request.step = step;
    request.reference = true;
    request.eval_dir = eval;
    request.tools = azri::ai::default_toolchain();
    return request;
}

// Every entry below `dir`, relative and sorted.
std::vector<std::string> tree(const fs::path& dir) {
    std::vector<std::string> entries;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(dir)) {
        entries.push_back(slash(entry.path().lexically_relative(dir)));
    }
    std::sort(entries.begin(), entries.end());
    return entries;
}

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

// --suite, --data, --scratch and --step of `fixture`, then `more`.
std::vector<std::string> judge_args(const Fixture& fixture, const fs::path& suite_dir,
                                    const fs::path& data, std::string_view step,
                                    const std::vector<std::string>& more) {
    std::vector<std::string> args{"--suite",   slash(suite_dir),
                                  "--data",    slash(data),
                                  "--scratch", slash(fixture.scratch_dir),
                                  "--step",    std::string(step)};
    args.insert(args.end(), more.begin(), more.end());
    return args;
}

std::optional<std::string> variable(const azri::ai::Environment& environment,
                                    std::string_view name) {
    for (const auto& entry : environment) {
        if (entry.first == name) {
            return entry.second;
        }
    }
    return std::nullopt;
}

std::vector<std::string> failing_names(const azri::ai::SuiteJudgement& judgement) {
    std::vector<std::string> names;
    for (const azri::ai::CaseResult& result : judgement.evaluation.results) {
        if (!result.passed) {
            names.push_back(result.name);
        }
    }
    return names;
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

TEST_CASE("suites load the tracked SlopCodeBench suites") {
    struct Tracked {
        std::string_view id, problem, command;
        std::size_t steps = 0;
        bool reads_stdin = false;
    };
    const std::vector<Tracked> tracked{
        {"scb-circuit_eval", "circuit_eval", "circopt", 8, false},
        {"scb-etl_pipeline", "etl_pipeline", "etl_pipeline", 5, true},
        {"scb-log_query", "log_query", "logql", 5, false}};
    for (const Tracked& expected : tracked) {
        INFO(expected.id);
        std::string error;
        const std::optional<azri::ai::Suite> suite = azri::ai::load_suite(
            azri::ai::utf8_path(std::string(AZRI_SOURCE_DIR "/bench/ai/suites/") +
                                std::string(expected.id)),
            error);
        INFO(error);
        REQUIRE(suite.has_value());
        CHECK(suite->id == expected.id);
        CHECK(suite->source == "https://github.com/gabeorlanski/scb-problems");
        CHECK(suite->commit == "9cd9ca3a51c3d3e2a99d2488a25baf73a2204451");
        CHECK(suite->problem == expected.problem);
        CHECK(suite->command == expected.command);
        CHECK(suite->steps == expected.steps);
        CHECK(suite->reads_stdin == expected.reads_stdin);
        CHECK(suite->local.empty());
    }
}

TEST_CASE("suites refuse every shape violation of suite.json with its path and reason") {
    const azri_test::ScratchDir scratch("ai_suites_test");
    const fs::path dir = scratch.path() / "echo-suite";
    const fs::path file = dir / "suite.json";
    const std::string where = slash(file) + ": ";
    std::string error;
    CHECK_FALSE(azri::ai::load_suite(dir, error).has_value());
    CHECK(error == where + "cannot read the file");

    const std::string good = suite_text("echo-suite", "echo", 2);
    write(file, good);
    REQUIRE(azri::ai::load_suite(dir, error).has_value());
    const auto replaced = [&good](std::string_view from, std::string_view to) {
        std::string text = good;
        const std::size_t at = text.find(from);
        REQUIRE(at != std::string::npos);
        text.replace(at, from.size(), to);
        return text;
    };
    const std::string upper_commit = "0123456789ABCDEF0123456789abcdef01234567";
    const std::vector<std::pair<std::string, std::string>> refused{
        {"[1]\n", "not a JSON object"},
        {replaced("\"steps\": 2}", "\"steps\": 2, \"extra\": 1}"), "unknown key 'extra'"},
        {replaced("\"command\": \"echoer\", ", ""), "missing key 'command'"},
        {replaced("\"problem\": \"echo\"", "\"problem\": 3"), "key 'problem' is not a string"},
        {replaced("\"steps\": 2", "\"steps\": \"2\""), "key 'steps' is not an integer"},
        {replaced("\"steps\": 2", "\"steps\": 2.0"), "key 'steps' is not an integer"},
        {replaced("\"id\": \"echo-suite\"", "\"id\": \"other\""),
         "id 'other' is not the directory name 'echo-suite'"},
        {replaced("https://", "http://"),
         "source 'http://example.invalid/echo' is not an https URL"},
        {replaced(commit, upper_commit),
         "commit '" + upper_commit + "' is not 40 lowercase hex digits"},
        {replaced(commit, "0123abc"), "commit '0123abc' is not 40 lowercase hex digits"},
        {replaced("\"problem\": \"echo\"", "\"problem\": \"a/b\""),
         "problem 'a/b' is not a plain name"},
        {replaced("\"command\": \"echoer\"", "\"command\": \"..\""),
         "command '..' is not a plain name"},
        {replaced("\"steps\": 2", "\"steps\": 0"), "steps 0 is outside 1..16"},
        {replaced("\"steps\": 2", "\"steps\": 17"), "steps 17 is outside 1..16"},
        {replaced("\"steps\": 2}", "\"steps\": 2, \"stdin\": 1}"), "key 'stdin' is not a boolean"},
        {replaced("\"steps\": 2}", "\"steps\": 2, \"stdin\": \"true\"}"),
         "key 'stdin' is not a boolean"},
    };
    for (const auto& [text, reason] : refused) {
        INFO(text);
        write(file, text);
        error.clear();
        CHECK_FALSE(azri::ai::load_suite(dir, error).has_value());
        CHECK(error == where + reason);
    }
    const std::vector<std::string> malformed{
        "{", replaced("\"steps\": 2", "\"steps\": 2, \"steps\": 3")};  // a duplicate key
    for (const std::string& text : malformed) {
        INFO(text);
        write(file, text);
        CHECK_FALSE(azri::ai::load_suite(dir, error).has_value());
        CHECK(error.starts_with(where + "not JSON: "));
    }

    // The optional "stdin": absent is false; a boolean is taken as given.
    write(file, good);
    const std::optional<azri::ai::Suite> absent = azri::ai::load_suite(dir, error);
    REQUIRE(absent.has_value());
    CHECK_FALSE(absent->reads_stdin);
    for (const bool flag : {true, false}) {
        const std::string value = flag ? "true" : "false";
        write(file, replaced("\"steps\": 2}", "\"steps\": 2, \"stdin\": " + value + "}"));
        const std::optional<azri::ai::Suite> given = azri::ai::load_suite(dir, error);
        INFO(error);
        REQUIRE(given.has_value());
        CHECK(given->reads_stdin == flag);
    }
}

TEST_CASE("suites report a suite that is not fetched with the fetch command") {
    const Fixture fixture;
    const fs::path empty = fixture.root / "no data";
    const Output output =
        judge(judge_args(fixture, fixture.suite_dir, empty, "1", {"--reference"}));
    CHECK(output.code == 2);
    CHECK(output.out.empty());
    CHECK(output.err == "echo-suite: not fetched: run python bench/ai/fetch_suite.py " +
                            slash(fixture.suite_dir) + " " + slash(empty) + "\n");
    CHECK_FALSE(fs::exists(empty));
    CHECK_FALSE(fs::exists(fixture.scratch_dir));

    // One missing file of any step is enough.
    fs::remove(fixture.problem / "checkpoint_2.md");
    const azri::ai::JudgeRequest request = judge_request(fixture, 1);
    CHECK(azri::ai::missing_suite_file(request.suite, fixture.data).value_or("") ==
          fixture.problem / "checkpoint_2.md");
    const azri::ai::SuiteJudgement judgement = azri::ai::judge_suite(request);
    CHECK(judgement.failure == JudgeFailure::not_fetched);
    CHECK(judgement.error == "echo-suite: not fetched: run python bench/ai/fetch_suite.py " +
                                 slash(fixture.suite_dir) + " " + slash(fixture.data));
    CHECK_FALSE(fs::exists(fixture.eval));
}

TEST_CASE("suites quote the entrypoint for shlex and pass the contract's argv and environment") {
    CHECK(azri::ai::shell_quote("plain") == "'plain'");
    CHECK(azri::ai::shell_quote("it's") == "'it'\"'\"'s'");
    CHECK(azri::ai::entrypoint_text({"a b", "c"}) == "'a b' 'c'");

    const Fixture fixture;
    azri::ai::JudgeRequest request = judge_request(fixture, 2);
    request.lang = Lang::cpp;
    request.tools.sanitizers = {"address"};
    const std::string eval = slash(fs::absolute(fixture.eval));
    const std::string tests = slash(fs::absolute(fixture.problem / "tests"));
    CHECK(azri::ai::judge_entry_argv(request) == std::vector<std::string>{eval + "/program/main.exe"});
    const std::vector<std::string> argv{azri::ai::path_utf8(request.tools.python),
                                        "-m",
                                        "pytest",
                                        tests + "/test_checkpoint_1.py",
                                        tests + "/test_checkpoint_2.py",
                                        "--entrypoint",
                                        "'" + eval + "/program/main.exe'",
                                        "--checkpoint",
                                        "checkpoint_2",
                                        "-p",
                                        "no:cacheprovider",
                                        "-p",
                                        "azri_judge",
                                        "--basetemp",
                                        eval + "/pytest-tmp",
                                        "-q"};
    CHECK(azri::ai::judge_pytest_argv(request) == argv);

    const azri::ai::Environment sanitized = azri::ai::judge_environment(request);
    const std::string log_path = "log_path='" + eval + "/sanitizer/report'";
    CHECK(variable(sanitized, "ASAN_OPTIONS").value_or("") == log_path);
    CHECK(variable(sanitized, "UBSAN_OPTIONS").value_or("") == log_path);
    CHECK(variable(sanitized, "AZRI_JUDGE_SANITIZER_DIR").value_or("") == eval + "/sanitizer");
    CHECK(variable(sanitized, "AZRI_JUDGE_OUT").value_or("") == eval + "/results.jsonl");
    CHECK(variable(sanitized, "PYTHONDONTWRITEBYTECODE").value_or("") == "1");
    CHECK(variable(sanitized, "PYTHONPATH").value_or("") ==
          slash(fs::absolute(azri::ai::utf8_path(AZRI_SOURCE_DIR "/bench/ai/pytest"))));

    // Without sanitizers, and for any language but cpp, no sanitizer variable is set.
    request.tools.sanitizers.clear();
    CHECK_FALSE(variable(azri::ai::judge_environment(request), "ASAN_OPTIONS").has_value());
    request.tools.sanitizers = {"address", "undefined"};
    request.lang = Lang::python;
    const azri::ai::Environment python = azri::ai::judge_environment(request);
    CHECK_FALSE(variable(python, "ASAN_OPTIONS").has_value());
    CHECK_FALSE(variable(python, "AZRI_JUDGE_SANITIZER_DIR").has_value());
    const std::string interpreter = slash(request.tools.python);
    CHECK(azri::ai::judge_entry_argv(request) ==
          std::vector<std::string>{interpreter, eval + "/program/main.py"});
    request.lang = Lang::azri;
    CHECK(azri::ai::judge_entry_argv(request) ==
          std::vector<std::string>{slash(request.tools.azri), "run", eval + "/program/main.azr"});
    request.reference = true;
    CHECK(azri::ai::judge_entry_argv(request) ==
          std::vector<std::string>{interpreter, eval + "/program/echoer.py"});
}

TEST_CASE("suites command line refuses bad usage with the judge usage") {
    const auto refused = [](const std::vector<std::string>& args, std::string_view reason) {
        const Output output = judge(args);
        INFO(output.err);
        CHECK(output.code == 2);
        CHECK(output.out.empty());
        CHECK(output.err.starts_with("azri_ai_bench: " + std::string(reason) + "\n"));
        CHECK(output.err.find("usage: azri_ai_bench judge") != std::string::npos);
    };
    refused({"--step", "1"}, "judge needs --suite and --step");
    refused({"--suite", "x", "--step", "0", "--reference"}, "--step needs a positive integer");
    refused({"--suite", "x", "--step", "1"}, "judge needs --lang and --program, or --reference");
    refused({"--suite", "x", "--step", "1", "--reference", "--lang", "python"},
            "--reference cannot be combined with --lang or --program");
    refused({"--suite", "x", "--step", "1", "--lang", "cobol", "--program", "p"},
            "unknown language 'cobol'");
    refused({"--suite", "x", "--step", "1", "--reference", "--sanitize", "address,leak"},
            "unknown sanitizer 'leak' (--sanitize takes address and undefined)");
    refused({"--suite", "x", "--step", "1", "--reference", "--reference"},
            "option '--reference' is given twice");
    refused({"--bogus", "1"}, "unknown option '--bogus'");
    refused({"--suite", "x", "--step"}, "option '--step' needs a value");

    // A load failure and a step outside the suite are errors (exit 2), not usage.
    const Fixture fixture;
    const Output missing = judge(judge_args(fixture, fixture.root / "nowhere", fixture.data, "1",
                                            {"--reference"}));
    CHECK(missing.code == 2);
    CHECK(missing.err == slash(fixture.root / "nowhere" / "suite.json") +
                             ": cannot read the file\n");
    const Output step =
        judge(judge_args(fixture, fixture.suite_dir, fixture.data, "3", {"--reference"}));
    CHECK(step.code == 2);
    CHECK(step.err == "step 3 is outside 1..2 of echo-suite\n");
}

TEST_CASE("suites judge the reference green without writing into the data directory") {
    const Fixture fixture;
    const std::vector<std::string> before = tree(fixture.data);
    const Output output =
        judge(judge_args(fixture, fixture.suite_dir, fixture.data, "2", {"--reference"}));
    INFO(output.err);
    CHECK(output.code == 0);
    CHECK(output.out ==
          "echo-suite step 2 reference: passed 4/4, core 3/3, carried 2/2, skipped 0, "
          "sanitizer 0\n");
    CHECK(output.err.empty());
    CHECK(tree(fixture.data) == before);
    CHECK_FALSE(fs::exists(fixture.scratch_dir));

    azri::ai::JudgeRequest request = judge_request(fixture, 1);
    request.reference = true;
    const azri::ai::SuiteJudgement judgement = azri::ai::judge_suite(request);
    INFO(judgement.error);
    REQUIRE(judgement.failure == JudgeFailure::none);
    REQUIRE(judgement.evaluation.build_ok);
    REQUIRE(judgement.evaluation.results.size() == 2);
    REQUIRE(judgement.tests.size() == 2);
    CHECK(judgement.evaluation.results[0].name == "test_checkpoint_1.py::test_echo_word");
    CHECK(judgement.evaluation.results[1].name == "test_checkpoint_1.py::test_echo_two");
    CHECK(judgement.evaluation.passed == 2);
    CHECK(azri::ai::is_core(judgement.tests[0]));
    CHECK(judgement.tests[1].markers == std::vector<std::string>{"functionality"});
    CHECK(judgement.tests[0].checkpoint == 1);
    CHECK(judgement.tests[1].checkpoint == 1);
    CHECK(azri::ai::count_suite(judgement, 1).carried_total == 0);
    CHECK(tree(fixture.data) == before);
}

TEST_CASE("suites judge a python program's carried failure by name") {
    const Fixture fixture;
    const std::vector<std::string> before = tree(fixture.data);
    const fs::path program = fixture.root / "python program";
    write(program / "main.py", carried_python);
    azri::ai::JudgeRequest request = judge_request(fixture, 2);
    request.lang = Lang::python;
    request.program = program;
    const azri::ai::SuiteJudgement judgement = azri::ai::judge_suite(request);
    INFO(judgement.error);
    REQUIRE(judgement.failure == JudgeFailure::none);
    REQUIRE(judgement.evaluation.build_ok);
    REQUIRE(judgement.evaluation.results.size() == 4);
    REQUIRE(judgement.tests.size() == 4);
    const std::string name = "test_checkpoint_1.py::test_echo_two";
    CHECK(failing_names(judgement) == std::vector<std::string>{name});
    CHECK(azri::ai::carried_failed(judgement, 2) == std::vector<std::string>{name});
    const azri::ai::CaseResult& failed = judgement.evaluation.results[1];
    CHECK(failed.name == name);
    CHECK(failed.reason.starts_with("failed: "));
    CHECK(judgement.tests[1].checkpoint == 1);
    CHECK(judgement.tests[1].markers == std::vector<std::string>{"functionality"});
    CHECK(judgement.tests[1].outcome == "failed");
    CHECK(judgement.tests[1].longrepr.find("a,b") != std::string::npos);
    CHECK(judgement.tests[2].checkpoint == 2);

    const Output output = judge(judge_args(fixture, fixture.suite_dir, fixture.data, "2",
                                           {"--lang", "python", "--program", slash(program)}));
    INFO(output.err);
    CHECK(output.code == 1);
    CHECK(output.out.starts_with("FAIL " + name + " [functionality] failed: "));
    CHECK(output.out.ends_with("\necho-suite step 2 python: passed 3/4, core 3/3, carried 1/2, "
                               "skipped 0, sanitizer 0\n"));
    CHECK(tree(fixture.data) == before);
}

TEST_CASE("suites judge a cpp use-after-free only under --sanitize address") {
    const Fixture fixture;
    const fs::path program = fixture.root / "cpp program";
    write(program / "main.cpp", dangling_cpp);
    azri::ai::JudgeRequest request = judge_request(fixture, 2);
    request.lang = Lang::cpp;
    request.program = program;
    request.tools.sanitizers = {"address"};
    const azri::ai::SuiteJudgement judgement = azri::ai::judge_suite(request);
    INFO(judgement.error);
    INFO(judgement.evaluation.build_output);
    REQUIRE(judgement.failure == JudgeFailure::none);
    REQUIRE(judgement.evaluation.build_ok);
    REQUIRE(judgement.evaluation.results.size() == 4);
    const std::string name = "test_checkpoint_2.py::test_upper";
    CHECK(failing_names(judgement) == std::vector<std::string>{name});
    const azri::ai::CaseResult& failed = judgement.evaluation.results[2];
    CHECK(failed.name == name);
    CHECK(failed.reason.starts_with("sanitizer: AddressSanitizer: heap-use-after-free"));
    CHECK(failed.sanitizer.find("heap-use-after-free") != std::string::npos);
    CHECK(failed.sanitizer.size() <= azri::ai::judge_text_limit);
    CHECK(judgement.tests[2].outcome == "passed");  // pytest saw the right stdout
    for (const azri::ai::CaseResult& result : judgement.evaluation.results) {
        if (result.name != name) {
            CHECK(result.sanitizer.empty());
        }
    }
    CHECK(azri::ai::count_suite(judgement, 2).sanitizer == 1);

    // Without --sanitize the same program passes and nothing mentions a sanitizer.
    const Output output = judge(judge_args(fixture, fixture.suite_dir, fixture.data, "2",
                                           {"--lang", "cpp", "--program", slash(program)}));
    INFO(output.err);
    CHECK(output.code == 0);
    CHECK(output.out == "echo-suite step 2 cpp: passed 4/4, core 3/3, carried 2/2, skipped 0, "
                        "sanitizer 0\n");
}

TEST_CASE("suites judge a collection error as a harness error, never as a program failure") {
    const Fixture fixture;
    const fs::path suite_dir = fixture.root / "suites" / "broken-suite";
    write(suite_dir / "suite.json", suite_text("broken-suite", "broken", 1));
    write_problem(fixture.data, "broken", true);
    const Output output =
        judge(judge_args(fixture, suite_dir, fixture.data, "1", {"--reference"}));
    INFO(output.err);
    CHECK(output.code == 2);
    CHECK(output.out.empty());
    CHECK(output.err.starts_with("harness error: pytest exited 2\n"));
    CHECK_FALSE(fs::exists(fixture.scratch_dir));
}

TEST_CASE("suites load the tracked local azri-objgraph suite") {
    std::string error;
    const std::optional<azri::ai::Suite> suite = azri::ai::load_suite(
        azri::ai::utf8_path(AZRI_SOURCE_DIR "/bench/ai/suites/azri-objgraph"), error);
    INFO(error);
    REQUIRE(suite.has_value());
    CHECK(suite->id == "azri-objgraph");
    CHECK(suite->local == "bench/ai/problems/azri-objgraph");
    CHECK(suite->command == "objgraph");
    CHECK(suite->steps == 6);
    CHECK(suite->reads_stdin);
    CHECK((suite->source.empty() && suite->commit.empty() && suite->problem.empty()));
    const fs::path unused = "no data";
    CHECK(slash(azri::ai::suite_problem_dir(*suite, unused)) ==
          slash(fs::path(AZRI_SOURCE_DIR) / "bench" / "ai" / "problems" / "azri-objgraph"));
    CHECK_FALSE(azri::ai::missing_suite_file(*suite, unused).has_value());
}

TEST_CASE("suites load a local suite.json and refuse its shape violations") {
    const LocalFixture fixture;
    const fs::path file = fixture.suite_dir / "suite.json";
    const std::string where = slash(file) + ": ";
    std::string error;
    const std::optional<azri::ai::Suite> absent = azri::ai::load_suite(fixture.suite_dir, error);
    INFO(error);
    REQUIRE(absent.has_value());
    CHECK(absent->local == fixture.local);
    CHECK(absent->command == "echoer");
    CHECK(absent->steps == 2);
    CHECK_FALSE(absent->reads_stdin);  // "stdin" absent
    CHECK(slash(azri::ai::suite_problem_dir(*absent, fixture.root / "no data")) ==
          slash(fixture.problem));
    CHECK_FALSE(azri::ai::missing_suite_file(*absent, fixture.root / "no data").has_value());
    write(file, local_text(fixture.quoted(), ", \"stdin\": true"));
    const std::optional<azri::ai::Suite> given = azri::ai::load_suite(fixture.suite_dir, error);
    REQUIRE(given.has_value());
    CHECK(given->reads_stdin);

    const auto not_relative = [](std::string_view text) {
        return "local '" + std::string(text) +
               "' is not a relative path of plain names joined by /";
    };
    const std::vector<std::pair<std::string, std::string>> refused{
        {local_text(fixture.quoted(), ", \"stdin\": 1"), "key 'stdin' is not a boolean"},
        {local_text(fixture.quoted(), ", \"stdin\": \"yes\""), "key 'stdin' is not a boolean"},
        {local_text(fixture.quoted(), ", \"source\": \"https://example.invalid/echo\""),
         "unknown key 'source'"},
        {"{\"id\": \"echo-local\", \"local\": \"x\", \"steps\": 2}\n", "missing key 'command'"},
        {local_text("3"), "key 'local' is not a string"},
        {local_text("\"../x\""), not_relative("../x")},
        {local_text("\"/x\""), not_relative("/x")},
        {local_text("\"a/./b\""), not_relative("a/./b")},
        {local_text("\"\""), not_relative("")},
        {local_text("\"bench/ai/no such problem\""),
         "local directory 'bench/ai/no such problem' does not exist"},
    };
    for (const auto& [text, reason] : refused) {
        INFO(text);
        write(file, text);
        error.clear();
        CHECK_FALSE(azri::ai::load_suite(fixture.suite_dir, error).has_value());
        CHECK(error == where + reason);
    }
}

TEST_CASE("suites judge a local suite from its directory and refuse a step without its tests") {
    const LocalFixture fixture;
    const std::vector<std::string> before = tree(fixture.problem);
    azri::ai::JudgeRequest request = local_request(fixture.suite_dir, fixture.eval, 1);
    request.data = fixture.root / "no data";  // a local suite never reads it
    const azri::ai::SuiteJudgement judgement = azri::ai::judge_suite(request);
    INFO(judgement.error);
    REQUIRE(judgement.failure == JudgeFailure::none);
    CHECK(judgement.evaluation.results.size() == 2);
    CHECK(judgement.evaluation.passed == 2);
    CHECK(tree(fixture.problem) == before);
    CHECK_FALSE(fs::exists(request.data));

    request.step = 2;  // within the suite's 2 steps, but test_checkpoint_2.py is not written
    const azri::ai::SuiteJudgement missing = azri::ai::judge_suite(request);
    CHECK(missing.failure == JudgeFailure::refused);
    CHECK(missing.error == "echo-local step 2: no tests/test_checkpoint_2.py");
}

TEST_CASE("suites judge the azri-objgraph reference green on steps 1-3") {
    const azri_test::ScratchDir scratch("ai_suites_test");
    const fs::path suite_dir =
        azri::ai::utf8_path(AZRI_SOURCE_DIR "/bench/ai/suites/azri-objgraph");
    for (std::size_t step = 1; step <= 3; ++step) {
        INFO("step " << step);
        const azri::ai::SuiteJudgement judgement =
            azri::ai::judge_suite(local_request(suite_dir, scratch.path() / "eval dir", step));
        INFO(judgement.error);
        REQUIRE(judgement.failure == JudgeFailure::none);
        CHECK_FALSE(judgement.evaluation.results.empty());
        CHECK(failing_names(judgement).empty());
    }
}

int main(int argc, char** argv) {
    doctest::Context context(argc, argv);
    const std::optional<std::string> missing = pytest_missing();
    if (!missing) {
        return context.run();
    }
    std::cout << "azri_tests_suites: SKIP the `suites judge*` cases: " << *missing << '\n'
              << std::flush;
    context.addFilter("test-case-exclude", "suites judge*");
    const int result = context.run();
    if (context.shouldExit() || result != 0) {
        return result;
    }
    return skip_return_code;
}
