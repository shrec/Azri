// G11 (Docs/specs/2026-12-07-azri-v0.2-design.md §2): the language reference
// plus the `azri mcp` tool schemas fit in 20,000 tokens, because an AI loads
// them into context. Docs/measurements/2026-12-07-p2a.md measured 0.4126 tokens
// per byte of Docs/reference/azri-mvp.md on claude-opus-5-5; the reference may
// use at most 18,500 tokens, about 44,800 bytes. This guard was 43,000 bytes; E2
// (Docs/specs/2026-12-08-azri-e2-design.md) raised it to 44,500 for the string
// built-ins and typed holes, then to the G11 ceiling of 44,800 for the ASCII
// byte classifiers. Further growth needs a removal or the compact reference.
// CR bytes are not counted, so a CRLF checkout measures the same text as an LF one.

#include <algorithm>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <string>

#include <doctest.h>

TEST_CASE("the language reference azri-mvp.md fits the G11 byte budget") {
    std::ifstream in(AZRI_SOURCE_DIR "/Docs/reference/azri-mvp.md", std::ios::binary);
    REQUIRE(in.is_open());
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    REQUIRE_FALSE(text.empty());
    const auto carriage_returns = static_cast<std::size_t>(std::count(text.begin(), text.end(), '\r'));
    const std::size_t size = text.size() - carriage_returns;
    CHECK_MESSAGE(size <= 44800, (std::string("azri-mvp.md is ") + std::to_string(size) + " bytes; G11 budget 44800"));
}

// Docs/specs/2026-12-08-azri-compact-reference.md §2: the compact reference
// states the same rules in at most 15,600 bytes, CR bytes not counted. It was 15,000 until
// R1-3 (Docs/plans/2026-12-09-azri-r1-3-named-all.md): the adopted named-all text is 15,538.
TEST_CASE("the compact language reference azri-compact.md fits its 15,600 byte budget") {
    std::ifstream in(AZRI_SOURCE_DIR "/Docs/reference/azri-compact.md", std::ios::binary);
    REQUIRE(in.is_open());
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    REQUIRE_FALSE(text.empty());
    const auto carriage_returns = static_cast<std::size_t>(std::count(text.begin(), text.end(), '\r'));
    const std::size_t size = text.size() - carriage_returns;
    CHECK_MESSAGE(size <= 15600, (std::string("azri-compact.md is ") + std::to_string(size) + " bytes; budget 15600"));
}
