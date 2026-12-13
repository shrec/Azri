// Tests of `run --suites` (bench/ai/suite_run.hpp, card SCB-2): the suite limits and the
// run.sh rule of the claude argv, the first and repair messages, the refusals before any run,
// run.sh and `exec` with stdin, and `azri_ai_bench run --suites` end to end with the fake claude
// (azri_ai_fake_claude with AZRI_AI_FAKE_STEPS) over a fake fetched 2-checkpoint problem
// "echo" in the shape of tests/ai_suites_test.cpp:
//   (a) fake-a: step 1 is green in round 1; step 2 breaks a checkpoint-1 test in round 1 and
//       is green in round 2. With --keep the one workspace of both steps holds run.sh, no
//       test.sh and no visible.json;
//   (c) runs.jsonl cut back to step 1: the resumed step 2 starts from step 1's saved program;
//   (b) fake-b: step 1 never turns green; step 2 starts from the model's own program, is
//       after_reset and ends with a carried failure;
//   (d) `report` over those records: the `## Suites` section, and no suite step elsewhere.
// Every path holds a space; files live under `.scratch/ai_suite_run_test-*`, removed when each
// case ends. The bench's output is read with CR LF as LF (Output).
//
// This file is its own executable (azri_suite_run_tests, ctest azri_tests_suite_run). Its main
// runs the `suite run*` cases only when `<python> -c "import pytest"` works; otherwise it
// prints why, runs the other cases and exits with skip_return_code (ctest SKIP_RETURN_CODE).

#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ai/cases.hpp"
#include "ai/commands.hpp"
#include "ai/driver.hpp"
#include "ai/files.hpp"
#include "ai/lang.hpp"
#include "ai/messages.hpp"
#include "ai/process.hpp"
#include "ai/program.hpp"
#include "ai/report.hpp"
#include "ai/suite_run.hpp"
#include "ai/suites.hpp"
#include "azri/json.hpp"
#include "scratch_dir.hpp"

#if !defined(AZRI_AI_BENCH_EXE) || !defined(AZRI_AI_FAKE_CLAUDE) || !defined(AZRI_TEST_BASH)
#error "tests/CMakeLists.txt must define AZRI_AI_BENCH_EXE, AZRI_AI_FAKE_CLAUDE and AZRI_TEST_BASH"
#endif

namespace {

namespace fs = std::filesystem;
using azri::Json;
using azri::ai::Arm;
using azri::ai::Lang;
using Names = std::vector<std::string>;
using Counts = std::vector<std::int64_t>;

constexpr int skip_return_code = 77;  // the SKIP_RETURN_CODE of ctest azri_tests_suite_run
constexpr std::string_view commit = "0123456789abcdef0123456789abcdef01234567";

const std::string echo_word = "test_checkpoint_1.py::test_echo_word";
const std::string echo_two = "test_checkpoint_1.py::test_echo_two";
const std::string upper = "test_checkpoint_2.py::test_upper";

const std::string suite_json =
    "{\"id\": \"echo-suite\", \"source\": \"https://example.invalid/echo\", \"commit\": \"" +
    std::string(commit) +
    "\", \"problem\": \"echo\", \"command\": \"echoer\", \"steps\": 2}\n";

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

// 7 lines.
const std::string echoer_2 = R"py(import sys

args = sys.argv[1:]
if args and args[0] == "--upper":
    print(" ".join(args[1:]).upper())
else:
    print(" ".join(args))
)py";

// Right at checkpoint 2 but joins two words with a comma: breaks the checkpoint-1 test
// test_echo_two (marker functionality).
const std::string carried_python = R"py(import sys

args = sys.argv[1:]
if args and args[0] == "--upper":
    print(" ".join(args[1:]).upper())
elif len(args) > 1:
    print(",".join(args))
else:
    print(" ".join(args))
)py";

// Wrong everywhere: fails every test that runs the program.
const std::string wrong_python = "print(\"nope\")\n";

// For run.sh: prints its args joined by `|`, then a word of the module helper.py and the name
// of its cwd; writes one stderr line and exits 3.
const std::string args_python = R"py(import os
import sys

import helper

print("|".join(sys.argv[1:]))
print(helper.WORD, os.path.basename(os.getcwd()))
sys.stderr.write("to stderr\n")
sys.exit(3)
)py";

const std::string fixed_part_2 =
    "This is part 2 of 2 of one program. The spec calls the program `echoer`: your program is "
    "main.py in the current directory, run as python main.py. Keep every file of the program "
    "directly in this directory (no subdirectories). Earlier parts are already in this "
    "directory. Keep them working: the tests of every earlier part are run again. Hidden tests "
    "judge the program; there are none to run here. Run the program only with `bash run.sh "
    "<args>` as a whole command on its own: it builds the program first and prints the build "
    "errors when the build fails. A command that joins commands (`;`, `&&`, `|`), changes "
    "directory, uses a variable or `$?`, or starts another program (the compiler, an "
    "interpreter, sed) is denied, and a denial never takes `bash run.sh` away: build and run the "
    "program with it after each change and before you finish. Create input files with a file "
    "tool, not the shell.\n";
