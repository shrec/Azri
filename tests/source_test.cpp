#include <cstddef>
#include <cstdint>
#include <string>

#include <doctest.h>

#include "azri/source.hpp"

namespace {

std::string to_crlf(const std::string& lf) {
    std::string out;
    for (const char ch : lf) {
        if (ch == '\n') {
            out += '\r';
        }
        out += ch;
    }
    return out;
}

}  // namespace

TEST_CASE("SourceFile exposes path and text") {
    const azri::SourceFile file("a.azr", "abc\n");
    CHECK(file.path() == "a.azr");
    CHECK(file.text() == "abc\n");
}

TEST_CASE("location is 1-based with byte columns") {
    const azri::SourceFile file("a.azr", "ab\ncde\n\nfg");
    CHECK(file.location(0).line == 1);
    CHECK(file.location(0).column == 1);
    CHECK(file.location(1).column == 2);
    CHECK(file.location(2).line == 1);  // the LF itself
    CHECK(file.location(2).column == 3);
    CHECK(file.location(3).line == 2);
    CHECK(file.location(3).column == 1);
    CHECK(file.location(5).line == 2);
    CHECK(file.location(5).column == 3);
    CHECK(file.location(7).line == 3);  // empty line
    CHECK(file.location(7).column == 1);
    CHECK(file.location(8).line == 4);
    CHECK(file.location(8).column == 1);
    CHECK(file.location(10).line == 4);  // end of text
    CHECK(file.location(10).column == 3);
}

TEST_CASE("location clamps offsets past the end") {
    const azri::SourceFile file("a.azr", "ab");
    CHECK(file.location(2).line == 1);
    CHECK(file.location(2).column == 3);
    CHECK(file.location(99).line == 1);
    CHECK(file.location(99).column == 3);
    const azri::SourceFile empty("e.azr", "");
    CHECK(empty.location(0).line == 1);
    CHECK(empty.location(0).column == 1);
}

TEST_CASE("columns count bytes, not characters") {
    const azri::SourceFile file("a.azr", "\xC3\xA9x\n");  // e-acute is 2 bytes
    CHECK(file.location(2).column == 3);
    CHECK(file.location(3).column == 4);
}

TEST_CASE("location is identical for LF and CRLF text") {
    const std::string lf = "ab\ncde\n\nfg\nlast";
    const azri::SourceFile lf_file("a.azr", lf);
    const azri::SourceFile crlf_file("a.azr", to_crlf(lf));
    std::size_t newlines_before = 0;
    for (std::size_t offset = 0; offset <= lf.size(); ++offset) {
        const auto lf_offset = static_cast<std::uint32_t>(offset);
        const auto crlf_offset = static_cast<std::uint32_t>(offset + newlines_before);
        CHECK(lf_file.location(lf_offset).line == crlf_file.location(crlf_offset).line);
        CHECK(lf_file.location(lf_offset).column == crlf_file.location(crlf_offset).column);
        if (offset < lf.size() && lf[offset] == '\n') {
            // The LF of a CRLF pair reports the same position as its CR.
            const auto lf_of_pair = static_cast<std::uint32_t>(offset + newlines_before + 1);
            CHECK(crlf_file.location(lf_of_pair).line == crlf_file.location(crlf_offset).line);
            CHECK(crlf_file.location(lf_of_pair).column ==
                  crlf_file.location(crlf_offset).column);
            ++newlines_before;
        }
    }
}

TEST_CASE("a CRLF file reports the same line and column for a token start") {
    const azri::SourceFile lf("a.azr", "one\ntwo\nthree\n");
    const azri::SourceFile crlf("a.azr", "one\r\ntwo\r\nthree\r\n");
    CHECK(lf.location(8).line == 3);  // 't' of "three"
    CHECK(lf.location(8).column == 1);
    CHECK(crlf.location(10).line == 3);
    CHECK(crlf.location(10).column == 1);
}

TEST_CASE("slice returns the span bytes and clamps") {
    const azri::SourceFile file("a.azr", "hello world");
    CHECK(file.slice(azri::Span{0, 5}) == "hello");
    CHECK(file.slice(azri::Span{6, 11}) == "world");
    CHECK(file.slice(azri::Span{3, 3}).empty());
    CHECK(file.slice(azri::Span{6, 99}) == "world");
    CHECK(file.slice(azri::Span{50, 60}).empty());
}
