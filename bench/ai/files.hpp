#pragma once

// Whole-file reads and writes of the AI benchmark harness, in binary mode.

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace azri::ai {

// The bytes of a regular file, or nullopt when it cannot be read.
std::optional<std::string> read_file(const std::filesystem::path& path);

// Creates or truncates the file; false when it cannot be written completely.
bool write_file(const std::filesystem::path& path, std::string_view bytes);

// The number of lines: LF bytes, plus one for a last line without a final LF.
std::size_t count_lines(std::string_view text);

// At most the first `max_bytes` bytes of `text`.
std::string cut(std::string_view text, std::size_t max_bytes);

}  // namespace azri::ai
