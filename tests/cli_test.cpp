#include <array>
#include <sstream>
#include <string_view>

#include <doctest.h>

#include "azri/cli.hpp"

TEST_CASE("--version prints name and version") {
    std::ostringstream out, err;
    std::array<std::string_view, 1> args{"--version"};
    CHECK(azri::run_cli(args, out, err) == 0);
    CHECK(out.str() == "azri 0.0.0\n");
    CHECK(err.str().empty());
}

TEST_CASE("no arguments prints usage to stderr and exits 2") {
    std::ostringstream out, err;
    CHECK(azri::run_cli({}, out, err) == 2);
    CHECK(out.str().empty());
    CHECK(err.str() == "usage: azri --version\n");
}

TEST_CASE("unknown command is reported and exits 2") {
    std::ostringstream out, err;
    std::array<std::string_view, 1> args{"frobnicate"};
    CHECK(azri::run_cli(args, out, err) == 2);
    CHECK(out.str().empty());
    CHECK(err.str() == "azri: unknown command 'frobnicate'\nusage: azri --version\n");
}
