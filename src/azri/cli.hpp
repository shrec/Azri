#pragma once

#include <iosfwd>
#include <span>
#include <string_view>

namespace azri {

// Runs the azri command line. `args` excludes the program name.
// Returns the process exit code: 0 on success, 2 on a usage error.
int run_cli(std::span<const std::string_view> args, std::ostream& out, std::ostream& err);

}  // namespace azri
