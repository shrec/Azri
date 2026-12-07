#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace {

bool is_digit(char ch) {
    return ch >= '0' && ch <= '9';
}

bool is_letter(char ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
}

std::optional<std::string> encode(const std::string& line) {
    std::string output;
    std::size_t index = 0;
    while (index < line.size()) {
        if (!is_letter(line[index])) {
            return std::nullopt;
        }
        std::size_t run = 1;
        while (index + run < line.size() && line[index + run] == line[index]) {
            ++run;
        }
        output += std::to_string(run) + line[index];
        index += run;
    }
    return output;
}

std::optional<std::string> decode(const std::string& line) {
    std::string output;
    std::size_t index = 0;
    while (index < line.size()) {
        const std::size_t start = index;
        std::size_t count = 0;
        while (index < line.size() && index - start < 4 && is_digit(line[index])) {
            count = count * 10 + static_cast<std::size_t>(line[index] - '0');
            ++index;
        }
        const std::size_t digits = index - start;
        if (digits < 1 || digits > 3 || line[start] == '0') {
            return std::nullopt;
        }
        if (index >= line.size() || !is_letter(line[index])) {
            return std::nullopt;
        }
        output.append(count, line[index]);
        ++index;
    }
    return output;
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

}  // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> args(argv + 1, argv + argc);
    if (args.size() != 2 || (args[0] != "encode" && args[0] != "decode")) {
        std::cout << "usage: rle <encode|decode> <file>\n";
        return 1;
    }
    std::string text;
    if (!read_file(args[1], text)) {
        std::cout << "cannot read file\n";
        return 1;
    }
    const std::string line = text.substr(0, text.find('\n'));
    const std::optional<std::string> converted = args[0] == "encode" ? encode(line) : decode(line);
    if (!converted) {
        std::cout << "invalid input\n";
        return 1;
    }
    std::cout << *converted << "\n";
    return 0;
}
