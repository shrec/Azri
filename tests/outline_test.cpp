// Tests of the item outline (Docs/plans/2026-12-07-azri-p2a.md, "Item
// addresses" and "Outline line"). The outline needs lex and parse only.

#include <cstddef>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <doctest.h>

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/hash.hpp"
#include "azri/lexer.hpp"
#include "azri/outline.hpp"
#include "azri/parser.hpp"
#include "azri/source.hpp"
#include "azri/token.hpp"

namespace {

std::string read_example(const char* name) {
    std::ifstream in(std::string(AZRI_SOURCE_DIR "/examples/") + name, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

struct Parsed {
    azri::SourceFile source;
    azri::ast::File file;
};

Parsed parse_text(std::string path, std::string text) {
    Parsed parsed{azri::SourceFile(std::move(path), std::move(text)), azri::ast::File{}};
    azri::DiagnosticSink sink;
    const std::vector<azri::Token> tokens = azri::lex(parsed.source, sink);
    parsed.file = azri::parse(parsed.source, tokens, sink);
    return parsed;
}

// Lines `first` to `last` (1-based, inclusive) joined by LF, without a final LF.
std::string lines_of(const std::string& text, std::size_t first, std::size_t last) {
    std::string out;
    bool wrote = false;
    std::size_t line = 1;
    std::size_t start = 0;
    while (start <= text.size() && line <= last) {
        std::size_t end = text.find('\n', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        if (line >= first) {
            if (wrote) {
                out += '\n';
            }
            out.append(text, start, end - start);
            wrote = true;
        }
        start = end + 1;
        ++line;
    }
    return out;
}

struct Expected {
    const char* address;
    unsigned first;
    unsigned last;
};

const Expected kCalculator[] = {
    {"module Calculator", 1, 1},   {"enum Token", 3, 3},
    {"enum LexError", 5, 5},       {"enum EvalError", 7, 7},
    {"enum CalcError", 9, 9},      {"struct Parser", 11, 11},
    {"fn symbol_kind", 13, 30},    {"fn is_digit", 32, 36},
    {"fn tokenize", 38, 68},       {"fn peek", 70, 77},
    {"fn advance", 79, 84},        {"fn parse_factor", 86, 120},
    {"fn parse_term", 122, 141},   {"fn parse_expression", 143, 159},
    {"fn calculate", 161, 171},    {"test calculate", 173, 180},
    {"fn describe_lex", 182, 189}, {"fn describe_eval", 191, 201},
    {"fn describe", 203, 210},     {"entry main", 212, 237},
};

const std::string kDuplicates =
    "module Dup\n"
    "\n"
    "fn calculate(value: Int64) -> Int64\n"
    "effects: none\n"
    "{\n"
    "    return value\n"
    "}\n"
    "\n"
    "test calculate {\n"
    "    case \"first\":\n"
    "        expect calculate(value: 1) == 1\n"
    "}\n"
    "\n"
    "test calculate {\n"
    "    case \"second\":\n"
    "        expect calculate(value: 2) == 2\n"
    "}\n";

const std::string kSuggest =
    "module Sug\n"
    "\n"
    "fn evaluate(value: Int64) -> Int64\n"
    "effects: none\n"
    "{\n"
    "    return value\n"
    "}\n"
    "\n"
    "fn alpha(value: Int64) -> Int64\n"
    "effects: none\n"
    "{\n"
    "    return value\n"
    "}\n"
    "\n"
    "fn alphb(value: Int64) -> Int64\n"
    "effects: none\n"
    "{\n"
    "    return value\n"
    "}\n";

}  // namespace

TEST_CASE("outline of examples/calculator.azr lists every item in source order") {
    const std::string text = read_example("calculator.azr");
    REQUIRE_FALSE(text.empty());
    const Parsed parsed = parse_text("calculator.azr", text);
    const std::vector<azri::OutlineItem> items = azri::outline(parsed.source, parsed.file);
    REQUIRE(items.size() == std::size(kCalculator));
    for (std::size_t index = 0; index < items.size(); ++index) {
        const Expected& expected = kCalculator[index];
        CAPTURE(expected.address);
        const azri::OutlineItem& item = items[index];
        CHECK(item.address == expected.address);
        CHECK(item.first_line == expected.first);
        CHECK(item.last_line == expected.last);
        CHECK(item.hash == azri::hash16(lines_of(text, expected.first, expected.last)));
        CHECK(azri::outline_line(item) ==
              std::string(expected.address) + " " + std::to_string(expected.first) + "-" +
                  std::to_string(expected.last) + " " + item.hash);
    }
}

TEST_CASE("the module line comes first and the other items carry kind and name") {
    const std::string text = read_example("calculator.azr");
    const Parsed parsed = parse_text("calculator.azr", text);
    const std::vector<azri::OutlineItem> items = azri::outline(parsed.source, parsed.file);
    REQUIRE(items.size() > 2);
    CHECK(azri::outline_line(items.front()) == "module Calculator 1-1 " + azri::hash16("module Calculator"));
    CHECK(items.front().kind == "module");
    CHECK(items.front().name == "Calculator");
    CHECK(items[1].kind == "enum");
    CHECK(items[1].name == "Token");
    CHECK(items.back().kind == "entry");
    CHECK(items.back().name == "main");
}

TEST_CASE("render_outline prints the header and one line per item") {
    const std::string text = read_example("calculator.azr");
    const Parsed parsed = parse_text("calculator.azr", text);
    const std::vector<azri::OutlineItem> items = azri::outline(parsed.source, parsed.file);
    const std::string rendered = azri::render_outline(parsed.source, items);
    const std::string header = "calculator.azr " + azri::hash16(text) + " 237 lines\n";
    CHECK(rendered.starts_with(header + "module Calculator 1-1 " +
                               azri::hash16("module Calculator") + "\nenum Token 3-3 " +
                               azri::hash16("enum Token { Number(Int64), Plus, Minus, Star, "
                                            "Slash, LeftParen, RightParen }") +
                               "\n"));
    std::size_t line_count = 0;
    for (const char c : rendered) {
        line_count += c == '\n' ? 1U : 0U;
    }
    CHECK(line_count == items.size() + 1);
    CHECK(rendered.ends_with("\n"));
}

TEST_CASE("repeated addresses get #2 in source order") {
    const Parsed parsed = parse_text("dup.azr", kDuplicates);
    const std::vector<azri::OutlineItem> items = azri::outline(parsed.source, parsed.file);
    REQUIRE(items.size() == 4);
    CHECK(items[0].address == "module Dup");
    CHECK(items[1].address == "fn calculate");
    CHECK(items[2].address == "test calculate");
    CHECK(items[3].address == "test calculate#2");
    CHECK(items[2].name == "calculate");
    CHECK(items[3].name == "calculate");
    CHECK(items[2].first_line == 9);
    CHECK(items[2].last_line == 12);
    CHECK(items[3].first_line == 14);
    CHECK(items[3].last_line == 17);
    CHECK(items[2].hash != items[3].hash);
    CHECK(azri::find_item(items, "test calculate#2") == &items[3]);
}

TEST_CASE("find_item matches an address exactly") {
    const Parsed parsed = parse_text("dup.azr", kDuplicates);
    const std::vector<azri::OutlineItem> items = azri::outline(parsed.source, parsed.file);
    CHECK(azri::find_item(items, "fn calculate") == &items[1]);
    CHECK(azri::find_item(items, "fn calculat") == nullptr);
    CHECK(azri::find_item(items, "test calculate#3") == nullptr);
    CHECK(azri::find_item(items, "") == nullptr);
}

TEST_CASE("suggest_address returns the single address within distance 2") {
    const Parsed parsed = parse_text("sug.azr", kSuggest);
    const std::vector<azri::OutlineItem> items = azri::outline(parsed.source, parsed.file);
    REQUIRE(items.size() == 4);
    CHECK(azri::suggest_address(items, "fn evaluat") == std::optional<std::string>("fn evaluate"));
    CHECK(azri::suggest_address(items, "fn evaluatee") == std::optional<std::string>("fn evaluate"));
    // `fn alpha` and `fn alphb` are both one edit from `fn alphc`.
    CHECK_FALSE(azri::suggest_address(items, "fn alphc").has_value());
    // Nothing is within distance 2.
    CHECK_FALSE(azri::suggest_address(items, "fn zzzzzzzz").has_value());
}
