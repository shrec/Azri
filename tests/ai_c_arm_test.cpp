// Tests of the C arm (card HARN-3; bench/ai/README.md, section "The C arm"): Lang::c (its name,
// source, program files, toolchain flags, build and run argv with and without sanitizers),
// Arm::c (name, language, `--arms`, not a default arm, the text tools of cpp), its first
// messages, the refusal of task runs, the report stage of a c build failure and the judge
// entry. The `sanitize c*` cases build real C programs with the default toolchain through
// `test` (the path of the cpp cases of tests/ai_sanitize_test.cpp), so they run in ctest
// azri_tests_sanitize: a program of three files that only a C compiler accepts passes, and a
// heap over-read passes without a sanitizer and fails under AddressSanitizer. Programs are
// built under `.scratch/ai_c_arm_test-*` of the source tree, removed when the test ends.

#include <algorithm>
#include <filesystem>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <doctest.h>

#include "ai/cases.hpp"
#include "ai/commands.hpp"
#include "ai/driver.hpp"
#include "ai/files.hpp"
#include "ai/lang.hpp"
#include "ai/program.hpp"
#include "ai/report_stages.hpp"
#include "ai/sanitize.hpp"
#include "ai/suite_run.hpp"
#include "ai/suites.hpp"
#include "ai/tasks.hpp"
#include "scratch_dir.hpp"

namespace {

namespace fs = std::filesystem;
using azri::ai::Arm;
using azri::ai::Case;
using azri::ai::CaseResult;
using azri::ai::Lang;
using azri::ai::Toolchain;

Toolchain sanitized(std::vector<std::string> names) {
    Toolchain tools = azri::ai::default_toolchain();
    tools.sanitizers = std::move(names);
    return tools;
}

// `text` with every `from` replaced by `to`.
std::string replaced(std::string text, std::string_view from, std::string_view to) {
    for (std::size_t at = text.find(from); at != std::string::npos;
         at = text.find(from, at + to.size())) {
        text.replace(at, from.size(), to);
    }
    return text;
}

void write(const fs::path& path, const std::string& text) {
    REQUIRE(azri::ai::write_file(path, text));
}

// C11 that no C++ compiler accepts: malloc's void* converted implicitly, a variable named
// `class` and designated array initializers out of order. sum.c is a second translation unit.
const std::string c_only_main = R"c(#include <stdio.h>
#include <stdlib.h>

#include "sum.h"

int main(int argc, char** argv) {
    int* values = malloc(sizeof(int) * 3);
    int class = argc;
    int order[3] = {[2] = 3, [0] = 1, [1] = 2};
    for (int index = 0; index < 3; ++index) {
        values[index] = order[index];
    }
    printf("%d %d\n", sum(values, 3), class);
    free(values);
    (void)argv;
    return 0;
}
)c";

const std::string sum_h = R"c(#ifndef SUM_H
#define SUM_H
int sum(const int* values, int count);
#endif
)c";

const std::string sum_c = R"c(#include "sum.h"

int sum(const int* values, int count) {
    int total = 0;
    for (int index = 0; index < count; ++index) {
        total += values[index];
    }
    return total;
}
)c";

// Prints its answer, then reads one int past a heap buffer of three: unseen without a sanitizer.
const std::string overread_main = R"c(#include <stdio.h>
#include <stdlib.h>

int main(void) {
    int* values = malloc(sizeof(int) * 3);
    for (int index = 0; index < 3; ++index) {
        values[index] = index;
    }
    puts("3");
    fflush(stdout);
    volatile int sink = values[3];
    (void)sink;
    free(values);
    return 0;
}
)c";

// Runs `test` (what test.sh runs) on the directory-form program in `dir` with one case.
int run_test(const fs::path& dir, const std::string& cases_json, const Toolchain& tools,
             std::string& output) {
    write(dir.parent_path() / (dir.filename().string() + "-cases.json"), cases_json);
    azri::ai::TestOptions options;
    options.lang = Lang::c;
    options.cases = dir.parent_path() / (dir.filename().string() + "-cases.json");
    options.dir = dir;
    options.form = azri::ai::ProgramForm::directory;
    options.tools = tools;
    std::ostringstream out;
    const int code = azri::ai::test_command(options, out);
    output = out.str();
    return code;
}

azri::ai::Task one_case_task(std::string kind) {
    azri::ai::Task task;
    task.id = "t";
    task.kind = std::move(kind);
    task.category = "basic";
    task.prompt = "Print 1.";
    task.visible = {Case{"one", {}, {}, "1\n", 0}};
    return task;
}

}  // namespace