const std::string text_tool_line = "Use the Read, Edit and Write tools for the source.\n";
const std::string repair_end =
    "Build and run it with `bash run.sh <args>` (a command on its own; an earlier denied command "
    "never blocks it) before you finish.\n"
    "Fix the program. The tests of every part so far are run again after this round.\n";

std::string slash(const fs::path& path) {
    return azri::ai::slash_path(path);
}

void write(const fs::path& path, std::string_view text) {
    fs::create_directories(path.parent_path());
    REQUIRE(azri::ai::write_file(path, text));
}

std::string read(const fs::path& path) {
    const std::optional<std::string> text = azri::ai::read_file(path);
    INFO(slash(path));
    REQUIRE(text.has_value());
    return *text;
}

struct Fixture {
    azri_test::ScratchDir scratch{"ai_suite_run_test"};
    fs::path root = scratch.path() / "with space";
    fs::path bench_root = root / "bench root";  // --root: suites/echo-suite/suite.json
    fs::path suite_dir = bench_root / "suites" / "echo-suite";
    fs::path data = root / "data dir";
    fs::path fakes = root / "fake rounds";
    fs::path results = root / "results" / "runs.jsonl";
    fs::path transcripts = root / "transcripts";
    fs::path work = root / "work";

    Fixture() {
        write(suite_dir / "suite.json", suite_json);
        const fs::path problem = data / std::string(commit) / "echo";
        write(problem / "tests" / "conftest.py", conftest);
        write(problem / "tests" / "test_checkpoint_1.py", tests_1);
        write(problem / "tests" / "test_checkpoint_2.py", tests_2);
        write(problem / "checkpoint_1.md", "# Checkpoint 1\n");
        write(problem / "checkpoint_2.md", "# Checkpoint 2\n");
        write(problem / "solutions" / "checkpoint_1" / "echoer.py", echoer_1);
        write(problem / "solutions" / "checkpoint_2" / "echoer.py", echoer_2);
    }

    azri::ai::Suite suite() const {
        std::string error;
        const std::optional<azri::ai::Suite> loaded = azri::ai::load_suite(suite_dir, error);
        INFO(error);
        REQUIRE(loaded.has_value());
        return *loaded;
    }

    // `run --suites echo-suite` of one model on the python arm, everything under the fixture.
    std::vector<std::string> run_args(std::string_view model) const {
        return {"run",      "--label",       "suite-fake",       "--claude",
                AZRI_AI_FAKE_CLAUDE,  "--root",  slash(bench_root), "--suites",
                "echo-suite", "--data",      slash(data),        "--models",
                std::string(model),   "--arms",  "python",           "--results",
                slash(results),       "--transcripts", slash(transcripts), "--work",
                slash(work)};
    }
};

// `args` with the value after `name` replaced by `value`.
std::vector<std::string> with_value(std::vector<std::string> args, std::string_view name,
                                    std::string value) {
    const auto found = std::find(args.begin(), args.end(), name);
    REQUIRE(found != args.end());
    REQUIRE(found + 1 != args.end());
    *(found + 1) = std::move(value);
    return args;
}

// What azri_ai_bench printed, every CR LF read as LF: on Windows its stdout and stderr are in
// text mode and end each line with CR LF (the fake-claude cmake tests read `\r?\n` likewise).
// `raw_out` keeps the bytes as written.
struct Output {
    int code = -1;
    std::string out;
    std::string err;
    std::string raw_out;
};

Output bench(const std::vector<std::string>& args, const azri::ai::Environment& environment = {},
             const fs::path& cwd = {}, std::string_view input = {}) {
    std::vector<std::string> argv{AZRI_AI_BENCH_EXE};
    argv.insert(argv.end(), args.begin(), args.end());
    const azri::ai::ProcessResult result =
        azri::ai::run_process(argv, cwd, input, std::chrono::minutes(10), environment);
    return Output{result.exit_code, azri::ai::normalize_newlines(result.out),
                  azri::ai::normalize_newlines(result.err), result.out};
}

// The fake reads <rounds>/step<k>/round<n>/ for the k-th claude process of a workspace.
azri::ai::Environment fake_environment(const fs::path& rounds,
                                       const fs::path* first_message = nullptr) {
    azri::ai::Environment environment{{"AZRI_AI_FAKE_DIR", azri::ai::path_utf8(rounds)},
                                      {"AZRI_AI_FAKE_STEPS", "1"}};
    if (first_message != nullptr) {
        environment.emplace_back("AZRI_AI_FAKE_FIRST_MESSAGE", azri::ai::path_utf8(*first_message));
    }
    return environment;
}

