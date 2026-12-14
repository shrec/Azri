// Build and run per language (lang.hpp).

#include "lang.hpp"

#include <cstddef>
#include <system_error>
#include <utility>

#include "files.hpp"
#include "process.hpp"
#include "program.hpp"
#include "sanitize.hpp"

// bench/ai/CMakeLists.txt compiles the toolchain defaults in.
#if !defined(AZRI_AI_DEFAULT_AZRI) || !defined(AZRI_AI_DEFAULT_CXX) || \
    !defined(AZRI_AI_DEFAULT_PYTHON)
#error "bench/ai/CMakeLists.txt must define AZRI_AI_DEFAULT_AZRI, _CXX and _PYTHON"
#endif

namespace azri::ai {

namespace fs = std::filesystem;

namespace {

// The files the build compiles: every .py (python), every .cpp (cpp) or every .c (c) program
// file of `dir` in name order (list_program_files), or main.<ext> when there is none, so
// a missing program fails the build as it always did. A one-file program gives the
// argv it always had.
std::vector<std::string> compiled_files(Lang lang, const fs::path& dir) {
    std::vector<std::string> files;
    for (std::string& name : list_program_files(dir, lang)) {
        const bool compiled = lang == Lang::cpp ? name.ends_with(".cpp")
                              : lang == Lang::c ? name.ends_with(".c")
                                                : true;
        if (compiled) {
            files.push_back(std::move(name));
        }
    }
    if (files.empty()) {
        files.emplace_back(source_name(lang));
    }
    return files;
}

}  // namespace

bool is_native_lang(Lang lang) {
    return lang == Lang::cpp || lang == Lang::c;
}

bool is_task_lang(Lang lang) {
    return lang != Lang::c;
}

std::vector<std::string> build_argv(Lang lang, const fs::path& dir, const Toolchain& tools) {
    if (lang == Lang::azri) {
        return {path_utf8(tools.azri), "check", "main.azr"};
    }
    std::vector<std::string> argv;
    if (lang == Lang::python) {
        argv = {path_utf8(tools.python), "-m", "py_compile"};
    } else {
        const std::vector<std::string>& flags = lang == Lang::c ? tools.c_flags : tools.cxx_flags;
        argv = {path_utf8(tools.cxx)};
        argv.insert(argv.end(), flags.begin(), flags.end());
        const std::vector<std::string> sanitize = sanitizer_flags(tools.sanitizers);
        argv.insert(argv.end(), sanitize.begin(), sanitize.end());
    }
    const std::vector<std::string> files = compiled_files(lang, dir);
    argv.insert(argv.end(), files.begin(), files.end());
    if (is_native_lang(lang)) {
        argv.push_back("-o");
        argv.push_back("main.exe");
    }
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
    case Lang::c:
        argv = {path_utf8(dir / "main.exe")};
        break;
    }
    argv.insert(argv.end(), args.begin(), args.end());
    return argv;
}

namespace {

// Runs one case once in `case_dir`, which exists and is empty. The caller
// decides about a retry (run_cases).
CaseResult run_case(Lang lang, const fs::path& dir, const Case& item, const Toolchain& tools,
                    const fs::path& case_dir, std::chrono::milliseconds timeout) {
    CaseResult result;
    result.name = item.name;
    for (const auto& [name, text] : item.files) {
        if (!write_file(case_dir / utf8_path(name), text)) {
            result.stdout_text = "cannot write input file " + name + "\n";
            result.reason = "cannot write input file";
            return result;
        }
    }
    const ProcessResult run = run_process(run_argv(lang, dir, tools, item.args), case_dir, {},
                                          timeout, tools.environment);
    result.exit_code = run.exit_code;
    result.timed_out = run.timed_out;
    result.start_failed = !run.timed_out && run.exit_code == -1;
    result.stdout_text = normalize_newlines(run.out);
    result.passed = !run.timed_out && run.exit_code == item.exit_code &&
                    result.stdout_text == item.stdout_text;
    // Rule 3 of --sanitize (sanitize.hpp): a cpp or c run that exited by itself with a sanitizer
    // SUMMARY line on stderr fails, whatever its exit code and stdout. -fno-sanitize-recover
    // ends the program at the first report, so its exit and stdout rarely match anyway.
    if (is_native_lang(lang) && !tools.sanitizers.empty() && !run.timed_out) {
        if (const std::optional<std::string> summary = sanitizer_summary(run.err)) {
            result.passed = false;
            result.start_failed = false;  // it ran: it wrote the report
            result.sanitizer = cut(normalize_newlines(run.err), sanitizer_report_limit);
            result.reason = "sanitizer: " + *summary;
            return result;
        }
    }
    if (result.passed) {
        result.start_failed = false;  // a program that really exits with -1 ran fine
        return result;
    }
    if (run.timed_out) {
        result.reason = "timeout";
    } else if (result.start_failed) {
        result.reason = "could not start";
    } else if (run.exit_code != item.exit_code) {
        result.reason = "exit " + std::to_string(run.exit_code) + ", want " +
                        std::to_string(item.exit_code);
    } else {
        result.reason = "stdout differs";
    }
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
    if (name == "c") {
        return Lang::c;
    }
    return std::nullopt;
}

std::string_view lang_name(Lang lang) {
    switch (lang) {
    case Lang::azri:
        return "azri";
    case Lang::python:
        return "python";
    case Lang::c:
        return "c";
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
    case Lang::c:
        return "main.c";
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
    // `-x c` makes the C++ driver (clang++, g++) compile the files as C11.
    tools.c_flags = {"-x", "c", "-std=c11", "-O1"};
#ifdef _WIN32
    tools.cxx_flags.push_back("-static");
    tools.c_flags.push_back("-static");
#endif
    return tools;
}

BuildResult build(Lang lang, const fs::path& dir, const Toolchain& tools) {
    BuildResult result;
    const std::vector<std::string> argv = build_argv(lang, dir, tools);
    if (argv.front().empty()) {
        result.output = lang == Lang::python ? "python3 not found\n"
                                             : "no " + std::string(lang_name(lang)) + " tool\n";
        return result;
    }
    const ProcessResult run = run_process(argv, dir, {}, build_timeout, tools.environment);
    result.output = run.out + run.err;
    if (run.timed_out) {
        result.output += "build timed out after 120 s\n";
    }
    result.ok = !run.timed_out && run.exit_code == 0;
    return result;
}

std::vector<CaseResult> run_cases(Lang lang, const fs::path& dir, const std::vector<Case>& cases,
                                  const Toolchain& tools, const fs::path& scratch,
                                  std::chrono::milliseconds timeout) {
    std::error_code ignored;
    const fs::path program_dir = fs::absolute(dir, ignored);
    std::vector<CaseResult> results;
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const fs::path case_dir =
            fs::absolute(scratch / ("case-" + std::to_string(index + 1)), ignored);
        CaseResult result;
        // A run that timed out or could not start is run once more in a fresh,
        // empty directory; the second result is final. Any other run counts once.
        for (int attempt = 0; attempt < 2; ++attempt) {
            fs::remove_all(case_dir, ignored);
            fs::create_directories(case_dir, ignored);
            result = run_case(lang, program_dir, cases[index], tools, case_dir, timeout);
            fs::remove_all(case_dir, ignored);
            if (!result.timed_out && !result.start_failed) {
                break;
            }
        }
        results.push_back(std::move(result));
    }
    fs::remove(scratch, ignored);  // only when it is empty: it may be shared
    return results;
}

}  // namespace azri::ai
