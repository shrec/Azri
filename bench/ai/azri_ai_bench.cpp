// azri_ai_bench: the AI benchmark harness (Docs/plans/2026-12-07-azri-p3.md;
// method: Docs/measurements/2026-12-07-p3.md). This file only parses the command
// line; the subcommands live in the azri_ai library (commands.hpp).

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "commands.hpp"
#include "lang.hpp"
#include "process.hpp"
#include "report.hpp"

namespace {

using Options = std::map<std::string, std::string, std::less<>>;

constexpr std::string_view usage =
    "usage: azri_ai_bench validate [--root bench/ai] [--min-lines 500] [--min-tasks 0]\n"
    "       azri_ai_bench test --lang azri|python|cpp --cases <file> [--dir .]\n"
    "       azri_ai_bench run      (not implemented)\n"
    "       azri_ai_bench report <runs.jsonl>\n"
    "validate and test also take [--azri <path>] [--cxx <path>] [--python <path>]\n";

constexpr std::array<std::string_view, 3> toolchain_options{"--azri", "--cxx", "--python"};

int usage_error(const std::string& reason) {
    std::cerr << "azri_ai_bench: " << reason << '\n' << usage;
    return 2;
}

bool contains(std::span<const std::string_view> names, std::string_view name) {
    return std::find(names.begin(), names.end(), name) != names.end();
}

// Reads `--name value` pairs; returns the reason of a usage error.
std::optional<std::string> parse_options(std::span<const std::string_view> args,
                                         std::span<const std::string_view> allowed,
                                         Options& options) {
    for (std::size_t index = 0; index < args.size(); index += 2) {
        const std::string name(args[index]);
        if (!contains(allowed, name) && !contains(toolchain_options, name)) {
            return "unknown option '" + name + "'";
        }
        if (index + 1 == args.size()) {
            return "option '" + name + "' needs a value";
        }
        if (!options.emplace(name, std::string(args[index + 1])).second) {
            return "option '" + name + "' is given twice";
        }
    }
    return std::nullopt;
}

std::optional<std::string> option(const Options& options, std::string_view name) {
    const auto found = options.find(name);
    if (found == options.end()) {
        return std::nullopt;
    }
    return found->second;
}

azri::ai::Toolchain toolchain(const Options& options) {
    azri::ai::Toolchain tools = azri::ai::default_toolchain();
    if (const std::optional<std::string> path = option(options, "--azri")) {
        tools.azri = azri::ai::utf8_path(*path);
    }
    if (const std::optional<std::string> path = option(options, "--cxx")) {
        tools.cxx = azri::ai::utf8_path(*path);
    }
    if (const std::optional<std::string> path = option(options, "--python")) {
        tools.python = azri::ai::utf8_path(*path);
    }
    return tools;
}

std::optional<std::size_t> parse_count(std::string_view text) {
    std::size_t value = 0;
    const char* const last = text.data() + text.size();
    const auto [end, error] = std::from_chars(text.data(), last, value);
    if (text.empty() || error != std::errc() || end != last) {
        return std::nullopt;
    }
    return value;
}

int validate(std::span<const std::string_view> args) {
    constexpr std::array<std::string_view, 3> allowed{"--root", "--min-lines", "--min-tasks"};
    Options options;
    if (const std::optional<std::string> reason = parse_options(args, allowed, options)) {
        return usage_error(*reason);
    }
    azri::ai::ValidateOptions settings;
    settings.tools = toolchain(options);
    settings.scratch = azri::ai::utf8_path(AZRI_SOURCE_DIR "/.scratch/ai-bench-validate");
    if (const std::optional<std::string> root = option(options, "--root")) {
        settings.root = azri::ai::utf8_path(*root);
    }
    if (const std::optional<std::string> text = option(options, "--min-lines")) {
        const std::optional<std::size_t> count = parse_count(*text);
        if (!count) {
            return usage_error("--min-lines needs a non-negative integer");
        }
        settings.min_lines = *count;
    }
    if (const std::optional<std::string> text = option(options, "--min-tasks")) {
        const std::optional<std::size_t> count = parse_count(*text);
        if (!count) {
            return usage_error("--min-tasks needs a non-negative integer");
        }
        settings.min_tasks = *count;
    }
    return azri::ai::validate_command(settings, std::cout);
}

int test(std::span<const std::string_view> args) {
    constexpr std::array<std::string_view, 3> allowed{"--lang", "--cases", "--dir"};
    Options options;
    if (const std::optional<std::string> reason = parse_options(args, allowed, options)) {
        return usage_error(*reason);
    }
    const std::optional<std::string> lang_text = option(options, "--lang");
    if (!lang_text) {
        return usage_error("missing --lang");
    }
    const std::optional<azri::ai::Lang> lang = azri::ai::parse_lang(*lang_text);
    if (!lang) {
        return usage_error("unknown language '" + *lang_text + "'");
    }
    const std::optional<std::string> cases = option(options, "--cases");
    if (!cases) {
        return usage_error("missing --cases");
    }
    azri::ai::TestOptions settings;
    settings.lang = *lang;
    settings.cases = azri::ai::utf8_path(*cases);
    settings.dir = azri::ai::utf8_path(option(options, "--dir").value_or("."));
    settings.tools = toolchain(options);
    return azri::ai::test_command(settings, std::cout);
}

// The whole file in binary, or nullopt when it cannot be read.
std::optional<std::string> read_file(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return std::nullopt;
    }
    std::ostringstream buffer;
    buffer << stream.rdbuf();
    if (stream.bad()) {
        return std::nullopt;
    }
    return buffer.str();
}

// `report <runs.jsonl>`: exit 0 with the report on stdout; exit 1 with one line per
// malformed record on stderr and no report; exit 2 for a usage error or an
// unreadable file.
int report(std::span<const std::string_view> args) {
    if (args.size() != 1) {
        return usage_error("report needs exactly one argument: <runs.jsonl>");
    }
    const std::string name(args.front());
    if (name.starts_with("--")) {
        return usage_error("unknown option '" + name + "'");
    }
    const std::optional<std::string> text = read_file(azri::ai::utf8_path(name));
    if (!text) {
        std::cerr << "invalid " << name << ": cannot read the file\n";
        return 2;
    }
    const azri::ai::ParsedRecords parsed = azri::ai::parse_records(*text);
    if (parsed.torn_line) {
        std::cerr << "note " << name << ": line " << *parsed.torn_line
                  << " has no final LF (an interrupted append) and is ignored\n";
    }
    if (!parsed.errors.empty()) {
        for (const std::string& error : parsed.errors) {
            std::cerr << "invalid " << name << ": " << error << '\n';
        }
        return 1;
    }
    std::cout << azri::ai::render_report(parsed.records);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        return usage_error("missing command");
    }
    const std::vector<std::string_view> words(argv + 1, argv + argc);
    const std::string_view command = words.front();
    const std::span<const std::string_view> rest = std::span(words).subspan(1);
    if (command == "validate") {
        return validate(rest);
    }
    if (command == "test") {
        return test(rest);
    }
    if (command == "report") {
        return report(rest);
    }
    if (command == "run") {
        std::cerr << "not implemented\n";
        return 2;
    }
    return usage_error("unknown command '" + std::string(command) + "'");
}
