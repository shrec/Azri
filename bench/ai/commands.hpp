#pragma once

// The `validate` and `test` subcommands of azri_ai_bench
// (Docs/plans/2026-12-07-azri-p3.md). They live in the azri_ai library so the
// tests can run them in-process; azri_ai_bench.cpp only parses the command line.

#include <charconv>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "chains.hpp"
#include "lang.hpp"
#include "program.hpp"
#include "sanitize.hpp"

namespace azri::ai {

// The most lines a state_k of a chain may have in main.azr, and every single .azr
// file of a directory-form program in gate 1 and gate 9 (the plan's line budget: 40
// lines below AZ-E0704's 800 for a model's own style). Every language is also held
// to the program limit: 2000 lines one-file, 12000 directory form (program.hpp).
inline constexpr std::size_t max_azri_state_lines = 760;

// Which gates `validate` runs: `tasks` is gates 1-6, `chains` is gates 1 and 7-9,
// `all` (the default) is gates 1-9.
enum class ValidatePart { all, tasks, chains };

// "tasks" or "chains"; nullopt for any other text (the command line's `--part`).
std::optional<ValidatePart> parse_validate_part(std::string_view text);

// Shard `index` of `count` (`--shard K/N`, 1 <= K <= N <= max_validate_shards).
inline constexpr std::size_t max_validate_shards = 8;
struct ValidateShard {
    std::size_t index = 1;
    std::size_t count = 1;
};

// "K/N" as two plain decimal integers; nullopt for any other text, K or N zero,
// K > N or N > max_validate_shards.
inline std::optional<ValidateShard> parse_validate_shard(std::string_view text) {
    const std::size_t slash = text.find('/');
    const auto number = [](std::string_view digits) -> std::optional<std::size_t> {
        std::size_t value = 0;
        const char* const last = digits.data() + digits.size();
        const auto [end, error] = std::from_chars(digits.data(), last, value);
        if (digits.empty() || error != std::errc() || end != last) {
            return std::nullopt;
        }
        return value;
    };
    if (slash == std::string_view::npos) {
        return std::nullopt;
    }
    const std::optional<std::size_t> index = number(text.substr(0, slash));
    const std::optional<std::size_t> count = number(text.substr(slash + 1));
    if (!index || !count || *index == 0 || *index > *count || *count > max_validate_shards) {
        return std::nullopt;
    }
    return ValidateShard{*index, *count};
}

// The command line's `--shard <text>` next to `--part` (nullopt when not given) and
// whether `--min-tasks` was given: the reason it is a usage error, or nullopt and
// `shard` set. A shard needs `--part tasks` and excludes `--min-tasks`.
inline std::optional<std::string> parse_shard_option(std::string_view text,
                                                     std::optional<ValidatePart> part,
                                                     bool min_tasks_given, ValidateShard& shard) {
    const std::optional<ValidateShard> parsed = parse_validate_shard(text);
    if (!parsed) {
        return "--shard needs K/N with 1 <= K <= N <= " + std::to_string(max_validate_shards);
    }
    if (part != ValidatePart::tasks) {
        return "--shard needs --part tasks";
    }
    if (min_tasks_given) {
        return "--shard cannot be combined with --min-tasks";
    }
    shard = *parsed;
    return std::nullopt;
}

struct ValidateOptions {
    std::filesystem::path root = "bench/ai";
    std::size_t min_lines = 500;
    std::size_t min_tasks = 0;
    // The line limit of a chain state's main.azr (gate 9) and of each .azr file of a
    // directory-form program (gates 1 and 9); tests lower it.
    std::size_t max_azri_lines = max_azri_state_lines;
    ValidatePart part = ValidatePart::all;
    // Run only this shard of the `tasks` part (validate_command). Needs part `tasks`
    // and min_tasks 0, else validate_command prints a reason and returns 2.
    std::optional<ValidateShard> shard;
    Toolchain tools;
    // The parent of the build directories. Each run uses its own directory below it
    // (validate_scratch), removed before and after the run, so runs of different
    // parts or shards over the same scratch never share files.
    std::filesystem::path scratch;
    // Worker threads for the build-and-run units. 0 derives it from the core
    // count: max(1, cores - cores / 4), leaving 25% of the cores as headroom
    // (1 when the core count is unknown). The output never depends on it.
    std::size_t jobs = 0;
};

// The directory of one run below ValidateOptions::scratch: `tasks-K-of-N` for a
// shard, else `tasks`, `chains` or `all` by the part.
inline std::filesystem::path validate_scratch(const ValidateOptions& options) {
    if (options.shard) {
        return options.scratch / ("tasks-" + std::to_string(options.shard->index) + "-of-" +
                                  std::to_string(options.shard->count));
    }
    return options.scratch / (options.part == ValidatePart::tasks    ? "tasks"
                              : options.part == ValidatePart::chains ? "chains"
                                                                     : "all");
}

// Gates 1-9. Every failure prints `invalid <path>: <reason>`; after all of them
// the result is 1. Success prints `<n> projects, <m> tasks, <c> chains valid` and
// returns 0. Without a Python interpreter it prints `python3 not found` and
// returns 1.
// With part `tasks` only gates 1-6 run (chains are not loaded) and success prints
// `<n> projects, <m> tasks valid`; with `chains` gates 1 and 7-9 run, --min-tasks
// is not applied, and success prints `<n> projects, <c> chains valid`.
// With a shard K/N (part `tasks`) the units of the projects and tasks whose
// corpus index is K - 1 modulo N run (all three languages of each), and every
// unit of the full run is in exactly one shard. A shard also builds, without a
// report, the base programs its tasks need; the owning shard reports them. It
// prints its lines in the full run's relative order, the corpus load errors only
// in shard 1, and on success `shard K/N: <n> projects, <m> tasks valid` over the
// projects and tasks it owns.
// Gates 7 and 8 (chains.hpp) are static and load the chains of <root>/chains (an
// absent directory means zero chains); gate 9 builds each chain's states, in a
// language with refs_through k only state_1..state_k (chain_states).
// The units (one per project and language, then one per task and language) run
// on `jobs` threads. Gate 9 computes the state texts of a chain and language in
// order, then builds every state and runs every step's no-op and reference
// check as jobs of their own on the same threads. The lines print in the
// sequential order.
int validate_command(const ValidateOptions& options, std::ostream& out);

// The states state_1..state_m of `chain` in `lang`, in order: the project's program with
// each step's reference applied to the result of the step before (apply_step). The list
// stops after step chain.refs(lang): a language with refs_through k gets state_1..state_k
// at most, so gate 9 checks only those. The step
// whose reference does not apply ends the list and is stored in `apply_error`. nullopt
// when the project's program cannot be read; the reasons are appended to `errors`.
std::optional<std::vector<Program>> chain_states(const Chain& chain, Lang lang,
                                                 std::vector<std::string>& errors,
                                                 std::optional<ApplyFailure>& apply_error);

// Writes `files` into the fresh directory `dir` (removed and created first) and builds
// them there, so no build product lands in the corpus. `validate` and `gen-cases` both
// build a state this way.
BuildResult build_program_files(Lang lang, const ProgramFiles& files,
                                const std::filesystem::path& dir, const Toolchain& tools);

// The `--name value` options of a command line, by name.
using CommandOptions = std::map<std::string, std::string, std::less<>>;

// default_toolchain() with the command line's --azri, --cxx and --python paths and its
// --sanitize list (already accepted by sanitize_list_error): the toolchain of validate, test,
// run, gen-cases and judge.
inline Toolchain command_toolchain(const CommandOptions& options) {
    Toolchain tools = default_toolchain();
    const auto path = [&options](std::string_view name, std::filesystem::path& target) {
        const auto found = options.find(name);
        if (found != options.end()) {
            target = utf8_path(found->second);
        }
    };
    path("--azri", tools.azri);
    path("--cxx", tools.cxx);
    path("--python", tools.python);
    const auto sanitize = options.find("--sanitize");
    tools.sanitizers = parse_sanitize_list(sanitize == options.end() ? "" : sanitize->second);
    return tools;
}

struct TestOptions {
    Lang lang = Lang::azri;
    std::filesystem::path cases;
    std::filesystem::path dir = ".";
    // The form of the task's project (`--form`); one-file when not given, which is
    // greenfield and every test.sh written before the directory form existed.
    ProgramForm form = ProgramForm::one_file;
    Toolchain tools;
};

// The scratch directory of `test` below `dir`: a dot name, so it is never a program
// file (list_program_files) and never part of a session's program.
inline constexpr std::string_view test_scratch_name = ".azri_ai_test";

// Judges exactly what the hidden evaluation judges: the session program of `dir`
// (read_session_program with `form`; in the one-file form main.<ext> alone) is
// copied to `dir`/.azri_ai_test, built and run there, and that directory is removed
// afterwards. An unreadable case file prints `invalid <path>: <reason>` and returns
// 2; a program file that cannot be read prints `cannot read the program` and
// returns 2. Without main.<ext> it prints `build failed` and `no main.<ext> in the
// workspace` and returns 1; a failed build prints `build failed` and the build
// output cut to 8,000 bytes and returns 1. Otherwise prints `pass <name>` or a
// `fail <name>` block per case, then `<k>/<n> passed`; returns 0 only when every
// case passed. Cases run in `dir`/.azri_ai_test/cases.
// With sanitizers (`--sanitize`, sanitize.hpp) a case failed by a sanitizer report adds
// `  sanitizer report:` and that report after its stdout blocks.
int test_command(const TestOptions& options, std::ostream& out);

// The workspace's test.sh, which runs `test` as `run` judges (Docs/measurements/2026-12-07-p3.md,
// "Workspace and hidden cases"): `#!/bin/sh` and one line
// `exec '<bench>' test --lang <l> --cases visible.json [--form directory] [--azri '<p>']
// [--cxx '<p>'] [--python '<p>'] [--sanitize <list>]`. A path is single-quoted with `/`
// separators and each `'` written as '\''; an empty path and an empty sanitizer list are left
// out, so without them the script is what it always was.
std::string test_script(const std::filesystem::path& bench, Lang lang, ProgramForm form,
                        const Toolchain& tools);

// ---- `exec` and run.sh (a suite step's workspace, suite_run.hpp) ----

// The scratch directory of `exec` below `dir`: a dot name, like test_scratch_name, so its
// copy and build products are never a program file, never judged and never saved.
inline constexpr std::string_view exec_scratch_name = ".azri_ai_run";

struct ExecOptions {
    Lang lang = Lang::azri;
    std::filesystem::path dir = ".";
    Toolchain tools;
    std::vector<std::string> args;  // the program's arguments, exactly as given after `--`
    std::string input;              // the program's standard input, byte for byte
};

// The most bytes of standard input `exec` passes to the program; more is refused (exit 2).
inline constexpr std::size_t max_exec_input = std::size_t{64} * 1024 * 1024;

// Builds the session program of `dir` in the directory form (read_session_program) in a copy
// at `dir`/.azri_ai_run with build() and `tools` (the judge's build and flags, sanitizers
// included), then runs it (run_argv) with exactly `args` in the current directory, with
// `input` as its standard input (empty: an empty stdin) and case_timeout. Writes the
// program's stdout to `out` and its stderr to `err` unchanged and returns its exit code. The
// copy is removed on every return path. A program file that cannot be read prints `cannot
// read the program` to `err` and returns 2; without main.<ext> or when the build fails it
// prints `build failed` and the build output (cut to 8,000 bytes) to `out` and returns 1. A
// program that does not end within case_timeout is stopped (`exec: the program did not end
// within 10 s and was stopped`, exit 124); one that cannot start prints the reason (exit 127).
int exec_command(const ExecOptions& options, std::ostream& out, std::ostream& err);

// `azri_ai_bench exec --lang <l> [--dir .] [--azri <p>] [--cxx <p>] [--python <p>]
// [--sanitize <list>] [-- <args>...]`: the options up to `--`, every word after it an argument
// of the program. A usage error prints the reason and the exec usage to `err` and returns 2.
// It reads its own standard input to the end (binary on Windows, as stdout and stderr are
// written) and passes it to exec_command as `input`; an empty or closed stdin gives the
// program an empty one. Reading happens before the build and is not under case_timeout, so a
// stdin that is never closed blocks `exec` itself. More than max_exec_input bytes print
// `exec: standard input is over <n> bytes` to `err` and return 2.
int exec_main(std::span<const std::string_view> args, std::ostream& out, std::ostream& err);

// The run.sh of a suite step's workspace: `#!/bin/sh` and one line
// `exec '<bench>' exec --lang <l> --dir . [--azri '<p>'] [--cxx '<p>'] [--python '<p>']
// [--sanitize <list>] -- "$@"`, the toolchain options written as test_script writes them, so
// `bash run.sh <args>` builds as the judge builds and passes the args through unchanged.
std::string run_script(const std::filesystem::path& bench, Lang lang, const Toolchain& tools);

}  // namespace azri::ai
