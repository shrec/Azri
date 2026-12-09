// Tests of `azri_ai_bench test` (bench/ai/test_command.cpp) and of the shared case
// runner run_cases (bench/ai/lang.hpp), on the fixture project `sum` of
// tests/ai_fixtures/ and, for the directory form, the project `split` of
// tests/ai_fixtures/multifile/. Moved here from tests/ai_validate_test.cpp, which
// holds the validate gates. Workspaces live under `.scratch/ai_test_command_test/` of
// the source tree and are removed when the test ends.

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <doctest.h>

#include "ai/commands.hpp"
#include "ai/files.hpp"
#include "ai/lang.hpp"
#include "ai/process.hpp"
#include "ai/program.hpp"
#include "scratch_dir.hpp"

namespace {

namespace fs = std::filesystem;
using azri::ai::Lang;
using azri::ai::ProgramForm;

fs::path fixtures() {
    return azri::ai::utf8_path(AZRI_SOURCE_DIR "/tests/ai_fixtures");
}

// A unique directory of the source tree's `.scratch/` per instance (scratch_dir.hpp).
class Scratch {
public:
    Scratch() : dir_("ai_test_command_test", azri::ai::utf8_path(AZRI_SOURCE_DIR)) {}

    const fs::path& directory() const { return dir_.path(); }

private:
    azri_test::ScratchDir dir_;
};

struct Outcome {
    int code = -1;
    std::string out;
};

// `form` is the task's program form; one-file is the default, as for `test`.
Outcome run_test(Lang lang, const fs::path& cases, const fs::path& dir,
                 ProgramForm form = ProgramForm::one_file) {
    azri::ai::TestOptions options;
    options.lang = lang;
    options.cases = cases;
    options.dir = dir;
    options.form = form;
    options.tools = azri::ai::default_toolchain();
    std::ostringstream out;
    Outcome outcome;
    outcome.code = azri::ai::test_command(options, out);
    outcome.out = out.str();
    return outcome;
}

}  // namespace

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
    CHECK_FALSE(fs::exists(dir / ".azri_ai_test"));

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

// B1: `test` builds what validate and run build, every .cpp of the directory together
// (main.cpp alone does not link: the sums are in arith.cpp), and a .py module that
// does not compile fails the build although main.py never imports it.
TEST_CASE("multifile test builds every program file of a directory-form program") {
    const Scratch scratch;
    const fs::path split = fixtures() / "multifile/projects/split";
    const fs::path dir = scratch.directory() / "cpp";
    fs::copy(split / "cpp", dir, fs::copy_options::recursive);
    const Outcome passing = run_test(Lang::cpp, split / "cases.json", dir, ProgramForm::directory);
    CHECK(passing.out.ends_with("6/6 passed\n"));
    CHECK(passing.code == 0);
    CHECK_FALSE(fs::exists(dir / ".azri_ai_test"));

    const fs::path python = scratch.directory() / "python";
    fs::copy(split / "python", python, fs::copy_options::recursive);
    REQUIRE(azri::ai::write_file(python / "unused.py", "def broken(:\n"));
    const Outcome broken =
        run_test(Lang::python, split / "cases.json", python, ProgramForm::directory);
    CHECK(broken.out.starts_with("build failed\n"));
    CHECK(broken.out.find("unused.py") != std::string::npos);
    CHECK(broken.code == 1);
}

// The visible `test` judges what the hidden evaluation grades (read_session_program):
// in the one-file form main.<ext> alone, so a helper file the model added is not seen.
// The same python files pass in the directory form and fail in the one-file form,
// because main.py imports arith.py.
TEST_CASE("one-file test does not see a helper file, as the hidden evaluation does not") {
    const Scratch scratch;
    const fs::path split = fixtures() / "multifile/projects/split";
    const fs::path python = scratch.directory() / "python";
    fs::copy(split / "python", python, fs::copy_options::recursive);
    const Outcome one_file = run_test(Lang::python, split / "cases.json", python);
    CHECK(one_file.out.find("fail ") != std::string::npos);
    CHECK_FALSE(one_file.out.ends_with("6/6 passed\n"));
    CHECK(one_file.code == 1);
    CHECK_FALSE(fs::exists(python / ".azri_ai_test"));
    CHECK(fs::exists(python / "arith.py"));

    const Outcome directory =
        run_test(Lang::python, split / "cases.json", python, ProgramForm::directory);
    CHECK(directory.out.ends_with("6/6 passed\n"));
    CHECK(directory.code == 0);
    CHECK_FALSE(fs::exists(python / ".azri_ai_test"));
}

// A one-file cpp workspace whose main.cpp needs helper.cpp to link: only main.cpp is
// compiled, so the build fails, as it does for the hidden cases.
TEST_CASE("one-file test does not link a helper .cpp of the workspace") {
    const Scratch scratch;
    const fs::path dir = scratch.directory() / "cpp";
    fs::create_directories(dir);
    REQUIRE(azri::ai::write_file(dir / "main.cpp",
                                 "int helper_value();\nint main() { return helper_value(); }\n"));
    REQUIRE(azri::ai::write_file(dir / "helper.cpp", "int helper_value() { return 0; }\n"));
    const Outcome outcome = run_test(Lang::cpp, fixtures() / "projects/sum/cases.json", dir);
    CHECK(outcome.out.starts_with("build failed\n"));
    CHECK(outcome.out.find("passed") == std::string::npos);
    CHECK(outcome.code == 1);
    CHECK_FALSE(fs::exists(dir / ".azri_ai_test"));
}

TEST_CASE("test without main.<ext> in the workspace fails the build") {
    const Scratch scratch;
    const fs::path dir = scratch.directory() / "empty";
    fs::create_directories(dir);
    REQUIRE(azri::ai::write_file(dir / "helper.py", "print('hi')\n"));
    const Outcome outcome = run_test(Lang::python, fixtures() / "projects/sum/cases.json", dir);
    CHECK(outcome.out == "build failed\nno main.py in the workspace\n");
    CHECK(outcome.code == 1);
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