std::vector<Json> records(const fs::path& results) {
    const std::string text = read(results);
    const azri::ai::ParsedRecords parsed = azri::ai::parse_records(text);
    INFO(text);
    REQUIRE(parsed.errors.empty());
    REQUIRE_FALSE(parsed.torn_line.has_value());
    return parsed.records;
}

const Json& at(const Json& object, std::string_view key) {
    const Json* value = object.find(key);
    INFO(key);
    REQUIRE(value != nullptr);
    return *value;
}

std::string text_of(const Json& object, std::string_view key) {
    return std::string(at(object, key).as_string().value_or("<not a string>"));
}

std::int64_t count_of(const Json& object, std::string_view key) {
    return at(object, key).as_int64().value_or(-1);
}

bool flag_of(const Json& object, std::string_view key) {
    const std::optional<bool> value = at(object, key).as_bool();
    INFO(key);
    REQUIRE(value.has_value());
    return *value;
}

Names names_of(const Json& object, std::string_view key) {
    Names names;
    for (const Json& item : at(object, key).items()) {
        names.emplace_back(item.as_string().value_or("<not a string>"));
    }
    return names;
}

const Json& round_of(const Json& record, std::size_t index) {
    const Json& rounds = at(record, "rounds");
    REQUIRE(index < rounds.items().size());
    return rounds.items()[index];
}

// passed, total, core_passed, core_total, carried_passed, carried_total, skipped
Counts suite_counts(const Json& round) {
    const Json& counts = at(round, "suite_counts");
    Counts values;
    for (const std::string_view key : {"passed", "total", "core_passed", "core_total",
                                       "carried_passed", "carried_total", "skipped"}) {
        values.push_back(count_of(counts, key));
    }
    return values;
}

// Why the `suite run*` cases cannot run here: no Python, or one that cannot import pytest.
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

TEST_CASE("suite limits and run.sh rule for every arm; tasks and chains keep their argv") {
    const azri::ai::RunSettings settings{};
    CHECK(settings.round_timeout == std::chrono::seconds(900));
    CHECK(settings.max_turns == 40);
    CHECK_FALSE(settings.run_script);
    const azri::ai::RunSettings limited = azri::ai::suite_settings(settings);
    CHECK(limited.round_timeout == std::chrono::seconds(3600));
    CHECK(limited.max_turns == 200);
    CHECK(limited.run_script);
    const auto position = [](const std::vector<std::string>& argv, std::string_view name) {
        const auto found = std::find(argv.begin(), argv.end(), name);
        REQUIRE(found != argv.end());
        return static_cast<std::size_t>(found - argv.begin()) + 1;  // the option's value
    };
    for (const Arm arm : azri::ai::known_arms) {
        INFO(azri::ai::arm_name(arm));
        const std::vector<std::string> argv = azri::ai::claude_argv("claude", "m", arm, "azri");
        const std::vector<std::string> suite_argv = azri::ai::claude_argv(
            "claude", "m", arm, "azri", limited.max_turns, limited.run_script);
        REQUIRE(argv.size() == suite_argv.size());
        const std::size_t value = position(argv, "--max-turns");
        const std::size_t allowed = position(argv, "--allowedTools");
        CHECK(argv[value] == "40");
        CHECK(suite_argv[value] == "200");
        // A suite step's rule replaces test.sh's; every other allowed tool stays.
        std::string expected = argv[allowed];
        const std::size_t rule = expected.find("Bash(bash test.sh)");
        REQUIRE(rule != std::string::npos);
        CHECK(suite_argv[allowed] ==
              expected.replace(rule, std::string_view("Bash(bash test.sh)").size(),
                               "Bash(bash run.sh:*)"));
        for (std::size_t index = 0; index < argv.size(); ++index) {
            if (index != value && index != allowed) {
                CHECK(argv[index] == suite_argv[index]);
            }
        }
    }
    const auto suite_allowed = [&](Arm arm) {
        const std::vector<std::string> argv = azri::ai::claude_argv(
            "claude", "m", arm, "azri", limited.max_turns, limited.run_script);
        return argv[position(argv, "--allowedTools")];
    };
    CHECK(suite_allowed(Arm::python) == "Read,Edit,Write,Bash(bash run.sh:*)");
    CHECK(suite_allowed(Arm::azri_mcp) ==
          "Bash(bash run.sh:*),mcp__azri__read,mcp__azri__edit,mcp__azri__transaction,"
          "mcp__azri__check,mcp__azri__test,mcp__azri__run,mcp__azri__explain");
    // A task's and a chain step's argv: test.sh's rule, as always.
    const std::vector<std::string> chain_argv =
        azri::ai::claude_argv("claude", "m", Arm::python, "azri");
    CHECK(chain_argv[position(chain_argv, "--allowedTools")] == "Read,Edit,Write,Bash(bash test.sh)");
}

