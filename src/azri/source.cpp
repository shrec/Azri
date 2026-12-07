#include "azri/source.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace azri {

SourceFile::SourceFile(std::string path, std::string text)
    : path_(std::move(path)), text_(std::move(text)) {
    line_starts_.push_back(0);
    for (std::size_t i = 0; i < text_.size(); ++i) {
        if (text_[i] == '\n') {
            line_starts_.push_back(static_cast<std::uint32_t>(i + 1));
        }
    }
}

const std::string& SourceFile::path() const {
    return path_;
}

std::string_view SourceFile::text() const {
    return text_;
}

LineColumn SourceFile::location(std::uint32_t offset) const {
    std::size_t position = std::min<std::size_t>(offset, text_.size());
    // An offset on the LF of a CRLF pair reports the position of the CR, which is
    // where the LF sits in the equivalent LF-only file.
    if (position > 0 && position < text_.size() && text_[position] == '\n' &&
        text_[position - 1] == '\r') {
        --position;
    }
    const auto next_line = std::upper_bound(line_starts_.begin(), line_starts_.end(),
                                            static_cast<std::uint32_t>(position));
    const auto line = static_cast<std::uint32_t>(next_line - line_starts_.begin());
    const std::uint32_t line_start = line_starts_[line - 1];
    return LineColumn{line, static_cast<std::uint32_t>(position) - line_start + 1};
}

std::string_view SourceFile::slice(Span span) const {
    const std::size_t start = std::min<std::size_t>(span.start, text_.size());
    const std::size_t end = std::clamp<std::size_t>(span.end, start, text_.size());
    return std::string_view(text_).substr(start, end - start);
}

}  // namespace azri
