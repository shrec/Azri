#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

std::optional<std::int64_t> to_int64(const std::string& text);
std::optional<std::int64_t> sum_words(const std::vector<std::string>& words, std::size_t start);
std::optional<std::int64_t> sum_lines(const std::string& text);
