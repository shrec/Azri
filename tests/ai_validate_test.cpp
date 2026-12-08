// Tests of `azri_ai_bench validate` and `test` (bench/ai/commands.hpp) on the
// fixture corpus tests/ai_fixtures/: a two-command "sum" program in AZRI,
// Python and C++, one valid brownfield task (sum-count), one valid greenfield
// task (green-reverse), and two deliberately invalid tasks: sum-base-passes
// (the base already passes its hidden cases) and green-ref-fails (the reference
// fails one). Builds and workspaces live under `.scratch/ai_validate_test/` of
// the source tree and are removed when the test ends.

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#include <doctest.h>

#include "ai/commands.hpp"
#include "ai/files.hpp"
#include "ai/lang.hpp"
#include "ai/process.hpp"
#include "ai/tasks.hpp"
#include "scratch_dir.hpp"

namespace {

namespace fs = std::filesystem;
using azri::ai::Lang;

fs::path fixtures() {
    return azri::ai::utf8_path(AZRI_SOURCE_DIR "/tests/ai_fixtures");
}

// A unique directory of the source tree's `.scratch/` per instance (scratch_dir.hpp).
class Scratch {
public:
    Scratch() : dir_("ai_validate_test", azri::ai::utf8_path(AZRI_SOURCE_DIR)) {}

    const fs::path& directory() const { return dir_.path(); }

private:
    azri_test::ScratchDir dir_;
};

struct Outcome {
    int code = -1;
    std::string out;
};

// `jobs` 0 is the core-derived default the other tests and the ctest use.
Outcome validate(const Scratch& scratch, const fs::path& root, std::size_t min_tasks = 0,
                 std::size_t jobs = 0) {
    azri::ai::ValidateOptions options;
    options.root = root;
    options.min_lines = 1;
    options.min_tasks = min_tasks;
    options.tools = azri::ai::default_toolchain();
    options.scratch = scratch.directory() / "build";
    options.jobs = jobs;
    std::ostringstream out;
    Outcome outcome;
    outcome.code = azri::ai::validate_command(options, out);
    outcome.out = out.str();
    return outcome;
}

Outcome run_test(Lang lang, const fs::path& cases, const fs::path& dir) {
    azri::ai::TestOptions options;
    options.lang = lang;
    options.cases = cases;
    options.dir = dir;
    options.tools = azri::ai::default_toolchain();
    std::ostringstream out;
    Outcome outcome;
    outcome.code = azri::ai::test_command(options, out);
    outcome.out = out.str();
    return outcome;
}

std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> lines;
    std::istringstream stream(text);
    std::string line;
    while (std::getline(stream, line)) {
        lines.push_back(line);
    }
    return lines;
}

}  // namespace

TEST_CASE("load_corpus reads the fixture corpus in name order") {
    std::vector<std::string> errors;
    const std::optional<azri::ai::Corpus> corpus = azri::ai::load_corpus(fixtures(), &errors);
    REQUIRE(corpus.has_value());
    CHECK(errors.empty());
    REQUIRE(corpus->projects.size() == 1);
    CHECK(corpus->projects.front().name == "sum");
    REQUIRE(corpus->tasks.size() == 4);
    CHECK(corpus->tasks[0].id == "green-ref-fails");
    CHECK(corpus->tasks[1].id == "green-reverse");
    CHECK(corpus->tasks[2].id == "sum-base-passes");
    const azri::ai::Task& count = corpus->tasks[3];
    CHECK(count.id == "sum-count");
    CHECK(count.project == std::optional<std::string>("sum"));
    CHECK(count.visible.size() == 1);
    CHECK(count.hidden.size() == 3);
    std::string error;
    const std::optional<std::string> reference =
        azri::ai::reference_source(*corpus, count, Lang::azri, &error);
    REQUIRE_MESSAGE(reference.has_value(), error);
    CHECK(reference->find("    if command == \"count\" {\n") != std::string::npos);
    CHECK(azri::ai::base_source(*corpus, count, Lang::python).has_value());
    CHECK_FALSE(azri::ai::base_source(*corpus, corpus->tasks[1], Lang::python).has_value());
    const Scratch scratch;
    CHECK_FALSE(azri::ai::load_corpus(scratch.directory() / "absent", &errors).has_value());
}

TEST_CASE("validate reports exactly the two deliberately invalid fixture tasks") {
    const Scratch scratch;
    const Outcome outcome = validate(scratch, fixtures());
    CHECK(outcome.code == 1);
    const std::vector<std::string> lines = lines_of(outcome.out);
    std::set<std::string> reported;
    for (const std::string& line : lines) {
        CAPTURE(line);
        CHECK(line.starts_with("invalid "));
        bool known = false;
        for (const char* task : {"sum-base-passes", "green-ref-fails"}) {
            if (line.find("/tasks/" + std::string(task)) != std::string::npos) {
                reported.insert(task);
                known = true;
            }
        }
        CHECK(known);
    }
    CHECK(reported == std::set<std::string>{"sum-base-passes", "green-ref-fails"});
    // One line per language for each invalid task.
    CHECK(lines.size() == 6);
    CHECK(outcome.out.find("the base python program already passes every hidden case") !=
          std::string::npos);
    CHECK(outcome.out.find("green-ref-fails/ref/main.azr: the reference fails hidden cases: "
                           "zero (stdout differs)\n") != std::string::npos);
    CHECK_FALSE(fs::exists(scratch.directory() / "build"));
}

