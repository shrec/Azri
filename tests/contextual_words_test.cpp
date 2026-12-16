// LANG-1 (reference §1.3): `entry`, `test`, `case`, `expect` and `semantic` are
// contextual words. Each is a keyword only in its one grammar position and an
// ordinary name everywhere else: as a function, local, parameter, field, call
// and argument label it checks, runs and formats, while `entry main`, `test f {`,
// `case`, the expect statement and `type T = semantic B` keep their meaning and
// their diagnostics.

#include <cstddef>
#include <initializer_list>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <doctest.h>

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/format.hpp"
#include "azri/ir.hpp"
#include "azri/lexer.hpp"
#include "azri/lower.hpp"
#include "azri/module_interface.hpp"
#include "azri/parser.hpp"
#include "azri/source.hpp"
#include "azri/token.hpp"
#include "azri/vm.hpp"

namespace {

namespace ast = azri::ast;

std::string program(std::initializer_list<std::string_view> lines) {
    std::string text;
    for (const std::string_view line : lines) {
        text += line;
        text += '\n';
    }
    return text;
}

struct Parsed {
    ast::File file;
    std::vector<azri::Diagnostic> diagnostics;
};

// Lexes and parses `text` as `path`; the diagnostics are those of both stages.
Parsed parse_text(const std::string& text, const std::string& path = "words.azr") {
    const azri::SourceFile source(path, text);
    azri::DiagnosticSink sink;
    const std::vector<azri::Token> tokens = azri::lex(source, sink);
    ast::File file = azri::parse(source, tokens, sink);
    return Parsed{std::move(file), sink.all()};
}

// Lexes, parses (requiring no diagnostic) and formats `text`.
std::string format_text(const std::string& text, const std::string& path) {
    const azri::SourceFile source(path, text);
    azri::DiagnosticSink sink;
    const std::vector<azri::Token> tokens = azri::lex(source, sink);
    const ast::File tree = azri::parse(source, tokens, sink);
    INFO(azri::render_text(source, sink.all()));
    REQUIRE(sink.all().empty());
    return azri::format_file(source, tree);
}

std::string_view slice(const std::string& text, azri::Span span) {
    return std::string_view(text).substr(span.start, span.end - span.start);
}

const std::vector<ast::StmtPtr>& fn_body(const Parsed& parsed, std::size_t item) {
    REQUIRE(parsed.file.items.size() > item);
    const auto* fn = std::get_if<ast::FnDecl>(&parsed.file.items[item].node);
    REQUIRE(fn != nullptr);
    return fn->body.stmts;
}

template <typename Node>
bool holds(const ast::StmtPtr& stmt) {
    return stmt != nullptr && std::holds_alternative<Node>(stmt->node);
}

// A function `semantic`, a local `entry`, a parameter `test`, a struct field
// `case` and a function `expect` called outside tests, beside `entry main`, a
// `test` block with a `case` and `expect` statements, and a semantic type.
const std::string kProgram = program({
    "module ContextualWords",
    "",
    "struct Rule { case: Int64, semantic: Int64 }",
    "",
    "type Id = semantic Int64",
    "",
    "fn semantic() -> Int64",
    "effects: none",
    "{",
    "    return 40",
    "}",
    "",
    "fn expect(x: Int64) -> Int64",
    "effects: none",
    "{",
    "    return x + 1",
    "}",
    "",
    "fn shift(test: Int64) -> Int64",
    "effects: none",
    "{",
    "    let entry: Int64 = test * 2",
    "    return entry",
    "}",
    "",
    "entry main() -> ExitCode",
    "effects: io.stdout",
    "{",
    "    let mut entry: Int64 = semantic()",
    "    entry = entry + expect(x: 1)",
    "    let rule: Rule = Rule { case: entry, semantic: shift(test: 3) }",
    "    let id: Id = Id.from(x: rule.case)",
    "    print(text: rule.case.to_string())",
    "    print(text: rule.semantic.to_string())",
    "    print(text: id.raw().to_string())",
    "    return ExitCode.Success",
    "}",
    "",
    "test semantic {",
    "    case \"the contextual words keep their keyword positions\":",
    "        expect semantic() == 40",
    "        expect expect(x: 1) == 2",
    "}",
});

constexpr const char* kProgramPath = "contextual_words.azr";

}  // namespace

