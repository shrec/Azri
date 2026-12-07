#include <charconv>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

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

int report(const std::optional<std::int64_t>& total) {
    if (!total) {
        std::cout << "not a number\n";
        return 1;
    }
    std::cout << *total << "\n";
    return 0;
}

int main(int argc, char** argv) {
    const std::vector<std::string> words(argv + 1, argv + argc);
    if (words.empty()) {
        std::cout << "usage: add <numbers...> | file <path>\n";
        return 1;
    }
    const std::string command = words[0];
    if (command == "add") {
        return report(sum_words(words, 1));
    }
    if (command == "file") {
        if (words.size() != 2) {
            std::cout << "usage: file <path>\n";
            return 1;
        }
        std::ifstream file(words[1], std::ios::binary);
        if (!file) {
            std::cout << "cannot read file\n";
            return 1;
        }
        const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        return report(sum_lines(text));
    }
    std::cout << "unknown command " << command << "\n";
    return 1;
}
