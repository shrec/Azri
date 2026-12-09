#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "arith.hpp"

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