TEST_CASE("c arm language: parse, name, source, program files and the C flags") {
    CHECK(azri::ai::parse_lang("c") == Lang::c);
    CHECK(azri::ai::lang_name(Lang::c) == "c");
    CHECK(azri::ai::source_name(Lang::c) == "main.c");
    for (const Lang lang : {Lang::azri, Lang::python, Lang::cpp, Lang::c}) {
        CHECK(azri::ai::parse_lang(azri::ai::lang_name(lang)) == lang);
    }
    CHECK(azri::ai::is_native_lang(Lang::c));
    CHECK(azri::ai::is_native_lang(Lang::cpp));
    CHECK_FALSE(azri::ai::is_native_lang(Lang::python));
    CHECK_FALSE(azri::ai::is_native_lang(Lang::azri));
    CHECK_FALSE(azri::ai::is_task_lang(Lang::c));
    for (const Lang lang : {Lang::azri, Lang::python, Lang::cpp}) {
        CHECK(azri::ai::is_task_lang(lang));
    }
    CHECK(azri::ai::is_program_file(Lang::c, "main.c"));
    CHECK(azri::ai::is_program_file(Lang::c, "graph.h"));
    CHECK_FALSE(azri::ai::is_program_file(Lang::c, "main.cpp"));
    CHECK_FALSE(azri::ai::is_program_file(Lang::c, "graph.hpp"));
    CHECK_FALSE(azri::ai::is_program_file(Lang::c, ".c"));
    CHECK_FALSE(azri::ai::is_program_file(Lang::cpp, "main.c"));
    CHECK_FALSE(azri::ai::is_program_file(Lang::cpp, "graph.h"));
    CHECK(azri::ai::program_extensions(Lang::c) == "(.c, .h)");

    // The same compiler driver as cpp; `-x c` makes it compile C. cpp's flags are unchanged.
    const Toolchain tools = azri::ai::default_toolchain();
    std::vector<std::string> c_flags{"-x", "c", "-std=c11", "-O1"};
    std::vector<std::string> cxx_flags{"-std=c++23", "-O1"};
#ifdef _WIN32
    c_flags.emplace_back("-static");
    cxx_flags.emplace_back("-static");
#endif
    CHECK(tools.c_flags == c_flags);
    CHECK(tools.cxx_flags == cxx_flags);
}

TEST_CASE("c arm build and run argv: every .c file in name order, sanitizer flags as for cpp") {
    const azri_test::ScratchDir scratch("ai_c_arm_test");
    const fs::path dir = scratch.path() / "program";
    fs::create_directories(dir);
    for (const char* name : {"main.c", "b.c", "a.h", "x.cpp"}) {
        write(dir / name, "\n");
    }
    CHECK(azri::ai::list_program_files(dir, Lang::c) ==
          std::vector<std::string>{"a.h", "b.c", "main.c"});
    const Toolchain plain = azri::ai::default_toolchain();
    std::vector<std::string> expected{azri::ai::path_utf8(plain.cxx)};
    expected.insert(expected.end(), plain.c_flags.begin(), plain.c_flags.end());
    std::vector<std::string> with_flags = expected;
    const Toolchain both = sanitized({"address", "undefined"});
    for (const std::string& flag : azri::ai::sanitizer_flags(both.sanitizers)) {
        with_flags.push_back(flag);
    }
    for (const char* tail : {"b.c", "main.c", "-o", "main.exe"}) {  // a.h is not compiled
        expected.emplace_back(tail);
        with_flags.emplace_back(tail);
    }
    CHECK(azri::ai::build_argv(Lang::c, dir, plain) == expected);
    CHECK(azri::ai::build_argv(Lang::c, dir, both) == with_flags);
    CHECK(with_flags.size() == expected.size() + 4);

    // Without a .c file the build names main.c, so a missing program fails the build.
    const fs::path empty = scratch.path() / "empty";
    fs::create_directories(empty);
    const std::vector<std::string> missing = azri::ai::build_argv(Lang::c, empty, plain);
    REQUIRE(missing.size() >= 3);
    CHECK(missing[missing.size() - 3] == "main.c");

    CHECK(azri::ai::run_argv(Lang::c, dir, plain, {"a", "b"}) ==
          std::vector<std::string>{azri::ai::path_utf8(dir / "main.exe"), "a", "b"});
}