TEST_CASE("suite messages put the fixed part after checkpoint_k.md and keep the arm's parts") {
    const Fixture fixture;
    const azri::ai::Suite suite = fixture.suite();
    CHECK(azri::ai::suite_first_message(Arm::python, suite, 2, "# Checkpoint 2\n", "unused") ==
          "# Checkpoint 2\n\n" + fixed_part_2 + "\n" + text_tool_line);
    // A suite whose program reads stdin adds one sentence at the end of the fixed part, only.
    azri::ai::Suite reading = suite;
    reading.reads_stdin = true;
    CHECK(azri::ai::suite_first_message(Arm::python, reading, 2, "# Checkpoint 2\n", "unused") ==
          "# Checkpoint 2\n\n" + fixed_part_2.substr(0, fixed_part_2.size() - 1) +
              " The program reads standard input: feed it with `bash run.sh <args> < <file>`.\n\n" +
              text_tool_line);

    // An AZRI arm: the reference part of every first message comes first, byte for byte.
    const std::string reference_part =
        "The program is written in AZRI, a new language. Its reference follows between the lines "
        "BEGIN REFERENCE and END REFERENCE.\nBEGIN REFERENCE\nREF\nEND REFERENCE\n";
    CHECK(azri::ai::message_parts::reference_part("REF") == reference_part);
    azri::ai::Task task;
    task.kind = "greenfield";
    task.prompt = "p";
    CHECK(azri::ai::first_message(Arm::azri_text, task, "", "REF").starts_with(reference_part));
    const std::string azri_text =
        azri::ai::suite_first_message(Arm::azri_text, suite, 1, "# Checkpoint 1", "REF");
    CHECK(azri_text.starts_with(reference_part + "\n# Checkpoint 1\n\nThis is part 1 of 2 of "));
    CHECK(azri_text.find("run as azri run main.azr. ") != std::string::npos);
    CHECK(azri_text.ends_with("\n\n" + text_tool_line));
    const std::string mcp = azri::ai::suite_first_message(Arm::azri_mcp, suite, 1, "# C", "REF");
    CHECK(mcp.ends_with("\n\nRead and change the program only through the azri tools (read, "
                        "edit, transaction, check, test, run, explain); you have no file tools.\n"));
    const std::string skel = azri::ai::suite_first_message(Arm::azri_skel, suite, 1, "# C", "REF");
    const std::vector<std::string> skel_parts = azri::ai::message_parts::tool_parts(Arm::azri_skel);
    REQUIRE(skel_parts.size() == 2);
    CHECK(skel.ends_with(skel_parts[0] + "\n" + skel_parts[1]));
    const std::string cpp = azri::ai::suite_first_message(Arm::cpp, suite, 1, "# C", "");
    CHECK(cpp.find("your program is main.cpp in the current directory, run as ./main.exe, built "
                   "from every .cpp file here with the benchmark's C++ flags. ") !=
          std::string::npos);
    for (const std::string& message : {azri_text, mcp, skel, cpp}) {
        CHECK(message.find("test.sh") == std::string::npos);
        CHECK(message.find("Visible tests") == std::string::npos);
    }

    // The repair message: a failed build shows its output and no test.
    azri::ai::SuiteJudgement failed_build;
    failed_build.evaluation.build_output = "no main.py in the workspace\n";
    CHECK(azri::ai::suite_repair_message(failed_build) ==
          "Hidden tests failed on your program:\n\nThe program does not build:\nno main.py in "
          "the workspace\n\n" + repair_end);
    const azri::ai::RoundRecord none = azri::ai::suite_round_fields(failed_build, 2);
    CHECK_FALSE(none.build_ok);
    CHECK(none.total == 0);
    CHECK(none.failed.empty());
    REQUIRE(none.suite_counts.has_value());
    CHECK(none.suite_counts->total == 0);

    // At most 3 failing tests in pytest order, each failure text cut to 1500 bytes, then the rest.
    azri::ai::SuiteJudgement many;
    many.evaluation.build_ok = true;
    for (int index = 0; index < 5; ++index) {
        azri::ai::CaseResult result;
        result.name = "test_checkpoint_1.py::t" + std::to_string(index);
        result.reason = "failed: wrong";
        many.evaluation.results.push_back(result);
        azri::ai::SuiteTest test;
        test.checkpoint = 1;
        test.outcome = "failed";
        test.longrepr = std::string(2000, 'e');
        many.tests.push_back(test);
    }
    const std::string capped = azri::ai::suite_repair_message(many);
    CHECK(capped.starts_with("Hidden tests failed on your program:\n\n"
                             "- test_checkpoint_1.py::t0 [core]: failed: wrong\n  failure:\n" +
                             std::string(1500, 'e') + "\n- test_checkpoint_1.py::t1 [core]: "));
    std::string shown;  // the failing-tests form, exactly: t0..t2, then the rest and the end
    for (int index = 0; index < 3; ++index) {
        shown += "- test_checkpoint_1.py::t" + std::to_string(index) +
                 " [core]: failed: wrong\n  failure:\n" + std::string(1500, 'e') + "\n";
    }
    CHECK(capped == "Hidden tests failed on your program:\n\n" + shown +
                        "\n(2 more failing tests not shown)\n\n" + repair_end);
}