TEST_CASE("validate prints the same output and exit code on one worker and on four") {
    const Scratch scratch;
    const Outcome one = validate(scratch, fixtures(), 0, 1);
    const Outcome four = validate(scratch, fixtures(), 0, 4);
    CHECK(four.out == one.out);
    CHECK(four.code == one.code);
    // The one-worker output is the sequential one the test above expects: the two
    // invalid tasks in corpus order, one line per language in the order azri,
    // python, cpp.
    CHECK(one.code == 1);
    const std::vector<std::string> lines = lines_of(one.out);
    REQUIRE(lines.size() == 6);
    const std::vector<std::string> langs{"azri", "python", "cpp"};
    const std::vector<std::string> sources{"main.azr", "main.py", "main.cpp"};
    for (std::size_t index = 0; index < langs.size(); ++index) {
        const std::string reference = lines.at(index);
        CAPTURE(reference);
        CHECK(reference.starts_with("invalid "));
        CHECK(reference.find("/tasks/green-ref-fails/ref/" + sources[index] +
                             ": the reference fails hidden cases: ") != std::string::npos);
        const std::string base = lines.at(langs.size() + index);
        CAPTURE(base);
        CHECK(base.starts_with("invalid "));
        CHECK(base.find("/tasks/sum-base-passes") != std::string::npos);
        CHECK(base.find(": the base " + langs[index] +
                        " program already passes every hidden case") != std::string::npos);
    }
    CHECK_FALSE(fs::exists(scratch.directory() / "build"));
}

TEST_CASE("validate accepts the valid brownfield and greenfield fixture tasks") {
    const Scratch scratch;
    const fs::path corpus = scratch.directory() / "corpus";
    fs::create_directories(corpus / "tasks");
    fs::copy(fixtures() / "projects", corpus / "projects", fs::copy_options::recursive);
    for (const char* task : {"sum-count", "green-reverse"}) {
        fs::copy(fixtures() / "tasks" / task, corpus / "tasks" / task, fs::copy_options::recursive);
    }
    const Outcome outcome = validate(scratch, corpus);
    CHECK(outcome.out == "1 projects, 2 tasks valid\n");
    CHECK(outcome.code == 0);
}

TEST_CASE("validate passes an empty corpus and fails it below --min-tasks") {
    const Scratch scratch;
    const fs::path corpus = scratch.directory() / "empty";
    fs::create_directories(corpus / "projects");
    fs::create_directories(corpus / "tasks");
    const Outcome empty = validate(scratch, corpus);
    CHECK(empty.out == "0 projects, 0 tasks valid\n");
    CHECK(empty.code == 0);
    const Outcome too_few = validate(scratch, corpus, 1);
    CHECK(too_few.out ==
          "invalid " + azri::ai::display_path(corpus / "tasks") +
              ": 0 valid tasks, fewer than --min-tasks 1\n");
    CHECK(too_few.code == 1);
    const Outcome missing = validate(scratch, scratch.directory() / "absent");
    CHECK(missing.out.starts_with("invalid "));
    CHECK(missing.code == 1);
}

TEST_CASE("test prints pass lines and k/n passed, and exits 0 only when every case passed") {
    const Scratch scratch;
    const fs::path dir = scratch.directory() / "workspace";
    fs::create_directories(dir);
    fs::copy_file(fixtures() / "projects/sum/main.py", dir / "main.py");
    const Outcome passing = run_test(Lang::python, fixtures() / "projects/sum/cases.json", dir);
    CHECK(passing.out ==
          "pass add-two\npass add-not-a-number\npass file-sum\npass file-missing\n"
          "pass unknown-command\npass no-arguments\n6/6 passed\n");
    CHECK(passing.code == 0);
    CHECK_FALSE(fs::exists(dir / ".azri_ai_cases"));

    const Outcome failing =
        run_test(Lang::python, fixtures() / "tasks/sum-count/visible.json", dir);
    CHECK(failing.out ==
          "fail count-two\n"
          "  expected exit 0, got 1\n"
          "  expected stdout:\n"
          "2\n"
          "  actual stdout:\n"
          "unknown command count\n"
          "0/1 passed\n");
    CHECK(failing.code == 1);
}

