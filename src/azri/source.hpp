#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace azri {

// A byte range of a source file; `end` is exclusive (reference §7.1).
struct Span {
    std::uint32_t start;
    std::uint32_t end;
};

// 1-based line and column; columns count bytes (reference §7.1).
struct LineColumn {
    std::uint32_t line;
    std::uint32_t column;
};

// Immutable source text plus a line table. Lines end at LF; a CR directly before
// the LF is part of the line terminator, so LF and CRLF files give identical
// line/column results for corresponding positions.
class SourceFile {
public:
    SourceFile(std::string path, std::string text);

    const std::string& path() const;
    std::string_view text() const;

    // Offsets past the end of the text are clamped to the end.
    LineColumn location(std::uint32_t offset) const;

    // The bytes of `span`, clamped to the text.
    std::string_view slice(Span span) const;

private:
    std::string path_;
    std::string text_;
    std::vector<std::uint32_t> line_starts_;
};

}  // namespace azri
