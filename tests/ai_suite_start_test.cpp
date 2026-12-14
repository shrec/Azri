// Tests of start suites (bench/ai/suite_start.hpp, card OWN-5): a local suite.json with
// "start": {"step": s, "dir": "<dir>"} runs and judges only steps s..n, and the workspace of
// step s begins with <problem>/<dir>/<lang>/. They use a fake local 3-checkpoint problem "echo"
// (command echoer, in the shape of tests/ai_suite_run_test.cpp) whose directory lies in the
// source tree under a path with a space, with a fake start program starts/python/main.py (the
// checkpoint-1 program), and three suites over it: echo-start (3 steps, start 2), echo-last
// (2 steps, start 2) and echo-plain (2 steps, no start).
//   - load: start is read; every malformed start is refused with its field and value; the
//     tracked azri-objgraph-bf loads, or is refused by name while its starts/ is not written;
//   - judge: a step before the start is refused by name, with --reference, --probe or a program;
//   - run: a start program that is missing, or has no entry file, is refused before any run;
//     arm c without starts/c/ is refused the same way, and `run --arms c` without --suites is
//     refused (HARN-3);
//   - `suite run start*`: run --suites with the fake claude runs steps 2 and 3 only (step 2
//     judges the start program in its round 1), a resume after step 2 begins with its saved
//     program, the first message of step s is byte-identical to that step of the suite without
//     start, judge works on k >= s, and the report counts the 2 steps that ran.
// It is compiled into azri_suite_run_tests (ctest azri_tests_suite_run), whose main
// (tests/ai_suite_run_test.cpp) skips the `suite run*` cases when pytest is not importable.

#include <doctest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "ai/cases.hpp"
#include "ai/commands.hpp"
#include "ai/driver.hpp"
#include "ai/files.hpp"
#include "ai/lang.hpp"
#include "ai/process.hpp"
#include "ai/program.hpp"
#include "ai/report.hpp"
#include "ai/suite_run.hpp"
#include "ai/suite_start.hpp"
#include "ai/suites.hpp"
#include "azri/json.hpp"
#include "scratch_dir.hpp"

#if !defined(AZRI_AI_BENCH_EXE) || !defined(AZRI_AI_FAKE_CLAUDE) || !defined(AZRI_SOURCE_DIR)
#error "tests/CMakeLists.txt must define AZRI_AI_BENCH_EXE, AZRI_AI_FAKE_CLAUDE and AZRI_SOURCE_DIR"
#endif

namespace {

namespace fs = std::filesystem;
using azri::Json;
using azri::ai::Arm;
using azri::ai::Lang;
using Names = std::vector<std::string>;
using Counts = std::vector<std::int64_t>;

const std::string upper = "test_checkpoint_2.py::test_upper";
const std::string lower = "test_checkpoint_3.py::test_lower";

// The shape of an SCB conftest: required --entrypoint and --checkpoint.
const std::string conftest = R"py(import shlex

import pytest


def pytest_addoption(parser):
    parser.addoption("--entrypoint", action="store", required=True)
    parser.addoption("--checkpoint", action="store", required=True)


@pytest.fixture
def entrypoint_argv(request):
    return shlex.split(request.config.getoption("--entrypoint"))
)py";

const std::string tests_1 = R"py(import subprocess

import pytest


def run(argv, args, cwd):
    return subprocess.run(argv + args, capture_output=True, text=True, cwd=cwd, timeout=10)


def test_echo_word(entrypoint_argv, tmp_path):
    assert run(entrypoint_argv, ["hello"], tmp_path).stdout == "hello\n"


@pytest.mark.functionality
def test_echo_two(entrypoint_argv, tmp_path):
    assert run(entrypoint_argv, ["a", "b"], tmp_path).stdout == "a b\n"
)py";

const std::string tests_2 = R"py(import subprocess


def test_upper(entrypoint_argv, tmp_path):
    result = subprocess.run(entrypoint_argv + ["--upper", "hi"], capture_output=True,
                            text=True, cwd=tmp_path, timeout=10)
    assert result.stdout == "HI\n"
)py";

const std::string tests_3 = R"py(import subprocess


