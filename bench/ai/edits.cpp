// Edit blocks of brownfield reference solutions (edits.hpp).

#include "edits.hpp"

#include <cstddef>
#include <utility>
#include <vector>

namespace azri::ai {

namespace {

constexpr std::string_view find_marker = "<<<<<<< FIND";
constexpr std::string_view middle_marker = "=======";
constexpr std::string_view replace_marker = ">>>>>>> REPLACE";

struct Block {
    std::size_t line = 0;  // 1-based line of its FIND marker
    std::string find;
    std::string replace;
};

std::vector<std::string_view> split_lines(std::string_view text) {
    std::vector<std::string_view> lines;
    std::size_t begin = 0;
    while (begin < text.size()) {
        const std::size_t end = text.find('\n', begin);
        if (end == std::string_view::npos) {
            lines.push_back(text.substr(begin));
            break;
        }
        lines.push_back(text.substr(begin, end - begin));
        begin = end + 1;
    }
    return lines;
}

bool is_marker(std::string_view line) {
    return line == find_marker || line == middle_marker || line == replace_marker;
}

std::string join_lines(const std::vector<std::string_view>& lines) {
    std::string text;
    for (const std::string_view line : lines) {
        text += line;
        text += '\n';
    }
    return text;
}

std::string line_label(std::size_t index) {
    return "line " + std::to_string(index + 1);
}

// Collects the lines from `index` up to the line equal to `end`, which it
// steps over. Returns the reason when a marker or the end of the text comes first.
std::optional<std::string> collect(const std::vector<std::string_view>& lines, std::size_t& index,
                                   std::string_view end, std::vector<std::string_view>& out) {
    while (index < lines.size() && lines[index] != end) {
        if (is_marker(lines[index])) {
            return line_label(index) + ": unexpected marker '" + std::string(lines[index]) +
                   "' (expected '" + std::string(end) + "')";
        }
        out.push_back(lines[index]);
        ++index;
    }
    if (index == lines.size()) {
        return "missing '" + std::string(end) + "' at the end of the edits";
    }
    ++index;
    return std::nullopt;
}

std::optional<std::string> parse_blocks(std::string_view edits, std::vector<Block>& blocks) {
    const std::vector<std::string_view> lines = split_lines(edits);
    std::size_t index = 0;
    while (index < lines.size()) {
        if (lines[index].empty()) {
            ++index;
            continue;
        }
        if (lines[index] != find_marker) {
            return line_label(index) + ": expected '" + std::string(find_marker) +
                   "' or an empty line";
        }
        Block block;
        block.line = index + 1;
        ++index;
        std::vector<std::string_view> find;
        std::vector<std::string_view> replace;
        if (std::optional<std::string> reason = collect(lines, index, middle_marker, find)) {
            return reason;
        }
        if (std::optional<std::string> reason = collect(lines, index, replace_marker, replace)) {
            return reason;
        }
        if (find.empty()) {
            return "line " + std::to_string(block.line) + ": the FIND part is empty";
        }
        block.find = join_lines(find);
        block.replace = join_lines(replace);
        blocks.push_back(std::move(block));
    }
    if (blocks.empty()) {
        return std::string("no edit block");
    }
    return std::nullopt;
}

// Offsets where `find` occurs in `text` at the start of a line. A FIND is whole
// lines, so a match inside a line does not count.
std::vector<std::size_t> line_start_matches(std::string_view text, std::string_view find) {
    std::vector<std::size_t> found;
    for (std::size_t at = text.find(find); at != std::string_view::npos;
         at = text.find(find, at + 1)) {
        if (at == 0 || text[at - 1] == '\n') {
            found.push_back(at);
        }
    }
    return found;
}

}  // namespace

std::optional<std::string> apply_edits(std::string_view text, std::string_view edits,
                                       std::string* error) {
    const auto fail = [error](std::string reason) -> std::optional<std::string> {
        if (error != nullptr) {
            *error = std::move(reason);
        }
        return std::nullopt;
    };
    std::vector<Block> blocks;
    if (std::optional<std::string> reason = parse_blocks(edits, blocks)) {
        return fail(*reason);
    }
    std::string current(text);
    for (std::size_t number = 0; number < blocks.size(); ++number) {
        const Block& block = blocks[number];
        const std::string label = "block " + std::to_string(number + 1) + " (line " +
                                  std::to_string(block.line) + ")";
        const std::vector<std::size_t> found = line_start_matches(current, block.find);
        if (found.empty()) {
            return fail(label + ": FIND text not found");
        }
        if (found.size() > 1) {
            return fail(label + ": FIND text occurs more than once");
        }
        current.replace(found.front(), block.find.size(), block.replace);
    }
    return current;
}

}  // namespace azri::ai
