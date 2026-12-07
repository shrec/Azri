#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct Open {
    char bracket;
    int line;
    int column;
};

char opener_for(char closer) {
    switch (closer) {
        case ')': return '(';
        case ']': return '[';
        case '}': return '{';
        default: return 0;
    }
}

bool is_opener(char ch) {
    return ch == '(' || ch == '[' || ch == '{';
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

bool check_text(const std::string& text) {
    std::vector<Open> stack;
    int line = 1;
    int column = 0;
    for (const char ch : text) {
        ++column;
        if (is_opener(ch)) {
            stack.push_back({ch, line, column});
        } else if (opener_for(ch) != 0) {
            if (stack.empty() || stack.back().bracket != opener_for(ch)) {
                std::cout << "error: unexpected '" << ch << "' at " << line << ":" << column << "\n";
                return false;
            }
            stack.pop_back();
        }
        if (ch == '\n') {
            ++line;
            column = 0;
        }
    }
    if (!stack.empty()) {
        const Open& open = stack.back();
        std::cout << "error: unclosed '" << open.bracket << "' at " << open.line << ":" << open.column << "\n";
        return false;
    }
    std::cout << "ok\n";
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> args(argv + 1, argv + argc);
    if (args.size() != 1) {
        std::cout << "usage: brackets <file>\n";
        return 1;
    }
    std::string text;
    if (!read_file(args[0], text)) {
        std::cout << "cannot read file\n";
        return 1;
    }
    return check_text(text) ? 0 : 1;
}