TEST_CASE("suites are refused by run before any run: unknown, not fetched, wrong options") {
    const Fixture fixture;
    const std::vector<std::string> args = fixture.run_args("fake-a");
    const Output unknown = bench(with_value(args, "--suites", "nope"));
    CHECK(unknown.code == 2);
    CHECK(unknown.out.empty());
    // load_suite's refusal `<path>: <reason>`, the path with `/` separators on every platform.
    CHECK(unknown.err ==
          slash(fixture.bench_root) + "/suites/nope/suite.json: cannot read the file\n");

    const Output not_fetched = bench(with_value(args, "--data", slash(fixture.root / "no data")));
    CHECK(not_fetched.code == 2);
    CHECK(not_fetched.out.empty());
    CHECK(not_fetched.err.starts_with(
        "echo-suite: not fetched: run python bench/ai/fetch_suite.py "));

    std::vector<std::string> combined = args;
    combined.insert(combined.end(), {"--chains", "all"});
    const Output with_chains = bench(combined);
    CHECK(with_chains.code == 2);
    CHECK(with_chains.err.starts_with(
        "azri_ai_bench: --suites cannot be combined with --tasks or --chains"));

    const Output data_alone = bench({"run", "--label", "x", "--claude", AZRI_AI_FAKE_CLAUDE,
                                     "--data", slash(fixture.data)});
    CHECK(data_alone.code == 2);
    CHECK(data_alone.err.starts_with("azri_ai_bench: --data needs --suites"));

    CHECK_FALSE(fs::exists(fixture.results));  // nothing ran
    CHECK_FALSE(fs::exists(fixture.work));
}

TEST_CASE("suite run repair message names a carried failure with its markers and text") {
    const Fixture fixture;
    const fs::path program = fixture.root / "python program";
    write(program / "main.py", carried_python);
    azri::ai::JudgeRequest request;
    request.suite = fixture.suite();
    request.step = 2;
    request.lang = azri::ai::Lang::python;
    request.program = program;
    request.data = fixture.data;
    request.eval_dir = fixture.root / "eval dir";
    request.tools = azri::ai::default_toolchain();
    const azri::ai::SuiteJudgement judgement = azri::ai::judge_suite(request);
    INFO(judgement.error);
    REQUIRE(judgement.failure == azri::ai::JudgeFailure::none);
    const std::string message = azri::ai::suite_repair_message(judgement);
    INFO(message);
    CHECK(message.starts_with("Hidden tests failed on your program:\n\n- " + echo_two +
                              " [functionality]: failed: "));
    CHECK(message.find("\n  failure:\n") != std::string::npos);
    CHECK(message.find("a,b") != std::string::npos);
    CHECK(message.ends_with("\n\n" + repair_end));
    const azri::ai::RoundRecord round = azri::ai::suite_round_fields(judgement, 2);
    CHECK(round.build_ok);
    CHECK(round.passed == 3);
    CHECK(round.total == 4);
    CHECK(round.failed == Names{echo_two});
    REQUIRE(round.suite_counts.has_value());
    CHECK(round.suite_counts->carried_passed == 1);
    CHECK(round.suite_counts->carried_total == 2);
}

