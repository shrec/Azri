#pragma once

#include <iosfwd>
#include <span>
#include <string_view>

namespace azri {

// Runs the azri command line (`--version`, `check`, `run`, `test`, `fmt`;
// reference §8). `args` excludes the program name. Program output and the test
// report go to `out`; diagnostics, panic reports and usage errors go to `err`.
// Returns the process exit code of reference §8.2: 0 success, 1 `ExitCode.Failure`
// or a failed test, 2 usage error, 3 an error diagnostic, 4 a runtime panic.
int run_cli(std::span<const std::string_view> args, std::ostream& out, std::ostream& err);

}  // namespace azri