def test_lower(entrypoint_argv, tmp_path):
    result = subprocess.run(entrypoint_argv + ["--lower", "HI"], capture_output=True,
                            text=True, cwd=tmp_path, timeout=10)
    assert result.stdout == "hi\n"
)py";

// The program of checkpoint 1: the start program of echo-start and echo-last.
const std::string echoer_1 = "import sys\n\nprint(\" \".join(sys.argv[1:]))\n";

const std::string echoer_2 = R"py(import sys

args = sys.argv[1:]
if args and args[0] == "--upper":
    print(" ".join(args[1:]).upper())
else:
    print(" ".join(args))
)py";

const std::string echoer_3 = R"py(import sys

args = sys.argv[1:]
if args and args[0] == "--upper":
    print(" ".join(args[1:]).upper())
elif args and args[0] == "--lower":
    print(" ".join(args[1:]).lower())
else:
    print(" ".join(args))
)py";

const std::string start_2 = ", \"start\": {\"step\": 2, \"dir\": \"starts\"}";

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

// A local suite.json of `id` over the problem directory `local`; `extra` goes before the
// closing brace.
std::string suite_text(std::string_view id, std::string_view local, int steps,
                       std::string_view extra) {
    return "{\"id\": \"" + std::string(id) + "\", \"local\": \"" + std::string(local) +
           "\", \"command\": \"echoer\", \"steps\": " + std::to_string(steps) +
           std::string(extra) + "}\n";
}

struct Fixture {
    azri_test::ScratchDir scratch{"ai_suite_start_test"};
    fs::path root = scratch.path() / "with space";
    fs::path bench_root = root / "bench root";  // --root: suites/<id>/suite.json
    fs::path problem = root / "echo problem";
    fs::path results = root / "results" / "runs.jsonl";
    fs::path transcripts = root / "transcripts";
    fs::path work = root / "work";
    fs::path fakes = root / "fake rounds";
    std::string local = slash(problem.lexically_relative(fs::path(AZRI_SOURCE_DIR)));

    Fixture() {
        write(problem / "tests" / "conftest.py", conftest);
        const std::vector<std::string> tests{tests_1, tests_2, tests_3};
        const std::vector<std::string> solutions{echoer_1, echoer_2, echoer_3};
        for (std::size_t k = 1; k <= 3; ++k) {
            const std::string n = std::to_string(k);
            write(problem / "tests" / ("test_checkpoint_" + n + ".py"), tests[k - 1]);
            write(problem / ("checkpoint_" + n + ".md"), "# Checkpoint " + n + "\n");
            write(problem / "solutions" / ("checkpoint_" + n) / "echoer.py", solutions[k - 1]);
        }
        write(problem / "starts" / "python" / "main.py", echoer_1);
        write(suite_dir("echo-start") / "suite.json", suite_text("echo-start", local, 3, start_2));
        write(suite_dir("echo-last") / "suite.json", suite_text("echo-last", local, 2, start_2));
        write(suite_dir("echo-plain") / "suite.json", suite_text("echo-plain", local, 2, ""));
    }

    fs::path suite_dir(std::string_view id) const {
        return bench_root / "suites" / std::string(id);
    }

    azri::ai::Suite suite(std::string_view id) const {
        std::string error;
        const std::optional<azri::ai::Suite> loaded = azri::ai::load_suite(suite_dir(id), error);
        INFO(error);
        REQUIRE(loaded.has_value());
        return *loaded;
    }

