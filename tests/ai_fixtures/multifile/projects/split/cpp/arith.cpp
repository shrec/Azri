#include "arith.hpp"

#include <charconv>
#include <system_error>

std::optional<std::int64_t> to_int64(const std::string& text) {
    const std::size_t first = !text.empty() && text[0] == '-' ? 1 : 0;
    if (first == text.size()) {
        return std::nullopt;
    }
    for (std::size_t index = first; index < text.size(); ++index) {
        if (text[index] < '0' || text[index] > '9') {
            return std::nullopt;
        }
    }
    std::int64_t value = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc()) {
        return std::nullopt;
    }
    return value;
}

std::optional<std::int64_t> sum_words(const std::vector<std::string>& words, std::size_t start) {
    std::int64_t total = 0;
    for (std::size_t index = start; index < words.size(); ++index) {
        const std::optional<std::int64_t> value = to_int64(words[index]);
        if (!value) {
            return std::nullopt;
        }
        total = total + *value;
    }
    return total;
}

std::optional<std::int64_t> sum_lines(const std::string& text) {
    std::int64_t total = 0;
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        if (end > start) {
            const std::optional<std::int64_t> value = to_int64(text.substr(start, end - start));
            if (!value) {
                return std::nullopt;
            }
            total = total + *value;
        }
        start = end + 1;
    }
    return total;
}