TEST_CASE("suite run end to end: carried failure and repair, resume, a never-green step, report") {
    const Fixture fixture;

    // (a) fake-a: step 1 green in round 1, step 2 repairs a carried failure in round 2.
    const fs::path fake_a = fixture.fakes / "a";
    write(fake_a / "step1" / "round1" / "main.py", echoer_1);
    write(fake_a / "step2" / "round1" / "main.py", carried_python);
    write(fake_a / "step2" / "round2" / "main.py", echoer_2);
    const fs::path first_message = fixture.root / "first message.jsonl";
    std::vector<std::string> keep = fixture.run_args("fake-a");
    keep.emplace_back("--keep");
    const Output a = bench(keep, fake_environment(fake_a, &first_message));
    INFO(a.out);
    INFO(a.err);
    REQUIRE(a.code == 0);
    CHECK(a.out.starts_with(
        "1 fake-a/python/echo-suite-1 ok first_pass=true green=true rounds=0 tokens=65 "));
    CHECK(a.out.find("\n1 fake-a/python/echo-suite-2 ok first_pass=false green=true rounds=1 "
                     "tokens=130 ") != std::string::npos);
    std::vector<Json> recorded = records(fixture.results);
    REQUIRE(recorded.size() == 2);
    const Json& a1 = recorded[0];
    CHECK(text_of(a1, "key") == "fake-a/python/echo-suite-1");
    CHECK(text_of(a1, "task") == "echo-suite-1");
    CHECK(text_of(a1, "kind") == "greenfield");
    CHECK(text_of(a1, "category") == "suite");
    CHECK(text_of(a1, "chain") == "echo-suite");
    CHECK(count_of(a1, "step") == 1);
    CHECK(flag_of(a1, "first_pass"));
    CHECK_FALSE(flag_of(a1, "after_reset"));
    CHECK(names_of(a1, "carried_failed").empty());
    CHECK(suite_counts(round_of(a1, 0)) == Counts{2, 2, 1, 1, 0, 0, 0});
    CHECK(a1.find("sanitize") == nullptr);
    const Json& a2 = recorded[1];
    CHECK(text_of(a2, "key") == "fake-a/python/echo-suite-2");
    CHECK(text_of(a2, "kind") == "brownfield");
    CHECK(count_of(a2, "step") == 2);
    CHECK(flag_of(a2, "green"));
    CHECK(count_of(a2, "repair_rounds") == 1);
    CHECK_FALSE(flag_of(a2, "after_reset"));
    // Round 1 broke the carried test_echo_two; round 2 repaired it, so the last round (the one
    // carried_failed is over) has no carried failure.
    CHECK(names_of(round_of(a2, 0), "failed") == Names{echo_two});
    CHECK(suite_counts(round_of(a2, 0)) == Counts{3, 4, 3, 3, 1, 2, 0});
    CHECK(names_of(round_of(a2, 1), "failed").empty());
    CHECK(suite_counts(round_of(a2, 1)) == Counts{4, 4, 3, 3, 2, 2, 0});
    CHECK(names_of(a2, "carried_failed").empty());
    CHECK(count_of(a2, "program_lines") == 7);
    // The saved programs (without run.sh), and one workspace for both steps (the fake counted 2
    // processes in it) with run.sh and without test.sh or visible.json.
    CHECK(read(fixture.transcripts / "fake-a_python_echo-suite-1" / "main.py") == echoer_1);
    CHECK(read(fixture.transcripts / "fake-a_python_echo-suite-2" / "main.py") == echoer_2);
    CHECK_FALSE(fs::exists(fixture.transcripts / "fake-a_python_echo-suite-2" / "run.sh"));
    const fs::path workspace = fixture.work / "fake-a_python_echo-suite";
    CHECK(read(workspace / ".fake_claude_processes").starts_with("2"));
    CHECK(read(workspace / "main.py") == echoer_2);
    const std::string run_sh = read(workspace / "run.sh");
    CHECK(run_sh.starts_with("#!/bin/sh\nexec '" + slash(AZRI_AI_BENCH_EXE) +
                             "' exec --lang python --dir . "));
    CHECK(run_sh.ends_with(" -- \"$@\"\n"));
    CHECK_FALSE(fs::exists(workspace / "test.sh"));
    CHECK_FALSE(fs::exists(workspace / "visible.json"));
    // Step 2's first message: checkpoint_2.md verbatim, the fixed part, the tool line.
    const std::optional<Json> line = azri::parse_json(read(first_message));
    REQUIRE(line.has_value());
    CHECK(text_of(at(*line, "message"), "content") ==
          "# Checkpoint 2\n\n" + fixed_part_2 + "\n" + text_tool_line);

    // (c) Resume: runs.jsonl cut back to step 1. Step 2 runs again in a new workspace from
    // step 1's saved program: its round 1 copies nothing and fails only the new test.
    const std::string all = read(fixture.results);
    write(fixture.results, all.substr(0, all.find('\n') + 1));
    const fs::path fake_c = fixture.fakes / "c";
    write(fake_c / "step1" / "round2" / "main.py", echoer_2);
    const Output c = bench(fixture.run_args("fake-a"), fake_environment(fake_c));
    INFO(c.out);
    INFO(c.err);
    REQUIRE(c.code == 0);
    CHECK(c.out.starts_with(
        "1 fake-a/python/echo-suite-2 ok first_pass=false green=true rounds=1 tokens=130 "));
    CHECK(std::count(c.out.begin(), c.out.end(), '\n') == 1);
    recorded = records(fixture.results);
    REQUIRE(recorded.size() == 2);
    const Json& resumed = recorded[1];
    CHECK(text_of(resumed, "key") == "fake-a/python/echo-suite-2");
    CHECK_FALSE(flag_of(resumed, "after_reset"));
    CHECK(names_of(round_of(resumed, 0), "failed") == Names{upper});
    CHECK(suite_counts(round_of(resumed, 0)) == Counts{3, 4, 2, 3, 2, 2, 0});
    CHECK_FALSE(fs::exists(workspace));  // without --keep the workspace is removed

    // (b) fake-b: step 1 never turns green; step 2 starts from the model's own program.
    const fs::path fake_b = fixture.fakes / "b";
    write(fake_b / "step1" / "round1" / "main.py", wrong_python);
    write(fake_b / "step2" / "round2" / "main.py", carried_python);
    const Output b = bench(fixture.run_args("fake-b"), fake_environment(fake_b));
    INFO(b.out);
    INFO(b.err);
    REQUIRE(b.code == 0);
    recorded = records(fixture.results);
    REQUIRE(recorded.size() == 4);
    const Json& b1 = recorded[2];
    CHECK(text_of(b1, "key") == "fake-b/python/echo-suite-1");
    CHECK_FALSE(flag_of(b1, "green"));
    CHECK(count_of(b1, "repair_rounds") == 4);
    CHECK(at(b1, "rounds").items().size() == 4);
    CHECK_FALSE(flag_of(b1, "after_reset"));
    CHECK(suite_counts(round_of(b1, 3)) == Counts{0, 2, 0, 1, 0, 0, 0});
    const Json& b2 = recorded[3];
    CHECK(text_of(b2, "key") == "fake-b/python/echo-suite-2");
    CHECK(flag_of(b2, "after_reset"));
    CHECK_FALSE(flag_of(b2, "green"));
    // Nothing was reset: round 1 copies nothing and judges the program step 1 left.
    CHECK(names_of(round_of(b2, 0), "failed") == Names{echo_word, echo_two, upper});
    CHECK(names_of(b2, "carried_failed") == Names{echo_two});
    CHECK(read(fixture.transcripts / "fake-b_python_echo-suite-1" / "main.py") == wrong_python);

    // (d) The report: the suite steps are in `## Suites` and in no other table.
    const Output report = bench({"report", slash(fixture.results)});
    INFO(report.out);
    INFO(report.err);
    REQUIRE(report.code == 0);
    const std::size_t suites = report.out.find("## Suites\n");
    REQUIRE(suites != std::string::npos);
    CHECK(report.out.find("## Chains") == std::string::npos);
    CHECK(report.out.find("fake-a") > suites);
    CHECK(report.out.find("fake-b") > suites);
    for (const std::string_view row :
         {"| fake-a | python | echo-suite | 1 | ok | yes | 1 | yes | 2/2 | 1/1 | 0 | no |\n",
          "| fake-a | python | echo-suite | 2 | ok | yes | 2 | no | 4/4 | 3/3 | 0 | no |\n",
          "| fake-b | python | echo-suite | 1 | ok | no | - | no | 0/2 | 0/1 | 0 | no |\n",
          "| fake-b | python | echo-suite | 2 | ok | no | - | no | 3/4 | 3/3 | 1 | yes |\n",
          "| fake-a | python | echo-suite | 2 | 2 | 1 | 0 | 0 | 2 | 4/4 | 3/3 |\n",
          "| fake-b | python | echo-suite | 2 | 0 | 8 | 1 | 0 | 2 | 3/4 | 3/3 |\n"}) {
        CHECK(report.out.find(row, suites) != std::string::npos);
    }
}

