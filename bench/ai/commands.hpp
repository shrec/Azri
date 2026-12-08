#pragma once

// The `validate` and `test` subcommands of azri_ai_bench
// (Docs/plans/2026-12-07-azri-p3.md). They live in the azri_ai library so the
// tests can run them in-process; azri_ai_bench.cpp only parses the command line.

#include <cstddef>
#include <filesystem>
#include <optional>
#include <ostream>
#include <string_view>

#include "lang.hpp"

namespace azri::ai {

// The most lines a state_k of a chain may have in main.azr (the plan's line
// budget: 40 lines below AZ-E0704's 800 for a model's own style). Every language
// is also held to the 2000-line project limit.
inline constexpr std::size_t max_azri_state_lines = 760;

// Which gates `validate` runs: `tasks` is gates 1-6, `chains` is gates 1 and 7-9,
// `all` (the default) is gates 1-9.
enum class ValidatePart { all, tasks, chains };

// "tasks" or "chains"; nullopt for any other text (the command line's `--part`).
std::optional<ValidatePart> parse_validate_part(std::string_view text);

struct ValidateOptions {
    std::filesystem::path root = "bench/ai";
    std::size_t min_lines = 500;
    std::size_t min_tasks = 0;
    // The line limit of a chain state's main.azr (gate 9); tests lower it.
    std::size_t max_azri_lines = max_azri_state_lines;
    ValidatePart part = ValidatePart::all;
    Toolchain tools;
    // Build directories; removed before and after the run.
    std::filesystem::path scratch;
    // Worker threads for the build-and-run units. 0 derives it from the core
    // count: max(1, cores - cores / 4), leaving 25% of the cores as headroom
    // (1 when the core count is unknown). The output never depends on it.
    std::size_t jobs = 0;
};

// Gates 1-9. Every failure prints `invalid <path>: <reason>`; after all of them
// the result is 1. Success prints `<n> projects, <m> tasks, <c> chains valid` and
// returns 0. Without a Python interpreter it prints `python3 not found` and
// returns 1.
// With part `tasks` only gates 1-6 run (chains are not loaded) and success prints
// `<n> projects, <m> tasks valid`; with `chains` gates 1 and 7-9 run, --min-tasks
// is not applied, and success prints `<n> projects, <c> chains valid`.
// Gates 7 and 8 (chains.hpp) are static and load the chains of <root>/chains (an
// absent directory means zero chains); gate 9 builds each chain's states.
// The units (one per project and language, then one per task and language) run
// on `jobs` threads. Gate 9 computes the state texts of a chain and language in
// order, then builds every state and runs every step's no-op and reference
// check as jobs of their own on the same threads. The lines print in the
// sequential order.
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
