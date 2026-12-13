#pragma once

// Languages of the AI benchmark: how a program is built and run
// (Docs/plans/2026-12-07-azri-p3.md, Contract "Programs"; the two forms of a
// program are in program.hpp). `D` is the program directory, holding exactly the
// program's files; cwd is `D` for the build and a fresh case directory for a run.
//
//   azri    build: <azri> check main.azr                   run: <azri> run D/main.azr <args>
//   python  build: <python> -m py_compile <every .py>      run: <python> D/main.py <args>
//   cpp     build: <cxx> <cxxflags> <every .cpp> -o main.exe run: D/main.exe <args>
//
// The files are D's program files in name order (list_program_files); a one-file
// program gives `main.py` and `main.cpp`. The build has 120 s and each case 10 s.

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "cases.hpp"
#include "process.hpp"

namespace azri::ai {

inline constexpr std::chrono::seconds build_timeout{120};
inline constexpr std::chrono::seconds case_timeout{10};

enum class Lang { azri, python, cpp };

std::optional<Lang> parse_lang(std::string_view name);  // "azri" | "python" | "cpp"
std::string_view lang_name(Lang lang);                   // the inverse of parse_lang
std::string_view source_name(Lang lang);                 // main.azr | main.py | main.cpp

struct Toolchain {
    std::filesystem::path azri, cxx, python;  // python is empty when none was found
    std::vector<std::string> cxx_flags;
    // Set in every build and case process of this Toolchain only; empty: they inherit the
    // environment of the bench.
    Environment environment{};
    // `--sanitize <list>` (sanitize.hpp): `address` and/or `undefined`, in the given order.
    // Not empty: cpp builds add the sanitizer flags and a cpp case fails on a sanitizer
    // report. Empty (the default): every build and run is unchanged.
    std::vector<std::string> sanitizers{};
};

// Compiled-in defaults: $<TARGET_FILE:azri>, CMAKE_CXX_COMPILER, the
// Python3_EXECUTABLE that find_package(Python3) found, and the flags
// -std=c++23 -O1, plus -static on Windows.
Toolchain default_toolchain();

struct BuildResult {
    bool ok = false;
    std::string output;  // stdout then stderr, or the reason the build could not run
};

BuildResult build(Lang lang, const std::filesystem::path& dir, const Toolchain& tools);

// The argv of build: for cpp `<cxx> <cxx_flags> [sanitizer_flags] <files> -o main.exe`, the
// sanitizer flags only when `tools.sanitizers` is not empty (sanitize.hpp).
std::vector<std::string> build_argv(Lang lang, const std::filesystem::path& dir,
                                    const Toolchain& tools);

// The argv that runs the built program of `dir` with `args` (the run column above); a case
// and `exec` (commands.hpp) run it.
std::vector<std::string> run_argv(Lang lang, const std::filesystem::path& dir,
                                  const Toolchain& tools, const std::vector<std::string>& args);

struct CaseResult {
    std::string name;
    bool passed = false;
    int exit_code = -1;
    std::string stdout_text;  // with every \r\n replaced by \n
    bool timed_out = false;
    bool start_failed = false;  // the process could not start (exit -1, no timeout)
    // Why a failed case failed, empty when it passed: "timeout", "could not
    // start", "cannot write input file", "sanitizer: <summary>" (sanitize.hpp),
    // "exit <got>, want <want>" or "stdout differs" (an exit mismatch is reported
    // before a stdout mismatch). A suite test (suites.hpp) has `failed: <line>`,
    // `sanitizer: <summary>`, or "skipped" on a test that passed because pytest skipped it.
    std::string reason;
    // A cpp run with sanitizers whose stderr has a sanitizer SUMMARY line: that stderr,
    // \r\n replaced by \n, cut to 2000 bytes. A suite test (suites.hpp): the sanitizer
    // reports logged while it ran, cut to 2000 bytes. Empty otherwise.
    std::string sanitizer{};
};

// Runs every case on the built program in `dir`. Case k runs in the fresh
// directory `scratch`/case-k holding its files, which is removed afterwards.
// A case passes when it did not time out, its exit code equals `exit`, and its
// normalized stdout equals `stdout` byte for byte. A run that timed out or could
// not start is run once more in a fresh empty directory and the second result is
// final; a run that exited by itself is never repeated. `timeout` is per run.
std::vector<CaseResult> run_cases(Lang lang, const std::filesystem::path& dir,
                                  const std::vector<Case>& cases, const Toolchain& tools,
                                  const std::filesystem::path& scratch,
                                  std::chrono::milliseconds timeout = case_timeout);

}  // namespace azri::ai