TEST_CASE("suite run.sh builds the workspace program and passes its args, output and exit code") {
    const Fixture fixture;
    const fs::path workspace = fixture.root / "suite workspace";
    write(workspace / "main.py", args_python);
    write(workspace / "helper.py", "WORD = \"helper\"\n");  // the directory form: every .py file
    const azri::ai::Toolchain tools = azri::ai::default_toolchain();
    const std::string script = azri::ai::run_script(AZRI_AI_BENCH_EXE, Lang::python, tools);
    CHECK(script.starts_with("#!/bin/sh\nexec '" + slash(AZRI_AI_BENCH_EXE) +
                             "' exec --lang python --dir . "));
    CHECK(script.ends_with(" -- \"$@\"\n"));
    write(workspace / "run.sh", script);
    const std::string expected_out = "a b|--upper|x\nhelper suite workspace\n";

    // `exec` itself, as run.sh calls it: the exact args, the program's stdout and stderr, its
    // exit code, its cwd; the program's own line ends are passed through, never doubled.
    const std::vector<std::string> exec_args{"exec",   "--lang", "python", "--dir",   ".",
                                             "--python", azri::ai::path_utf8(tools.python),
                                             "--",     "a b",    "--upper", "x"};
    const Output direct = bench(exec_args, {}, workspace);
    CHECK(direct.code == 3);
    CHECK(direct.out == expected_out);
    CHECK(direct.err == "to stderr\n");
    CHECK(direct.raw_out.find("\r\r") == std::string::npos);
    CHECK_FALSE(fs::exists(workspace / std::string(azri::ai::exec_scratch_name)));
    CHECK(azri::ai::list_program_files(workspace, Lang::python) == Names{"helper.py", "main.py"});

    // `bash run.sh <args>` in the workspace, as the model runs it.
    const std::string bash = AZRI_TEST_BASH;
    if (bash.empty()) {
        FAIL_CHECK("no bash was found at configure time (tests/CMakeLists.txt, AZRI_TEST_BASH), "
                   "so `bash run.sh` cannot be checked");
    } else {
        const azri::ai::ProcessResult shell = azri::ai::run_process(
            {bash, "run.sh", "a b", "--upper", "x"}, workspace, {}, std::chrono::minutes(10));
        INFO(shell.err);
        CHECK(shell.exit_code == 3);
        CHECK(azri::ai::normalize_newlines(shell.out) == expected_out);
        CHECK(azri::ai::normalize_newlines(shell.err) == "to stderr\n");
        CHECK_FALSE(fs::exists(workspace / std::string(azri::ai::exec_scratch_name)));
    }

    // A program that does not build: `build failed` and the build output, exit 1.
    write(workspace / "main.py", "def broken(:\n");
    const Output broken = bench(exec_args, {}, workspace);
    CHECK(broken.code == 1);
    CHECK(broken.out.starts_with("build failed\n"));
    CHECK(broken.out.size() > std::string("build failed\n").size());
    fs::remove(workspace / "main.py");
    const Output missing = bench(exec_args, {}, workspace);
    CHECK(missing.code == 1);
    CHECK(missing.out == "build failed\nno main.py in the workspace\n");
    CHECK_FALSE(fs::exists(workspace / std::string(azri::ai::exec_scratch_name)));
}