TEST_CASE("the five contextual words as names check with no diagnostic") {
    const azri::SourceFile source(kProgramPath, kProgram);
    const azri::CheckResult checked = azri::check_source(source);
    for (const azri::Diagnostic& diagnostic : checked.diagnostics) {
        CHECK_MESSAGE(false, (diagnostic.code + " " + diagnostic.message));
    }
    CHECK(checked.diagnostics.empty());
    CHECK_FALSE(checked.has_errors());
}

TEST_CASE("the five contextual words as names run with the right output, and the test passes") {
    const azri::SourceFile source(kProgramPath, kProgram);
    const azri::CheckResult run = azri::check_source_for_run(source);
    REQUIRE_FALSE(run.has_errors());
    const azri::ir::Module module = azri::lower(source, *run.file, *run.resolved, *run.typed);
    std::ostringstream out;
    std::ostringstream err;
    CHECK(azri::run_module(module, {}, out, err).exit_code == 0);
    CHECK(out.str() == "42\n6\n42\n");
    CHECK(err.str().empty());

    const azri::CheckResult tested = azri::check_source_for_test(source);
    REQUIRE_FALSE(tested.has_errors());
    const azri::ir::Module test_module = azri::lower(source, *tested.file, *tested.resolved, *tested.typed);
    REQUIRE(test_module.tests.size() == 1);
    std::ostringstream test_out;
    std::ostringstream test_err;
    const azri::TestCaseResult result = azri::run_test_case(test_module, 0, test_out, test_err);
    CHECK((result.status == azri::TestStatus::passed));
}

TEST_CASE("`azri fmt` keeps the contextual-word program and is idempotent") {
    const std::string once = format_text(kProgram, kProgramPath);
    CHECK(once == kProgram);
    CHECK(format_text(once, kProgramPath) == once);
}

TEST_CASE("inside a test case body a local named `expect` is AZ-E0006 and `expect x == 1` works") {
    const std::string bad = program({
        "module Words", "", "fn f() -> Int64", "effects: none", "{", "    return 1", "}", "",
        "test f {", "    case \"a\":", "        let expect: Int64 = 1", "        expect f() == 1", "}",
    });
    const Parsed parsed = parse_text(bad);
    REQUIRE(parsed.diagnostics.size() == 1);
    const azri::Diagnostic& diagnostic = parsed.diagnostics.front();
    CHECK(diagnostic.code == "AZ-E0006");
    CHECK(diagnostic.message ==
          "`expect` is the keyword of the expect statement in a test case body and cannot be a name");
    CHECK(diagnostic.span.start == bad.find("let expect") + 4);
    CHECK(slice(bad, diagnostic.span) == "expect");

    const std::string good = program({
        "module Words", "", "fn f() -> Int64", "effects: none", "{", "    return 1", "}", "",
        "test f {", "    case \"a\":", "        let x: Int64 = 1", "        expect x == 1", "}",
    });
    const azri::SourceFile source("words.azr", good);
    const azri::CheckResult checked = azri::check_source(source);
    CHECK_FALSE(checked.has_errors());
    const Parsed parsed_good = parse_text(good);
    CHECK(parsed_good.diagnostics.empty());
    REQUIRE(parsed_good.file.items.size() == 2);
    const auto* test = std::get_if<ast::TestDecl>(&parsed_good.file.items[1].node);
    REQUIRE(test != nullptr);
    REQUIRE(test->cases.size() == 1);
    REQUIRE(test->cases[0].body.size() == 2);
    CHECK(holds<ast::ExpectStmt>(test->cases[0].body[1]));
}

TEST_CASE("outside a test case `expect(` starts a call and `expect true` stays AZ-E0110") {
    const std::string call = program({
        "module Words", "", "fn f() -> Unit", "effects: none", "{", "    expect(x: 1)",
        "    match g() {", "        Some(v) => expect(x: v)", "        None => expect(x: 0)", "    }", "}",
    });
    const Parsed parsed = parse_text(call);
    CHECK(parsed.diagnostics.empty());
    const std::vector<ast::StmtPtr>& body = fn_body(parsed, 0);
    REQUIRE(body.size() == 2);
    CHECK(holds<ast::ExprStmt>(body[0]));
    CHECK(holds<ast::MatchStmt>(body[1]));

    const Parsed keyword = parse_text(program({"module Words", "", "fn f() -> Unit", "effects: none", "{",
                                               "    expect true", "}"}));
    REQUIRE(keyword.diagnostics.size() == 1);
    CHECK(keyword.diagnostics.front().code == "AZ-E0110");
}

