#pragma once

#include <filesystem>
#include <iosfwd>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "azri/source.hpp"
#include "azri/typecheck.hpp"
#include "azri/vm.hpp"

namespace azri {

// Runs the azri command line (`--version`, `check`, `run`, `test`, `fmt`,
// `skeleton`; reference §8, toolchain §8.5). `args` excludes the program name. Program output and the test
// report go to `out`; diagnostics, panic reports and usage errors go to `err`.
// Returns the process exit code of reference §8.2: 0 success, 1 `ExitCode.Failure`
// or a failed test, 2 usage error, 3 an error diagnostic, 4 a runtime panic.
// `azri mcp` is served by main, not here.
// `call_rule` is the value of the environment variable AZRI_CALL_RULE, read once
// by `main` (toolchain reference §8.1, experiment only): absent means the
// reference rule, an unknown value is a usage error before any command runs.
int run_cli(std::span<const std::string_view> args, std::ostream& out, std::ostream& err,
            std::optional<std::string_view> call_rule = std::nullopt);

// The usage-error reason for an unknown AZRI_CALL_RULE value.
std::string unknown_call_rule_reason(std::string_view value);

enum class Command { check, run, test };

// `azri check|run|test [--json]` on a source that was already read: the check,
// then (run, test) the VM, with exactly the CLI's output and exit code.
// `program_args` reach `args()` under `run` and are ignored otherwise. `json`
// selects the JSON diagnostics and, under run and test, the JSON panic report
// (it overrides hooks.json_panic); the other hooks (step_limit, on_destroy) are
// passed to the VM. AZ-W0002 looks up the receipt of the file at source.path().
// `options` is the experiment-only call rule of the check (typecheck.hpp).
int run_command(Command command, const SourceFile& source,
                std::span<const std::string_view> program_args, bool json, std::ostream& out,
                std::ostream& err, const RunHooks& hooks = {}, const CheckOptions& options = {});

// run_command, except that AZ-W0002 looks up the receipt of `receipt_file` (the
// file on disk) while every report names source.path(): the workspace passes a
// workspace-relative path there and the file under its root here.
int run_command_with_receipt(Command command, const SourceFile& source,
                             const std::filesystem::path& receipt_file,
                             std::span<const std::string_view> program_args, bool json,
                             std::ostream& out, std::ostream& err, const RunHooks& hooks = {},
                             const CheckOptions& options = {});

}  // namespace azri
