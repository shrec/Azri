#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::vector<std::string> split_lines(const std::string& text) {
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (true) {
        const std::size_t at = text.find('\n', start);
        if (at == std::string::npos) {
            break;
        }
        lines.push_back(text.substr(start, at - start));
        start = at + 1;
    }
    if (start < text.size()) {
        lines.push_back(text.substr(start));
    }
    return lines;
}

bool valid_mode(const std::string& mode) {
    return mode == "contains" || mode == "starts" || mode == "ends" || mode == "exact";
}

bool line_matches(const std::string& mode, const std::string& pattern, const std::string& line) {
    if (mode == "contains") {
        return line.find(pattern) != std::string::npos;
    }
    if (mode == "starts") {
        return line.size() >= pattern.size() && line.compare(0, pattern.size(), pattern) == 0;
    }
    if (mode == "ends") {
        return line.size() >= pattern.size() &&
               line.compare(line.size() - pattern.size(), std::string::npos, pattern) == 0;
    }
    return line == pattern;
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
    if (args.size() != 3) {
        std::cout << "usage: linefilter <mode> <pattern> <file>\n";
        return 1;
    }
    if (!valid_mode(args[0])) {
        std::cout << "unknown mode: " << args[0] << "\n";
        return 1;
    }
    std::string text;
    if (!read_file(args[2], text)) {
        std::cout << "cannot read file\n";
        return 1;
    }
    bool found = false;
    const std::vector<std::string> lines = split_lines(text);
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (line_matches(args[0], args[1], lines[index])) {
            std::cout << index + 1 << ":" << lines[index] << "\n";
            found = true;
        }
    }
    return found ? 0 : 1;
}