TEST_CASE("`semantic` names a function beside `type Id = semantic Int64`; a missing base keeps its diagnostic") {
    const std::string text = program({
        "module Words", "", "type Id = semantic Int64", "", "fn semantic() -> Int64", "effects: none", "{",
        "    return 1", "}", "", "fn wrap() -> Id", "effects: none", "{", "    return Id.from(x: semantic())",
        "}",
    });
    const azri::SourceFile source("words.azr", text);
    const azri::CheckResult checked = azri::check_source(source);
    for (const azri::Diagnostic& diagnostic : checked.diagnostics) {
        CAPTURE(diagnostic.code);
        CAPTURE(diagnostic.message);
        CHECK(diagnostic.severity != azri::Severity::error);
    }
    CHECK_FALSE(checked.has_errors());

    // Unchanged from before LANG-1, byte for byte: the code, message and span.
    const std::string missing = "module Words\n\ntype X = semantic\n";
    const Parsed parsed = parse_text(missing);
    REQUIRE(parsed.diagnostics.size() == 1);
    const azri::Diagnostic& diagnostic = parsed.diagnostics.front();
    CHECK(diagnostic.code == "AZ-E0101");
    CHECK(diagnostic.message == "unexpected end of line; expected a type");
    const std::size_t line_end = missing.find("semantic\n") + 8;
    CHECK(diagnostic.span.start == line_end);
    CHECK(diagnostic.span.end == line_end + 1);
    CHECK_FALSE(diagnostic.fix.has_value());
}

TEST_CASE("a body line starting with `entry = 1` or `test.x` after a syntax error is a statement") {
    const std::string text = program({
        "module Words", "", "fn f() -> Unit", "effects: none", "{", "    let mut entry: Int64 = 0",
        "    let a: Int64 = )", "    entry = 1", "    let b: Int64 = )", "    test.x = 2", "}",
    });
    const Parsed parsed = parse_text(text);
    REQUIRE(parsed.diagnostics.size() == 2);
    for (const azri::Diagnostic& diagnostic : parsed.diagnostics) {
        CHECK(diagnostic.code == "AZ-E0101");
        CHECK(diagnostic.message == "unexpected `)`; expected an expression");
    }
    REQUIRE(parsed.file.items.size() == 1);
    const std::vector<ast::StmtPtr>& body = fn_body(parsed, 0);
    REQUIRE(body.size() == 3);
    CHECK(holds<ast::LetStmt>(body[0]));
    CHECK(holds<ast::AssignStmt>(body[1]));
    CHECK(holds<ast::AssignStmt>(body[2]));

    // Item recovery after a stray `}`: neither line is taken for an `entry` or
    // `test` item, so the one AZ-E0101 is the only code and `fn g` still parses.
    const std::string stray = program({
        "module Words", "", "fn f() -> Unit", "effects: none", "{", "}", "}", "entry = 1", "test.x = 2",
        "fn g() -> Unit", "effects: none", "{", "}",
    });
    const Parsed recovered = parse_text(stray);
    REQUIRE(recovered.diagnostics.size() == 1);
    CHECK(recovered.diagnostics.front().code == "AZ-E0101");
    CHECK(slice(stray, recovered.diagnostics.front().span) == "}");
    REQUIRE(recovered.file.items.size() == 2);
    const auto* g = std::get_if<ast::FnDecl>(&recovered.file.items[1].node);
    REQUIRE(g != nullptr);
    CHECK(g->name.name == "g");
}

TEST_CASE("a qualified use of another module's contextual-word function is a use site") {
    // `qualified_uses` only lexes, so `Words.semantic` and `Words.expect` are an
    // IDENT, a dot and a contextual-word token; both count as uses of `Words`.
    const std::string text = program({
        "module Client", "", "fn total() -> Int64", "effects: none", "{",
        "    let a: Int64 = Words.semantic()", "    return Words.expect(x: a)", "}",
    });
    const azri::SourceFile source("client.azr", text);
    const std::vector<std::string> modules{"Words"};
    const std::vector<azri::QualifiedUse> uses = azri::qualified_uses(source, modules);
    REQUIRE(uses.size() == 2);
    CHECK(uses[0].module == "Words");
    CHECK(uses[0].name == "semantic");
    CHECK(uses[0].line == 6U);
    CHECK(uses[1].module == "Words");
    CHECK(uses[1].name == "expect");
    CHECK(uses[1].line == 7U);
}
