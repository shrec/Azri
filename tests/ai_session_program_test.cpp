// Tests of what a session's program is (read_session_program of bench/ai/program.hpp):
// the hidden evaluation of a run (evaluate of bench/ai/driver.hpp) grades exactly what
// a chain step saves and carries (save_program of bench/ai/chain_run.hpp), and a
// workspace program that cannot be read stops the step without touching the saved
// program (Docs/measurements/2026-12-07-p3.md, "Workspace and hidden cases" and
// "Chain units").

#include <cstddef>
#include <filesystem>
#include <initializer_list>
#include <optional>
#include <string>
#include <vector>

#include <doctest.h>

#include "ai/chain_run.hpp"
#include "ai/driver.hpp"
#include "ai/files.hpp"
#include "ai/lang.hpp"
#include "ai/program.hpp"
#include "scratch_dir.hpp"

namespace {

namespace fs = std::filesystem;
using azri::ai::Lang;
using azri::ai::ProgramFiles;
using azri::ai::ProgramForm;

// main.py prints helper.word(); helper.py lies beside it in the workspace.
const std::string main_py = "import helper\nprint(helper.word())\n";
const std::string helper_py = "def word():\n    return 'hi'\n";

struct Workspace {
    azri_test::ScratchDir scratch{"ai_session_program_test"};
    fs::path dir = scratch.path() / "work";

    Workspace() {
        fs::create_directories(dir);
        REQUIRE(azri::ai::write_file(dir / "main.py", main_py));
        REQUIRE(azri::ai::write_file(dir / "helper.py", helper_py));
    }

    // One hidden case that passes only when helper.py is part of the program.
    azri::ai::Evaluation evaluate(ProgramForm form, std::string& harness_error) const {
        const azri::ai::Case hi{"hi", {}, {}, "hi\n", 0};
        return azri::ai::evaluate(Lang::python, form, dir, scratch.path() / "work.eval", {hi},
                                  azri::ai::default_toolchain(), harness_error);
    }
};

std::optional<ProgramFiles> files_of(std::initializer_list<ProgramFiles::value_type> files) {
    return ProgramFiles(files);
}

}  // namespace

TEST_CASE("read_session_program reads main.<ext> alone in the one-file form") {
    const Workspace workspace;
    CHECK((azri::ai::read_session_program(workspace.dir, Lang::python, ProgramForm::one_file) ==
           files_of({{"main.py", main_py}})));
    CHECK((azri::ai::read_session_program(workspace.dir, Lang::python, ProgramForm::directory) ==
           files_of({{"helper.py", helper_py}, {"main.py", main_py}})));
    // No main.py: no program, an empty map and not a failure.
    fs::remove(workspace.dir / "main.py");
    CHECK((azri::ai::read_session_program(workspace.dir, Lang::python, ProgramForm::one_file) ==
           files_of({})));
    // A main.py that is not a regular file is no program file either (list_program_files).
    fs::create_directory(workspace.dir / "main.py");
    CHECK((azri::ai::read_session_program(workspace.dir, Lang::python, ProgramForm::one_file) ==
           files_of({})));
}

TEST_CASE("a one-file run grades main.<ext> alone and counts only its lines") {
    const Workspace workspace;
    std::string harness_error;
    const azri::ai::Evaluation one_file = workspace.evaluate(ProgramForm::one_file, harness_error);
    CHECK(harness_error.empty());
    // helper.py is not copied: main.py compiles (py_compile does not resolve imports),
    // but its import fails when it runs, so the case fails.
    CHECK(one_file.build_ok);
    CHECK_FALSE(azri::ai::all_passed(one_file));
    CHECK((one_file.passed == 0U));
    CHECK((one_file.program_lines == std::optional<std::size_t>(azri::ai::count_lines(main_py))));
    // The directory form copies every program file, so the same workspace passes.
    const azri::ai::Evaluation directory = workspace.evaluate(ProgramForm::directory, harness_error);
    CHECK(harness_error.empty());
    CHECK(azri::ai::all_passed(directory));
    CHECK((directory.program_lines ==
           std::optional<std::size_t>(azri::ai::count_lines(main_py) +
                                      azri::ai::count_lines(helper_py))));
}

// No portable file makes read_file fail on a file that list_program_files lists: it lists
// only regular files (so a directory named extra.py is never read), a permission bit does
// not stop root and chmod is denied in the worker sandbox, and Windows has no unreadable
// file mode. So the step's nullopt branch is driven through save_program, which run_steps
// calls with read_session_program's result before the record reaches its sink.
TEST_CASE("a workspace program that cannot be read stops the step and keeps the saved program") {
    const azri_test::ScratchDir scratch{"ai_session_program_test"};
    azri::ai::RunSettings settings;
    settings.transcripts = scratch.path() / "transcripts";
    const azri::ai::Planned step{"m", azri::ai::Arm::python, "c-1", "m/python/c-1", 1};
    const fs::path workspace = scratch.path() / "unreadable-workspace";
    const fs::path saved_dir = azri::ai::saved_program_dir(settings, step);
    const fs::path saved_file = azri::ai::saved_program_path(settings, step, Lang::python);
    fs::create_directories(saved_dir);
    REQUIRE(azri::ai::write_file(saved_dir / "main.py", "old\n"));
    REQUIRE(azri::ai::write_file(saved_file, "old\n"));
    for (const ProgramForm form : {ProgramForm::directory, ProgramForm::one_file}) {
        const std::optional<std::string> error =
            azri::ai::save_program(settings, step, Lang::python, form, workspace, std::nullopt);
        REQUIRE(error.has_value());
        CHECK(error->starts_with("cannot read the workspace program "));
        CHECK(error->find("unreadable-workspace") != std::string::npos);  // names the workspace
        // Neither saved program was touched.
        CHECK((azri::ai::list_program_files(saved_dir, Lang::python) ==
               std::vector<std::string>{"main.py"}));
        CHECK(azri::ai::read_file(saved_dir / "main.py") == std::optional<std::string>("old\n"));
        CHECK(azri::ai::read_file(saved_file) == std::optional<std::string>("old\n"));
    }
    // A program that was read replaces the saved one, through the same function.
    CHECK_FALSE(azri::ai::save_program(settings, step, Lang::python, ProgramForm::directory,
                                       workspace, files_of({{"main.py", "new\n"}}))
                    .has_value());
    CHECK(azri::ai::read_file(saved_dir / "main.py") == std::optional<std::string>("new\n"));
}