TEST_CASE("c arm: its name and language, --arms takes it, not a default arm, cpp's tools") {
    CHECK(azri::ai::arm_name(Arm::c) == "c");
    CHECK(azri::ai::arm_lang(Arm::c) == Lang::c);
    CHECK(azri::ai::parse_run_arm("c") == Arm::c);
    CHECK(azri::ai::parse_arm("c") == Arm::c);
    CHECK_FALSE(azri::ai::is_azri_arm(Arm::c));
    CHECK_FALSE(azri::ai::is_mcp_arm(Arm::c));
    CHECK((std::find(azri::ai::known_arms.begin(), azri::ai::known_arms.end(), Arm::c) !=
           azri::ai::known_arms.end()));
    CHECK((std::find(azri::ai::all_arms.begin(), azri::ai::all_arms.end(), Arm::c) ==
           azri::ai::all_arms.end()));
    CHECK((azri::ai::all_arms.size() == 4U));
    // The text tools and allowed rules of cpp, for a task's argv and a suite step's.
    CHECK(azri::ai::claude_argv("claude", "m", Arm::c, "azri") ==
          azri::ai::claude_argv("claude", "m", Arm::cpp, "azri"));
    CHECK(azri::ai::claude_argv("claude", "m", Arm::c, "azri", 200, true) ==
          azri::ai::claude_argv("claude", "m", Arm::cpp, "azri", 200, true));
    CHECK(azri::ai::graded_toolchain(sanitized({"address"}), Arm::c).sanitizers ==
          std::vector<std::string>{"address"});
}

TEST_CASE("c arm: run refuses it without --suites; projects and chains never have c") {
    CHECK(azri::ai::suite_only_arm_error({Arm::python, Arm::c}, false).value_or("") ==
          "arm 'c' runs suites only: give --suites <id,...> (tasks and chains have no c "
          "programs)");
    CHECK_FALSE(azri::ai::suite_only_arm_error({Arm::c}, true).has_value());
    const std::vector<Arm> defaults(azri::ai::all_arms.begin(), azri::ai::all_arms.end());
    CHECK_FALSE(azri::ai::suite_only_arm_error(defaults, false).has_value());
    CHECK_FALSE(azri::ai::suite_only_arm_error({}, false).has_value());
    const azri::ai::Project project{};  // every task language
    CHECK(project.has(Lang::cpp));
    CHECK_FALSE(project.has(Lang::c));
}

TEST_CASE("c arm first messages name C11, main.c and the .c and .h files") {
    const azri::ai::Task green = one_case_task("greenfield");
    const std::string cpp = azri::ai::first_message(Arm::cpp, green, "", "R\n");
    const std::string c = azri::ai::first_message(Arm::c, green, "", "R\n");
    CHECK(c.starts_with("Write a program in C11 as the single file main.c in the current "
                        "directory.\n"));
    CHECK(c == replaced(replaced(cpp, "C++23", "C11"), "main.cpp", "main.c"));
    CHECK(c.find("REFERENCE") == std::string::npos);

    const std::vector<std::string> files{"graph.c", "graph.h", "main.c"};
    const std::string brown =
        azri::ai::first_message(Arm::c, one_case_task("brownfield"), "D\n", "R\n", &files);
    CHECK(brown.starts_with("The current directory holds a program in C11: the files graph.c, "
                            "graph.h, main.c, with main.c as the entry. Every .c and .h file in "
                            "the directory is part of the program.\nD\n"));

    // A suite step: the fixed part names main.c and its C11 build; the rest is cpp's.
    azri::ai::Suite suite;
    suite.id = "s";
    suite.command = "objgraph";
    suite.steps = 2;
    const std::string cpp_step = azri::ai::suite_first_message(Arm::cpp, suite, 1, "Spec.\n", "");
    const std::string c_step = azri::ai::suite_first_message(Arm::c, suite, 1, "Spec.\n", "");
    const std::string c_part =
        "your program is main.c in the current directory, run as ./main.exe, built from every .c "
        "file here as C11 with the benchmark's C flags.";
    CHECK(c_step.find(c_part) != std::string::npos);
    CHECK(c_step == replaced(cpp_step,
                             "your program is main.cpp in the current directory, run as "
                             "./main.exe, built from every .cpp file here with the benchmark's "
                             "C++ flags.",
                             c_part));
}

TEST_CASE("c arm report stage: a c build failure is the static_check stage, as for cpp") {
    using azri::ai::Stage;
    for (const std::string_view text :
         {std::string_view("build failed\nmain.c:3:5: error: use of undeclared identifier 'x'\n"),
          std::string_view("graph.c:9:1: error: expected ';' after expression\n"),
          std::string_view("ld.lld: error: undefined reference to `sum'\n")}) {
        CHECK(azri::ai::classify_tool_result("c", text) == Stage::static_check);
        CHECK(azri::ai::classify_tool_result("c", text) ==
              azri::ai::classify_tool_result("cpp", text));
    }
    CHECK(azri::ai::classify_tool_result("c", "Segmentation fault\n") == Stage::crash);
    CHECK(azri::ai::classify_tool_result("c", "fail one\n") == Stage::visible);
}

