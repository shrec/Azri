// Build and run per language (lang.hpp).

#include "lang.hpp"

#include <cstddef>
#include <system_error>
#include <utility>

#include "files.hpp"
#include "process.hpp"

// bench/ai/CMakeLists.txt compiles the toolchain defaults in.
#if !defined(AZRI_AI_DEFAULT_AZRI) || !defined(AZRI_AI_DEFAULT_CXX) || \
    !defined(AZRI_AI_DEFAULT_PYTHON)
#error "bench/ai/CMakeLists.txt must define AZRI_AI_DEFAULT_AZRI, _CXX and _PYTHON"
#endif

namespace azri::ai {

namespace fs = std::filesystem;

namespace {

std::vector<std::string> build_argv(Lang lang, const Toolchain& tools) {
    switch (lang) {
    case Lang::azri:
        return {path_utf8(tools.azri), "check", "main.azr"};
    case Lang::python:
        return {path_utf8(tools.python), "-m", "py_compile", "main.py"};
    case Lang::cpp:
        break;
    }
    std::vector<std::string> argv{path_utf8(tools.cxx)};
    argv.insert(argv.end(), tools.cxx_flags.begin(), tools.cxx_flags.end());
    argv.push_back("main.cpp");
    argv.push_back("-o");
    argv.push_back("main.exe");
    return argv;
}

std::vector<std::string> run_argv(Lang lang, const fs::path& dir, const Toolchain& tools,
                                  const std::vector<std::string>& args) {
    std::vector<std::string> argv;
    switch (lang) {
    case Lang::azri:
        argv = {path_utf8(tools.azri), "run", path_utf8(dir / "main.azr")};
        break;
    case Lang::python:
        argv = {path_utf8(tools.python), path_utf8(dir / "main.py")};
        break;
    case Lang::cpp:
        argv = {path_utf8(dir / "main.exe")};
        break;
    }
    argv.insert(argv.end(), args.begin(), args.end());
    return argv;
}

// Runs one case in `case_dir`, which exists and is empty.
CaseResult run_case(Lang lang, const fs::path& dir, const Case& item, const Toolchain& tools,
                    const fs::path& case_dir) {
    CaseResult result;
    result.name = item.name;
    for (const auto& [name, text] : item.files) {
        if (!write_file(case_dir / utf8_path(name), text)) {
            result.stdout_text = "cannot write input file " + name + "\n";
            return result;
        }
    }
    const ProcessResult run = run_process(run_argv(lang, dir, tools, item.args), case_dir, {},
                                          case_timeout);
    result.exit_code = run.exit_code;
    result.timed_out = run.timed_out;
    result.stdout_text = normalize_newlines(run.out);
    result.passed = !run.timed_out && run.exit_code == item.exit_code &&
                    result.stdout_text == item.stdout_text;
    return result;
}

}  // namespace

std::optional<Lang> parse_lang(std::string_view name) {
    if (name == "azri") {
        return Lang::azri;
    }
    if (name == "python") {
        return Lang::python;
    }
    if (name == "cpp") {
        return Lang::cpp;
    }
    return std::nullopt;
}

std::string_view lang_name(Lang lang) {
    switch (lang) {
    case Lang::azri:
        return "azri";
    case Lang::python:
        return "python";
    case Lang::cpp:
        break;
    }
    return "cpp";
}

std::string_view source_name(Lang lang) {
    switch (lang) {
    case Lang::azri:
        return "main.azr";
    case Lang::python:
        return "main.py";
    case Lang::cpp:
        break;
    }
    return "main.cpp";
}

Toolchain default_toolchain() {
    Toolchain tools;
    tools.azri = utf8_path(AZRI_AI_DEFAULT_AZRI);
    tools.cxx = utf8_path(AZRI_AI_DEFAULT_CXX);
    tools.python = utf8_path(AZRI_AI_DEFAULT_PYTHON);
    tools.cxx_flags = {"-std=c++23", "-O1"};
#ifdef _WIN32
    tools.cxx_flags.push_back("-static");
#endif
    return tools;
}

BuildResult build(Lang lang, const fs::path& dir, const Toolchain& tools) {
    BuildResult result;
    const std::vector<std::string> argv = build_argv(lang, tools);
    if (argv.front().empty()) {
        result.output = lang == Lang::python ? "python3 not found\n"
                                             : "no " + std::string(lang_name(lang)) + " tool\n";
        return result;
    }
    const ProcessResult run = run_process(argv, dir, {}, build_timeout);
    result.output = run.out + run.err;
    if (run.timed_out) {
        result.output += "build timed out after 120 s\n";
    }
    result.ok = !run.timed_out && run.exit_code == 0;
    return result;
}

std::vector<CaseResult> run_cases(Lang lang, const fs::path& dir, const std::vector<Case>& cases,
                                  const Toolchain& tools, const fs::path& scratch) {
    std::error_code ignored;
    const fs::path program_dir = fs::absolute(dir, ignored);
    std::vector<CaseResult> results;
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const fs::path case_dir =
            fs::absolute(scratch / ("case-" + std::to_string(index + 1)), ignored);
        fs::remove_all(case_dir, ignored);
        fs::create_directories(case_dir, ignored);
        results.push_back(run_case(lang, program_dir, cases[index], tools, case_dir));
        fs::remove_all(case_dir, ignored);
    }
    fs::remove(scratch, ignored);  // only when it is empty: it may be shared
    return results;
}

}  // namespace azri::ai
