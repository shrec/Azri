// Tests of the symbol index and `explain` (Docs/plans/2026-12-07-azri-p2a.md,
// "Explain"), on examples/calculator.azr, which passes check_source.

#include <cstddef>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <doctest.h>

#include "azri/driver.hpp"
#include "azri/index.hpp"
#include "azri/outline.hpp"
#include "azri/source.hpp"

namespace {

std::string read_example(const char* name) {
    std::ifstream in(std::string(AZRI_SOURCE_DIR "/examples/") + name, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

struct Fixture {
    azri::SourceFile source;
    azri::CheckResult checked;
    std::vector<azri::OutlineItem> items;
    azri::SymbolIndex index;

    Fixture()
        : source("calculator.azr", read_example("calculator.azr")),
          checked(azri::check_source(source)) {
        REQUIRE_FALSE(checked.has_errors());
        REQUIRE(checked.file != nullptr);
        REQUIRE(checked.resolved != nullptr);
        REQUIRE(checked.typed != nullptr);
        items = azri::outline(source, *checked.file);
        index = azri::build_index(source, *checked.file, *checked.resolved, *checked.typed);
    }

    std::string outline_text(std::string_view address) const {
        const azri::OutlineItem* item = azri::find_item(items, address);
        REQUIRE(item != nullptr);
        return azri::outline_line(*item) + "\n";
    }

    std::string explain(std::string_view address) const {
        const azri::OutlineItem* item = azri::find_item(items, address);
        const azri::SymbolInfo* info = index.find(address);
        REQUIRE(item != nullptr);
        REQUIRE(info != nullptr);
        return azri::render_explain(*item, *info);
    }
};

}  // namespace

TEST_CASE("the index has an entry for every fn, entry, struct and enum, and none for tests") {
    const Fixture fixture;
    // 4 enums + 1 struct + 12 fns + 1 entry; `test calculate` has no entry.
    CHECK(fixture.index.symbols.size() == 18);
    CHECK(fixture.index.find("fn advance") != nullptr);
    CHECK(fixture.index.find("entry main") != nullptr);
    CHECK(fixture.index.find("struct Parser") != nullptr);
    CHECK(fixture.index.find("test calculate") == nullptr);
    CHECK(fixture.index.find("module Calculator") == nullptr);
    CHECK(fixture.index.find("fn nothing") == nullptr);
}

TEST_CASE("explain of a function with a Mut parameter and a requires clause") {
    const Fixture fixture;
    const std::string expected =
        fixture.outline_text("fn advance") +
        "signature: fn advance(parser: Mut<Parser>) -> Unit\n"
        "effects: none\n"
        "requires: parser.position < parser.tokens.length()\n"
        "called by: fn parse_factor, fn parse_term, fn parse_expression\n"
        "borrows: parser: Mut<Parser>\n";
    CHECK(fixture.explain("fn advance") == expected);
}

TEST_CASE("explain lists the real callers of a function and what it owns") {
    const Fixture fixture;
    const std::string expected =
        fixture.outline_text("fn symbol_kind") +
        "signature: fn symbol_kind(symbol: String) -> Option<Token>\n"
        "effects: none\n"
        "called by: fn tokenize\n"
        "owns: symbol: String\n";
    CHECK(fixture.explain("fn symbol_kind") == expected);
}

TEST_CASE("explain lists calls, test and entry callers, owned and borrowed locals") {
    const Fixture fixture;
    const std::string expected =
        fixture.outline_text("fn calculate") +
        "signature: fn calculate(text: Ref<String>) -> Result<Int64, CalcError>\n"
        "effects: none\n"
        "calls: fn tokenize, fn parse_expression\n"
        "called by: test calculate, entry main\n"
        "owns: tokens: Vector<Token>, parser: Parser\n"
        "borrows: text: Ref<String>\n";
    CHECK(fixture.explain("fn calculate") == expected);
}

TEST_CASE("a recursive function calls itself and a function with an entry caller") {
    const Fixture fixture;
    const azri::SymbolInfo* info = fixture.index.find("fn parse_factor");
    REQUIRE(info != nullptr);
    CHECK(info->calls ==
          std::vector<std::string>{"fn peek", "fn advance", "fn parse_factor", "fn parse_expression"});
    CHECK(info->called_by ==
          std::vector<std::string>{"fn parse_factor", "fn parse_term"});
    CHECK(info->borrows == std::vector<std::string>{"parser: Mut<Parser>"});
}

TEST_CASE("the entry shows its effect, its calls and its borrowed loop variable") {
    const Fixture fixture;
    const azri::SymbolInfo* info = fixture.index.find("entry main");
    REQUIRE(info != nullptr);
    CHECK(info->signature == "entry main() -> ExitCode");
    CHECK(info->effects == "io.stdout");
    CHECK(info->calls == std::vector<std::string>{"fn calculate", "fn describe"});
    CHECK(info->called_by.empty());
    CHECK(info->borrows == std::vector<std::string>{"input: Ref<String>"});
    const std::string text = fixture.explain("entry main");
    CHECK(text.find("effects: io.stdout\n") != std::string::npos);
    CHECK(text.find("calls: fn calculate, fn describe\n") != std::string::npos);
    CHECK(text.find("called by:") == std::string::npos);
    CHECK(text.find("borrows: input: Ref<String>\n") != std::string::npos);
}

TEST_CASE("explain of a struct and of enums lists the items that name them") {
    const Fixture fixture;
    CHECK(fixture.explain("struct Parser") ==
          fixture.outline_text("struct Parser") +
              "used by: fn peek, fn advance, fn parse_factor, fn parse_term, fn parse_expression, "
              "fn calculate\n");
    CHECK(fixture.explain("enum CalcError") ==
          fixture.outline_text("enum CalcError") +
              "used by: fn calculate, test calculate, fn describe, entry main\n");
    CHECK(fixture.explain("enum Token") ==
          fixture.outline_text("enum Token") +
              "used by: struct Parser, fn symbol_kind, fn tokenize, fn peek, fn parse_factor, "
              "fn parse_term, fn parse_expression, fn calculate\n");
}

TEST_CASE("an unused-by-name list stays out of the explain text") {
    const Fixture fixture;
    const std::string text = fixture.explain("fn is_digit");
    CHECK(text.find("calls:") == std::string::npos);
    CHECK(text.find("requires:") == std::string::npos);
    CHECK(text.find("ensures:") == std::string::npos);
    CHECK(text.find("used by:") == std::string::npos);
    CHECK(text.find("owns:") == std::string::npos);
    CHECK(text.find("borrows:") == std::string::npos);
    CHECK(text.find("called by: fn tokenize\n") != std::string::npos);
}

TEST_CASE("a local bound in two sibling scopes is listed once") {
    const azri::SourceFile source("twice.azr",
                                  "module Twice\n"
                                  "\n"
                                  "entry main() -> ExitCode\n"
                                  "effects: io.stdout\n"
                                  "{\n"
                                  "    let mut words: Vector<String> = Vector<String>.empty()\n"
                                  "    words.push(x: \"a\")\n"
                                  "    for word: Ref<String> in words {\n"
                                  "        print(text: word.concat(other: \"!\"))\n"
                                  "    }\n"
                                  "    for word: Ref<String> in words {\n"
                                  "        print(text: word.concat(other: \"?\"))\n"
                                  "    }\n"
                                  "    return ExitCode.Success\n"
                                  "}\n");
    const azri::CheckResult checked = azri::check_source(source);
    REQUIRE_FALSE(checked.has_errors());
    const azri::SymbolIndex index =
        azri::build_index(source, *checked.file, *checked.resolved, *checked.typed);
    const azri::SymbolInfo* info = index.find("entry main");
    REQUIRE(info != nullptr);
    CHECK(info->borrows == std::vector<std::string>{"word: Ref<String>"});
    CHECK(info->owns == std::vector<std::string>{"words: Vector<String>"});
}