    // `run --suites <id>` of one model on the python arm, everything under the fixture.
    std::vector<std::string> run_args(std::string_view model, std::string_view id,
                                      const fs::path& runs) const {
        return {"run",          "--label",       "start-fake",      "--claude",
                AZRI_AI_FAKE_CLAUDE, "--root",   slash(bench_root), "--suites",
                std::string(id), "--models",     std::string(model), "--arms",
                "python",       "--results",     slash(runs),       "--transcripts",
                slash(transcripts), "--work",    slash(work)};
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

// What a command printed, every CR LF read as LF.
struct Output {
    int code = -1;
    std::string out;
    std::string err;
};

Output bench(const std::vector<std::string>& args, const azri::ai::Environment& environment = {}) {
    std::vector<std::string> argv{AZRI_AI_BENCH_EXE};
    argv.insert(argv.end(), args.begin(), args.end());
    const azri::ai::ProcessResult result =
        azri::ai::run_process(argv, {}, {}, std::chrono::minutes(10), environment);
    return Output{result.exit_code, azri::ai::normalize_newlines(result.out),
                  azri::ai::normalize_newlines(result.err)};
}

// `azri_ai_bench judge <args>` in this process.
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

// The fake reads <rounds>/step<k>/round<n>/ for the k-th claude process of a workspace: in a
// start suite its first process is step s.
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

}  // namespace

TEST_CASE("suite start: load reads start and refuses each malformed start by field and value") {
    const Fixture fixture;
    const azri::ai::Suite start = fixture.suite("echo-start");
    REQUIRE(start.start.has_value());
    CHECK(start.start->step == 2);
    CHECK(start.start->dir == "starts");
    CHECK(azri::ai::first_suite_step(start) == 2);
    CHECK(slash(azri::ai::suite_start_dir(start, "unused", Lang::cpp)) ==
          slash(fixture.problem / "starts" / "cpp"));
    const azri::ai::Suite plain = fixture.suite("echo-plain");
    CHECK_FALSE(plain.start.has_value());
    CHECK(azri::ai::first_suite_step(plain) == 1);
    CHECK(azri::ai::suite_start_dir(plain, "unused", Lang::python).empty());

    const fs::path dir = fixture.suite_dir("echo-bad");
    const std::string where = slash(dir / "suite.json") + ": ";
    const auto with_start = [&fixture](std::string_view value) {
        return suite_text("echo-bad", fixture.local, 3, ", \"start\": " + std::string(value));
    };
    const std::string not_relative = "' is not a relative path of plain names joined by /";
    const std::string absent = "' does not exist in '" + fixture.local + "'";
    const std::vector<std::pair<std::string, std::string>> refused{
        {with_start("2"), "start 2 is not an object"},
        {with_start("[2]"), "start [2] is not an object"},
        {with_start("{\"step\": 2}"), "start: missing key 'dir'"},
        {with_start("{\"dir\": \"starts\"}"), "start: missing key 'step'"},
        {with_start("{\"step\": 2, \"dir\": \"starts\", \"lang\": \"cpp\"}"),
         "start: unknown key 'lang'"},
        {with_start("{\"step\": \"2\", \"dir\": \"starts\"}"), "start step \"2\" is not an integer"},
        {with_start("{\"step\": 2.5, \"dir\": \"starts\"}"), "start step 2.5 is not an integer"},
        {with_start("{\"step\": 1, \"dir\": \"starts\"}"), "start step 1 is outside 2..3"},
        {with_start("{\"step\": 4, \"dir\": \"starts\"}"), "start step 4 is outside 2..3"},
        {with_start("{\"step\": 2, \"dir\": 3}"), "start dir 3 is not a string"},
        {with_start("{\"step\": 2, \"dir\": \"../starts\"}"), "start dir '../starts" + not_relative},
        {with_start("{\"step\": 2, \"dir\": \"\"}"), "start dir '" + not_relative},
        {with_start("{\"step\": 2, \"dir\": \"nope\"}"), "start directory 'nope" + absent},
        {with_start("{\"step\": 2, \"dir\": \"tests/conftest.py\"}"),
         "start directory 'tests/conftest.py" + absent},
        // The fetched form has no problem directory of ours: start is an unknown key there.
        {"{\"id\": \"echo-bad\", \"source\": \"https://example.invalid/echo\", \"commit\": "
         "\"0123456789abcdef0123456789abcdef01234567\", \"problem\": \"echo\", \"command\": "
         "\"echoer\", \"steps\": 3" + start_2 + "}\n",
         "unknown key 'start'"},
    };
    for (const auto& [text, reason] : refused) {
        INFO(text);
        write(dir / "suite.json", text);
        std::string error;
        CHECK_FALSE(azri::ai::load_suite(dir, error).has_value());
        CHECK(error == where + reason);
    }

    // The tracked brownfield suite: its start programs come from other cards (OWN-4a, OWN-4b),
    // and until bench/ai/problems/azri-objgraph/starts/ exists it is refused by name.
    const fs::path bf = azri::ai::utf8_path(AZRI_SOURCE_DIR "/bench/ai/suites/azri-objgraph-bf");
    const fs::path starts =
        azri::ai::utf8_path(AZRI_SOURCE_DIR "/bench/ai/problems/azri-objgraph/starts");
    std::string error;
    const std::optional<azri::ai::Suite> tracked = azri::ai::load_suite(bf, error);
    std::error_code ignored;
    if (fs::is_directory(starts, ignored)) {
        INFO(error);
        REQUIRE(tracked.has_value());
        CHECK(tracked->local == "bench/ai/problems/azri-objgraph");
        CHECK(tracked->command == "objgraph");
        CHECK(tracked->steps == 5);
        CHECK(tracked->reads_stdin);
        REQUIRE(tracked->start.has_value());
        CHECK(tracked->start->step == 4);
        CHECK(tracked->start->dir == "starts");
    } else {
        CHECK_FALSE(tracked.has_value());
        CHECK(error == slash(bf / "suite.json") +
                           ": start directory 'starts' does not exist in "
                           "'bench/ai/problems/azri-objgraph'");
    }
}

TEST_CASE("suite start: judge refuses a step before the start by name, also with --probe") {
    const Fixture fixture;
    const fs::path scratch = fixture.root / "judge scratch";
    const auto args = [&fixture, &scratch](std::string_view step,
                                           const std::vector<std::string>& more) {
        std::vector<std::string> list{"--suite",   slash(fixture.suite_dir("echo-start")),
                                      "--scratch", slash(scratch),
                                      "--step",    std::string(step)};
        list.insert(list.end(), more.begin(), more.end());
        return list;
    };
    const std::vector<std::vector<std::string>> forms{
        {"--reference"},
        {"--reference", "--probe", "1"},
        {"--lang", "python", "--program", slash(fixture.problem / "starts" / "python")},
        {"--lang", "python", "--program", slash(fixture.problem / "starts" / "python"), "--probe",
         "1"},
    };
    for (const std::vector<std::string>& more : forms) {
        const Output before = judge(args("1", more));
        INFO(before.err);
        CHECK(before.code == 2);
        CHECK(before.out.empty());
        CHECK(before.err == "step 1 is before the start step 2 of echo-start\n");
    }
    // Step 2 (k >= s) gets past the start: --probe is refused only for the missing probe/.
    const Output probe = judge(args("2", {"--reference", "--probe", "1"}));
    CHECK(probe.code == 2);
    CHECK(probe.err == "echo-start step 2: no probe/\n");
    CHECK_FALSE(fs::exists(scratch));
}

TEST_CASE("suite start: run refuses a start program it cannot read before any run") {
    const Fixture fixture;
    const std::vector<std::string> cpp =
        with_value(fixture.run_args("fake-a", "echo-start", fixture.results), "--arms", "cpp");
    const std::string shown = slash(fixture.problem / "starts" / "cpp");
    const Output missing = bench(cpp);
    CHECK(missing.code == 2);
    CHECK(missing.out.empty());
    CHECK(missing.err == "echo-start: cannot read the start program directory " + shown + "\n");

    // A start directory of the language without its entry file.
    write(fixture.problem / "starts" / "cpp" / "graph.cpp", "int helper() { return 1; }\n");
    const Output no_entry = bench(cpp);
    CHECK(no_entry.code == 2);
    CHECK(no_entry.out.empty());
    CHECK(no_entry.err ==
          "echo-start: the start program directory " + shown + " holds no main.cpp\n");

    CHECK_FALSE(fs::exists(fixture.results));  // nothing ran
    CHECK_FALSE(fs::exists(fixture.work));
    CHECK_FALSE(fs::exists(fixture.transcripts));
}

// HARN-3: arm c of a start suite needs starts/c/ (the other arms are unaffected), and `run --arms
// c` is refused without --suites: tasks and chains have no C programs.
TEST_CASE("suite start: arm c needs starts/c/ and run --arms c needs --suites") {
    const Fixture fixture;
    const std::vector<std::string> c =
        with_value(fixture.run_args("fake-a", "echo-start", fixture.results), "--arms", "c");
    const Output missing = bench(c);
    CHECK(missing.code == 2);
    CHECK(missing.out.empty());
    CHECK(missing.err == "echo-start: cannot read the start program directory " +
                             slash(fixture.problem / "starts" / "c") + "\n");

    const Output tasks =
        bench({"run", "--label", "x", "--claude", AZRI_AI_FAKE_CLAUDE, "--arms", "python,c"});
    CHECK(tasks.code == 2);
    CHECK(tasks.out.empty());
    CHECK(tasks.err.starts_with("azri_ai_bench: arm 'c' runs suites only: give --suites "
                                "<id,...> (tasks and chains have no c programs)\n"));
    std::vector<std::string> chains{"run", "--label", "x", "--claude", AZRI_AI_FAKE_CLAUDE};
    chains.insert(chains.end(), {"--chains", "all", "--arms", "c"});
    CHECK(bench(chains).err.starts_with("azri_ai_bench: arm 'c' runs suites only"));

    CHECK_FALSE(fs::exists(fixture.results));  // nothing ran
    CHECK_FALSE(fs::exists(fixture.work));
    CHECK_FALSE(fs::exists(fixture.transcripts));
}

TEST_CASE("suite run start: steps s..n from the start program, message, resume, judge, report") {
    const Fixture fixture;

    // (a) fake-a over echo-start: its first claude process is step 2, whose round 1 copies
    // nothing, so it judges the start program (checkpoint 1's): only checkpoint 2's new test
    // fails. Round 2 is green, and step 3 is green in round 1.
    const fs::path fake_a = fixture.fakes / "a";
    write(fake_a / "step1" / "round2" / "main.py", echoer_2);
    write(fake_a / "step2" / "round1" / "main.py", echoer_3);
    const Output a =
        bench(fixture.run_args("fake-a", "echo-start", fixture.results), fake_environment(fake_a));
    INFO(a.out);
    INFO(a.err);
    REQUIRE(a.code == 0);
    CHECK(a.out.find("echo-start-1") == std::string::npos);
    CHECK(a.out.find("fake-a/python/echo-start-2 ok first_pass=false green=true rounds=1 ") !=
          std::string::npos);
    CHECK(a.out.find("fake-a/python/echo-start-3 ok first_pass=true green=true rounds=0 ") !=
          std::string::npos);
    std::vector<Json> recorded = records(fixture.results);
    REQUIRE(recorded.size() == 2);
    const Json& a2 = recorded[0];
    CHECK(text_of(a2, "key") == "fake-a/python/echo-start-2");
    CHECK(text_of(a2, "task") == "echo-start-2");
    CHECK(text_of(a2, "kind") == "brownfield");
    CHECK(text_of(a2, "chain") == "echo-start");
    CHECK(count_of(a2, "step") == 2);
    CHECK_FALSE(flag_of(a2, "after_reset"));
    CHECK(names_of(round_of(a2, 0), "failed") == Names{upper});
    CHECK(suite_counts(round_of(a2, 0)) == Counts{2, 3, 1, 2, 2, 2, 0});
    CHECK(suite_counts(round_of(a2, 1)) == Counts{3, 3, 2, 2, 2, 2, 0});
    const Json& a3 = recorded[1];
    CHECK(text_of(a3, "key") == "fake-a/python/echo-start-3");
    CHECK(count_of(a3, "step") == 3);
    CHECK(flag_of(a3, "green"));
    CHECK(suite_counts(round_of(a3, 0)) == Counts{4, 4, 3, 3, 3, 3, 0});
    CHECK(read(fixture.transcripts / "fake-a_python_echo-start-2" / "main.py") == echoer_2);
    CHECK_FALSE(fs::exists(fixture.transcripts / "fake-a_python_echo-start-1"));

    // (c) Resume after step s: runs.jsonl cut back to step 2. Step 3 begins with step 2's saved
    // program, not the start program: its round 1 copies nothing and fails only the new test.
    const std::string all = read(fixture.results);
    write(fixture.results, all.substr(0, all.find('\n') + 1));
    const fs::path fake_c = fixture.fakes / "c";
    write(fake_c / "step1" / "round2" / "main.py", echoer_3);
    const Output c =
        bench(fixture.run_args("fake-a", "echo-start", fixture.results), fake_environment(fake_c));
    INFO(c.out);
    INFO(c.err);
    REQUIRE(c.code == 0);
    CHECK(c.out.find("fake-a/python/echo-start-3 ok first_pass=false green=true rounds=1 ") !=
          std::string::npos);
    CHECK(std::count(c.out.begin(), c.out.end(), '\n') == 1);
    recorded = records(fixture.results);
    REQUIRE(recorded.size() == 2);
    CHECK(text_of(recorded[1], "key") == "fake-a/python/echo-start-3");
    CHECK(names_of(round_of(recorded[1], 0), "failed") == Names{lower});

    // (m) The first message of step s (echo-last: 2 steps, start 2, so its one claude process
    // is step 2) is byte for byte that of step 2 of the same suite without start.
    const fs::path fake_m = fixture.fakes / "m";
    write(fake_m / "step1" / "round1" / "main.py", echoer_2);
    const fs::path first_message = fixture.root / "first message.jsonl";
    const fs::path last_results = fixture.root / "last" / "runs.jsonl";
    const Output m = bench(fixture.run_args("fake-m", "echo-last", last_results),
                           fake_environment(fake_m, &first_message));
    INFO(m.out);
    INFO(m.err);
    REQUIRE(m.code == 0);
    const std::vector<Json> last = records(last_results);
    REQUIRE(last.size() == 1);
    CHECK(text_of(last[0], "key") == "fake-m/python/echo-last-2");
    CHECK(flag_of(last[0], "green"));
    const std::optional<Json> line = azri::parse_json(read(first_message));
    REQUIRE(line.has_value());
    const std::string expected = azri::ai::suite_first_message(
        Arm::python, fixture.suite("echo-plain"), 2, "# Checkpoint 2\n", "");
    CHECK(expected.starts_with("# Checkpoint 2\n\nThis is part 2 of 2 of one program. The spec "
                               "calls the program `echoer`: "));
    CHECK(text_of(at(*line, "message"), "content") == expected);

    // (j) judge works on every step k >= s, for the reference and for a saved program.
    const fs::path scratch = fixture.root / "judge scratch";
    const std::string suite_dir = slash(fixture.suite_dir("echo-start"));
    const Output reference = judge({"--suite", suite_dir, "--step", "2", "--reference",
                                    "--scratch", slash(scratch)});
    INFO(reference.err);
    CHECK(reference.code == 0);
    CHECK(reference.out == "echo-start step 2 reference: passed 3/3, core 2/2, carried 2/2, "
                           "skipped 0, sanitizer 0\n");
    const Output program =
        judge({"--suite", suite_dir, "--step", "3", "--lang", "python", "--program",
               slash(fixture.transcripts / "fake-a_python_echo-start-3"), "--scratch",
               slash(scratch)});
    INFO(program.err);
    CHECK(program.code == 0);
    CHECK(program.out == "echo-start step 3 python: passed 4/4, core 3/3, carried 3/3, "
                         "skipped 0, sanitizer 0\n");

    // (r) The report counts the steps that ran: 2, both green with one repair each, final step 3.
    const Output report = bench({"report", slash(fixture.results)});
    INFO(report.out);
    INFO(report.err);
    REQUIRE(report.code == 0);
    const std::size_t suites = report.out.find("## Suites\n");
    REQUIRE(suites != std::string::npos);
    CHECK(report.out.find("| fake-a | python | echo-start | 1 |") == std::string::npos);
    for (const std::string_view row :
         {"| fake-a | python | echo-start | 2 | ok | yes | 2 | no | 3/3 | 2/2 | 0 | no |\n",
          "| fake-a | python | echo-start | 3 | ok | yes | 2 | no | 4/4 | 3/3 | 0 | no |\n",
          "| fake-a | python | echo-start | 2 | 2 | 2 | 0 | 0 | 3 | 4/4 | 3/3 |\n"}) {
        CHECK(report.out.find(row, suites) != std::string::npos);
    }
}
