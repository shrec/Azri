// Tests of hash16 (Docs/plans/2026-12-07-azri-p2a.md, "Contract").

#include <cstdint>
#include <string>

#include <doctest.h>

#include "azri/hash.hpp"

TEST_CASE("fnv1a64 matches the FNV-1a 64 reference values") {
    CHECK(azri::fnv1a64("") == 0xcbf29ce484222325ULL);
    CHECK(azri::fnv1a64("a") == 0xaf63dc4c8601ec8cULL);
}

TEST_CASE("hash16 prints sixteen lowercase hex digits") {
    CHECK(azri::hash16("") == "cbf29ce484222325");
    CHECK(azri::hash16("a") == "af63dc4c8601ec8c");
    CHECK(azri::hash16("foobar") == "85944171f73967e8");
    const std::string text = azri::hash16("module Calculator");
    CHECK(text.size() == 16);
    for (const char digit : text) {
        CHECK(((digit >= '0' && digit <= '9') || (digit >= 'a' && digit <= 'f')));
    }
}

TEST_CASE("hash16 changes with one byte and keeps leading zeros") {
    CHECK(azri::hash16("a") != azri::hash16("b"));
    CHECK(azri::hash16(std::string("a\0", 2)) != azri::hash16("a"));
    CHECK(azri::hash16("x").size() == 16);
}