TEST_CASE("test prints build failed with the build output when the program does not build") {
    const Scratch scratch;
    const fs::path dir = scratch.directory() / "broken";
    fs::create_directories(dir);
    REQUIRE(azri::ai::write_file(dir / "main.py", "def broken(:\n"));
    const Outcome outcome = run_test(Lang::python, fixtures() / "projects/sum/cases.json", dir);
    CHECK(outcome.out.starts_with("build failed\n"));
    CHECK(outcome.out.find("SyntaxError") != std::string::npos);
    CHECK(outcome.out.find("passed") == std::string::npos);
    CHECK(outcome.code == 1);
    const Outcome unreadable = run_test(Lang::python, dir / "absent.json", dir);
    CHECK(unreadable.out.starts_with("invalid "));
    CHECK(unreadable.code == 2);
}

namespace {

// Runs one case on a python program whose source is `source`. The case gets
// `args` and expects `want_stdout` and `want_exit`; `timeout` bounds each run.
// Returns the single result.
azri::ai::CaseResult run_one(const Scratch& scratch, const std::string& source,
                             std::vector<std::string> args, std::string want_stdout, int want_exit,
                             std::chrono::milliseconds timeout) {
    const fs::path dir = scratch.directory() / "program";
    fs::create_directories(dir);
    REQUIRE(azri::ai::write_file(dir / "main.py", source));
    azri::ai::Case item;
    item.name = "probe";
    item.args = std::move(args);
    item.stdout_text = std::move(want_stdout);
    item.exit_code = want_exit;
    const std::vector<azri::ai::CaseResult> results =
        azri::ai::run_cases(Lang::python, dir, {item}, azri::ai::default_toolchain(),
                            scratch.directory() / "cases", timeout);
    REQUIRE(results.size() == 1);
    return results.front();
}

std::size_t line_count(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::size_t count = 0;
    std::string line;
    while (std::getline(in, line)) {
        ++count;
    }
    return count;
}

// Every run appends a line to the file named by argv[1] before doing anything else.
const char* const logging_prefix =
    "import sys, time, os\n"
    "with open(sys.argv[1], 'a') as f:\n"
    "    f.write('run\\n')\n";

}  // namespace

// The timeout is 5 s because a Python start on a loaded Windows host can take more than 1 s,
// and the log line is written only after the interpreter has started.
TEST_CASE("run_cases runs a program that never ends exactly twice and reports timeout") {
    const Scratch scratch;
    const fs::path log = scratch.directory() / "runs.log";
    const azri::ai::CaseResult result =
        run_one(scratch, std::string(logging_prefix) + "time.sleep(60)\n",
                {azri::ai::path_utf8(log)}, "", 0, std::chrono::milliseconds(5000));
    CHECK_FALSE(result.passed);
    CHECK(result.timed_out);
    CHECK(result.reason == "timeout");
    CHECK(line_count(log) == 2);
}

TEST_CASE("run_cases runs a program that exited by itself exactly once") {
    const Scratch scratch;
    const fs::path log = scratch.directory() / "runs.log";
    const std::string source = std::string(logging_prefix) + "print('hello')\nsys.exit(3)\n";
    const azri::ai::CaseResult wrong_exit = run_one(
        scratch, source, {azri::ai::path_utf8(log)}, "hello\n", 0, std::chrono::milliseconds(5000));
    CHECK_FALSE(wrong_exit.passed);
    CHECK(wrong_exit.reason == "exit 3, want 0");
    CHECK(line_count(log) == 1);

    fs::remove(log);
    const azri::ai::CaseResult wrong_text = run_one(
        scratch, source, {azri::ai::path_utf8(log)}, "bye\n", 3, std::chrono::milliseconds(5000));
    CHECK_FALSE(wrong_text.passed);
    CHECK(wrong_text.reason == "stdout differs");
    CHECK(line_count(log) == 1);

    fs::remove(log);
    const azri::ai::CaseResult exit_first = run_one(
        scratch, source, {azri::ai::path_utf8(log)}, "bye\n", 0, std::chrono::milliseconds(5000));
    CHECK(exit_first.reason == "exit 3, want 0");
    CHECK(line_count(log) == 1);
}

TEST_CASE("run_cases passes a program that times out only on its first run") {
    const Scratch scratch;
    const fs::path log = scratch.directory() / "runs.log";
    const fs::path marker = scratch.directory() / "marker";
    const std::string source = std::string(logging_prefix) +
                               "if not os.path.exists(sys.argv[2]):\n"
                               "    open(sys.argv[2], 'w').close()\n"
                               "    time.sleep(60)\n"
                               "print('ok')\n";
    const azri::ai::CaseResult result =
        run_one(scratch, source, {azri::ai::path_utf8(log), azri::ai::path_utf8(marker)}, "ok\n", 0,
                std::chrono::milliseconds(5000));
    CHECK(result.passed);
    CHECK(result.reason.empty());
    CHECK(line_count(log) == 2);
}