TEST_CASE("suite run.sh passes its standard input through byte for byte, or an empty one") {
    const Fixture fixture;
    const fs::path workspace = fixture.root / "stdin workspace";
    write(workspace / "main.py", "import sys\n\nprint(sys.stdin.buffer.read().hex())\n");
    const azri::ai::Toolchain tools = azri::ai::default_toolchain();
    write(workspace / "run.sh", azri::ai::run_script(AZRI_AI_BENCH_EXE, Lang::python, tools));
    const std::vector<std::string> exec_args{
        "exec", "--lang", "python", "--dir", ".", "--python", azri::ai::path_utf8(tools.python)};
    // CR LF and a Ctrl-Z (0x1A) with a byte after it: a text-mode stdin on Windows would read
    // the CR LF as LF and stop at the Ctrl-Z.
    const std::string input = std::string("a\r\nb\x1a") + "c\n";
    const std::string hex = "610d0a621a630a\n";
    const Output piped = bench(exec_args, {}, workspace, input);
    CHECK(piped.code == 0);
    CHECK(piped.out == hex);
    const Output empty = bench(exec_args, {}, workspace);  // an empty stdin, as before
    CHECK(empty.code == 0);
    CHECK(empty.out == "\n");
    CHECK_FALSE(fs::exists(workspace / std::string(azri::ai::exec_scratch_name)));
    const std::string bash = AZRI_TEST_BASH;
    if (bash.empty()) {
        FAIL_CHECK("no bash was found at configure time (AZRI_TEST_BASH)");
        return;
    }
    const azri::ai::ProcessResult shell =
        azri::ai::run_process({bash, "run.sh"}, workspace, input, std::chrono::minutes(10));
    INFO(shell.err);
    CHECK(shell.exit_code == 0);
    CHECK(azri::ai::normalize_newlines(shell.out) == hex);
}

int main(int argc, char** argv) {
    doctest::Context context(argc, argv);
    const std::optional<std::string> missing = pytest_missing();
    if (!missing) {
        return context.run();
    }
    std::cout << "azri_tests_suite_run: SKIP the `suite run*` cases: " << *missing << '\n'
              << std::flush;
    context.addFilter("test-case-exclude", "suite run*");
    const int result = context.run();
    if (context.shouldExit() || result != 0) {
        return result;
    }
    return skip_return_code;
}
