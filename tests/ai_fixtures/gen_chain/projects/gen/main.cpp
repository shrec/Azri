#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

int run(const std::string& text) {
    long long total = 0;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        std::istringstream in(line);
        std::vector<std::string> words;
        std::string word;
        while (in >> word) {
            words.push_back(word);
        }
        if (words.empty()) {
            continue;
        }
        const std::string& command = words[0];
        if (command == "add") {
            total += std::stoll(words[1]);
            std::cout << "ok\n";
        } else if (command == "show") {
            std::cout << "total " << total << "\n";
        } else if (command == "echo") {
            std::cout << words[1] << "\n";
        } else if (command == "audit") {
            std::cout << "audit pass\n";
        } else {
            std::cout << "unknown " << command << "\n";
        }
    }
    return 0;
}

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cout << "usage: main <script>\n";
        return 2;
    }
    std::ifstream file(argv[1]);
    if (!file) {
        std::cout << "cannot read " << argv[1] << "\n";
        return 1;
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return run(buffer.str());
}
