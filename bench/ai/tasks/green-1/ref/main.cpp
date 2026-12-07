#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

bool parse_count(const std::string& text, std::size_t& value) {
    if (text.empty() || text.size() > 9) {
        return false;
    }
    value = 0;
    for (const char ch : text) {
        if (ch < '0' || ch > '9') {
            return false;
        }
        value = value * 10 + static_cast<std::size_t>(ch - '0');
    }
    return true;
}

std::vector<std::string> split_words(const std::string& text) {
    std::vector<std::string> words;
    std::string current;
    for (const char ch : text) {
        if (ch >= 'a' && ch <= 'z') {
            current += ch;
        } else if (ch >= 'A' && ch <= 'Z') {
            current += static_cast<char>(ch + 32);
        } else if (!current.empty()) {
            words.push_back(current);
            current.clear();
        }
    }
    if (!current.empty()) {
        words.push_back(current);
    }
    return words;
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
    if (args.size() != 2) {
        std::cout << "usage: wordfreq <file> <n>\n";
        return 1;
    }
    std::size_t limit = 0;
    if (!parse_count(args[1], limit)) {
        std::cout << "invalid count\n";
        return 1;
    }
    std::string text;
    if (!read_file(args[0], text)) {
        std::cout << "cannot read file\n";
        return 1;
    }
    std::map<std::string, long long> counts;
    for (const std::string& word : split_words(text)) {
        counts[word] += 1;
    }
    std::vector<std::pair<std::string, long long>> ranked(counts.begin(), counts.end());
    std::stable_sort(ranked.begin(), ranked.end(),
                     [](const auto& left, const auto& right) { return left.second > right.second; });
    for (std::size_t index = 0; index < ranked.size() && index < limit; ++index) {
        std::cout << ranked[index].first << " " << ranked[index].second << "\n";
    }
    return 0;
}
