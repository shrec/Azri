#pragma once

// The `validate` and `test` subcommands of azri_ai_bench
// (Docs/plans/2026-12-07-azri-p3.md). They live in the azri_ai library so the
// tests can run them in-process; azri_ai_bench.cpp only parses the command line.

#include <cstddef>
#include <filesystem>
#include <ostream>

#include "lang.hpp"

namespace azri::ai {

struct ValidateOptions {
    std::filesystem::path root = "bench/ai";
    std::size_t min_lines = 500;
    std::size_t min_tasks = 0;
    Toolchain tools;
    // Build directories; removed before and after the run.
    std::filesystem::path scratch;
};

// Gates 1-6. Every failure prints `invalid <path>: <reason>`; after all of them
// the result is 1. Success prints `<n> projects, <m> tasks valid` and returns 0.
// Without a Python interpreter it prints `python3 not found` and returns 1.
int validate_command(const ValidateOptions& options, std::ostream& out);

struct TestOptions {
    Lang lang = Lang::azri;
    std::filesystem::path cases;
    std::filesystem::path dir = ".";
    Toolchain tools;
};

// Builds the program in `dir`; on failure prints `build failed` and the build
// output cut to 8,000 bytes and returns 1. Otherwise prints `pass <name>` or a
// `fail <name>` block per case, then `<k>/<n> passed`; returns 0 only when every
// case passed. Cases run in `dir`/.azri_ai_cases, removed afterwards. An
// unreadable case file prints `invalid <path>: <reason>` and returns 2.
int test_command(const TestOptions& options, std::ostream& out);

}  // namespace azri::ai