TEST_CASE("c arm judge: main.exe is the entry and --sanitize applies to c as to cpp") {
    azri::ai::JudgeRequest request;
    request.lang = Lang::c;
    request.eval_dir = "eval";
    request.tools = azri::ai::default_toolchain();
    const std::vector<std::string> entry = azri::ai::judge_entry_argv(request);
    REQUIRE(entry.size() == 1);
    CHECK(entry.front().ends_with("/eval/program/main.exe"));
    request.lang = Lang::cpp;
    CHECK(azri::ai::judge_entry_argv(request) == entry);
    CHECK_FALSE(azri::ai::judge_sanitized(request));
    request.tools.sanitizers = {"address"};
    for (const Lang lang : {Lang::c, Lang::cpp}) {
        request.lang = lang;
        CHECK(azri::ai::judge_sanitized(request));
    }
    request.lang = Lang::python;
    CHECK_FALSE(azri::ai::judge_sanitized(request));
}

TEST_CASE("sanitize c builds a three-file C11 program that no C++ compiler accepts") {
    const azri_test::ScratchDir scratch("ai_c_arm_test");
    const fs::path dir = scratch.path() / "c program";
    fs::create_directories(dir);
    write(dir / "main.c", c_only_main);
    write(dir / "sum.h", sum_h);
    write(dir / "sum.c", sum_c);
    const std::string cases =
        R"([{"name": "sum", "args": [], "files": {}, "stdout": "6 1\n", "exit": 0}])";
    std::string output;
    CHECK(run_test(dir, cases, azri::ai::default_toolchain(), output) == 0);
    INFO(output);
    CHECK(output == "pass sum\n1/1 passed\n");
    // The same files as C++ do not build: the C flags are what compiles them.
    const fs::path as_cpp = scratch.path() / "cpp program";
    fs::create_directories(as_cpp);
    write(as_cpp / "main.cpp", c_only_main);
    write(as_cpp / "sum.h", sum_h);
    write(as_cpp / "sum.cpp", sum_c);
    const azri::ai::BuildResult cpp_build =
        azri::ai::build(Lang::cpp, as_cpp, azri::ai::default_toolchain());
    CHECK_FALSE(cpp_build.ok);
    CHECK(cpp_build.output.find("error") != std::string::npos);
}

TEST_CASE("sanitize c address fails a heap over-read that passes without it") {
    const azri_test::ScratchDir scratch("ai_c_arm_test");
    const fs::path dir = scratch.path() / "overread";
    fs::create_directories(dir);
    write(dir / "main.c", overread_main);
    const std::string cases =
        R"([{"name": "probe", "args": [], "files": {}, "stdout": "3\n", "exit": 0}])";
    std::string plain;
    CHECK(run_test(dir, cases, azri::ai::default_toolchain(), plain) == 0);
    CHECK(plain == "pass probe\n1/1 passed\n");

    std::string checked;
    CHECK(run_test(dir, cases, sanitized({"address"}), checked) == 1);
    INFO(checked);
    CHECK(checked.starts_with("fail probe\n"));
    CHECK(checked.find("  actual stdout:\n3\n  sanitizer report:\n") != std::string::npos);
    CHECK(checked.find("AddressSanitizer: heap-buffer-overflow") != std::string::npos);
    CHECK(checked.ends_with("0/1 passed\n"));

    // Rule 3 of --sanitize on a case run: the reason names the SUMMARY line.
    const fs::path built = scratch.path() / "built";
    fs::create_directories(built);
    write(built / "main.c", overread_main);
    const Toolchain address = sanitized({"address"});
    REQUIRE(azri::ai::build(Lang::c, built, address).ok);
    const std::vector<CaseResult> results = azri::ai::run_cases(
        Lang::c, built, {Case{"probe", {}, {}, "3\n", 0}}, address, scratch.path() / "cases");
    REQUIRE(results.size() == 1);
    CHECK_FALSE(results.front().passed);
    CHECK(results.front().reason.starts_with("sanitizer: AddressSanitizer: heap-buffer-overflow"));
    CHECK(azri::ai::sanitizer_failed_names(results) == std::vector<std::string>{"probe"});
}
