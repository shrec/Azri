#include "azri/cli.hpp"

#include <ostream>

#include "azri/version.hpp"

namespace azri {

namespace {

constexpr int exit_ok = 0;
constexpr int exit_usage = 2;
constexpr std::string_view usage = "usage: azri --version\n";

}  // namespace

int run_cli(std::span<const std::string_view> args, std::ostream& out, std::ostream& err) {
    if (args.empty()) {
        err << usage;
        return exit_usage;
    }
    if (args.front() == "--version") {
        out << "azri " << version << '\n';
        return exit_ok;
    }
    err << "azri: unknown command '" << args.front() << "'\n" << usage;
    return exit_usage;
}

}  // namespace azri
