#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace {

const std::vector<std::pair<int, std::string>>& table() {
    static const std::vector<std::pair<int, std::string>> entries = {
        {1000, "M"}, {900, "CM"}, {500, "D"}, {400, "CD"}, {100, "C"}, {90, "XC"}, {50, "L"},
        {40, "XL"},  {10, "X"},   {9, "IX"},  {5, "V"},    {4, "IV"},  {1, "I"},
    };
    return entries;
}

std::string to_roman(int number) {
    std::string output;
    for (const auto& [value, symbol] : table()) {
        while (number >= value) {
            output += symbol;
            number -= value;
        }
    }
    return output;
}

int roman_value(char ch) {
    switch (ch) {
        case 'I': return 1;
        case 'V': return 5;
        case 'X': return 10;
        case 'L': return 50;
        case 'C': return 100;
        case 'D': return 500;
        case 'M': return 1000;
        default: return 0;
    }
}

int from_roman(const std::string& text) {
    int total = 0;
    for (std::size_t index = 0; index < text.size(); ++index) {
        const int current = roman_value(text[index]);
        if (current == 0) {
            return 0;
        }
        const int following = index + 1 < text.size() ? roman_value(text[index + 1]) : 0;
        total += current < following ? -current : current;
    }
    return total;
}

int parse_number(const std::string& text) {
    if (text.empty() || text.size() > 4 || text[0] == '0') {
        return 0;
    }
    int value = 0;
    for (const char ch : text) {
        if (ch < '0' || ch > '9') {
            return 0;
        }
        value = value * 10 + (ch - '0');
    }
    return value;
}

}  // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> args(argv + 1, argv + argc);
    if (args.size() != 2 || (args[0] != "to" && args[0] != "from")) {
        std::cout << "usage: roman <to|from> <value>\n";
        return 1;
    }
    if (args[0] == "to") {
        const int value = parse_number(args[1]);
        if (value < 1 || value > 3999) {
            std::cout << "invalid number\n";
            return 1;
        }
        std::cout << to_roman(value) << "\n";
        return 0;
    }
    const int parsed = from_roman(args[1]);
    if (parsed < 1 || parsed > 3999 || to_roman(parsed) != args[1]) {
        std::cout << "invalid numeral\n";
        return 1;
    }
    std::cout << parsed << "\n";
    return 0;
}
