#include <algorithm>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace {

constexpr std::int64_t kLow = std::numeric_limits<std::int64_t>::min();
constexpr std::int64_t kHigh = std::numeric_limits<std::int64_t>::max();

std::vector<std::string> split(const std::string& text, char separator, bool drop_final_empty) {
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (true) {
        const std::size_t at = text.find(separator, start);
        if (at == std::string::npos) {
            break;
        }
        parts.push_back(text.substr(start, at - start));
        start = at + 1;
    }
    if (!drop_final_empty || start < text.size()) {
        parts.push_back(text.substr(start));
    }
    return parts;
}

std::optional<std::int64_t> parse_int(const std::string& text) {
    const std::size_t first = (!text.empty() && text[0] == '-') ? 1 : 0;
    if (text.size() == first) {
        return std::nullopt;
    }
    for (std::size_t index = first; index < text.size(); ++index) {
        if (text[index] < '0' || text[index] > '9') {
            return std::nullopt;
        }
    }
    std::int64_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc() || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

bool read_file(const std::string& path, std::string& text) {
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error)) {
        return false;
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return false;
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    text = buffer.str();
    return true;
}

bool sum_rows(const std::vector<std::string>& lines, std::size_t column, std::int64_t& total) {
    total = 0;
    for (std::size_t row = 1; row < lines.size(); ++row) {
        if (lines[row].empty()) {
            continue;
        }
        const std::vector<std::string> fields = split(lines[row], ',', false);
        if (column >= fields.size()) {
            std::cout << "line " << row + 1 << ": missing field\n";
            return false;
        }
        const std::optional<std::int64_t> value = parse_int(fields[column]);
        if (!value) {
            std::cout << "line " << row + 1 << ": bad number\n";
            return false;
        }
        if ((*value > 0 && total > kHigh - *value) || (*value < 0 && total < kLow - *value)) {
            std::cout << "overflow\n";
            return false;
        }
        total += *value;
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> args(argv + 1, argv + argc);
    if (args.size() != 2) {
        std::cout << "usage: csvsum <file> <column>\n";
        return 1;
    }
    std::string text;
    if (!read_file(args[0], text)) {
        std::cout << "cannot read file\n";
        return 1;
    }
    if (text.empty()) {
        std::cout << "empty file\n";
        return 1;
    }
    const std::vector<std::string> lines = split(text, '\n', true);
    const std::vector<std::string> header = split(lines[0], ',', false);
    const auto found = std::find(header.begin(), header.end(), args[1]);
    if (found == header.end()) {
        std::cout << "no such column: " << args[1] << "\n";
        return 1;
    }
    std::int64_t total = 0;
    if (!sum_rows(lines, static_cast<std::size_t>(found - header.begin()), total)) {
        return 1;
    }
    std::cout << total << "\n";
    return 0;
}
