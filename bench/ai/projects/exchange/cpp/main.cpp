// main: `main.exe <script>` runs the exchange's command script (rules: commands.hpp).

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#include "commands.hpp"

namespace {

void write(const std::vector<std::string>& lines) {
    std::string text;
    for (const std::string& line : lines) {
        text += line;
        text += '\n';
    }
    std::cout << text << std::flush;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        write({"usage: main <script>"});
        return 2;
    }
    const std::string path = argv[1];
    std::error_code error;
    std::ifstream in(path, std::ios::binary);
    if (!std::filesystem::is_regular_file(path, error) || !in) {
        write({"cannot read " + path});
        return 1;
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    write(run_script(text));
    return 0;
}
