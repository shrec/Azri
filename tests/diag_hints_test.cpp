// DIAG-1 (toolchain reference §7.4): the diagnostics models misread name the word and,
// where the change is mechanical, carry the fix. AZ-E0006 names the word and its kind;
// AZ-E0101 at a keyword where an expression starts says the keyword is no name; AZ-E0322
// replaces AZ-E0201 for an integer free function called as a method of an integer or as a
// type-qualified operation of an integer type, with the fix that writes the free call.

#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

#include <doctest.h>

#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/lexer.hpp"
#include "azri/parser.hpp"
#include "azri/source.hpp"

namespace {

constexpr const char* kFile = "hints.azr";

// `module Hints` with an `entry main` whose body is `lines` and then
// `return ExitCode.Success`, laid out as `azri fmt` writes it.
std::string program(std::initializer_list<std::string_view> lines) {
    std::string out = "module Hints\n\nentry main() -> ExitCode\neffects: none\n{\n";
    for (const std::string_view line : lines) {
        out += "    ";
        out += line;
        out += '\n';
    }
    out += "    return ExitCode.Success\n}\n";
    return out;
}

std::vector<azri::Diagnostic> check(const std::string& text) {
    const azri::SourceFile file(kFile, text);
    return azri::check_source(file).diagnostics;
}

// The lexer and parser diagnostics of `text` alone.
std::vector<azri::Diagnostic> parse_only(const std::string& text) {
    const azri::SourceFile file(kFile, text);
    azri::DiagnosticSink sink;
    const std::vector<azri::Token> tokens = azri::lex(file, sink);
    (void)azri::parse(file, tokens, sink);
    return sink.all();
}

// The one error of the full check of `text`; it must have `code`.
azri::Diagnostic only_error(const std::string& text, std::string_view code) {
    std::vector<azri::Diagnostic> found;
    for (const azri::Diagnostic& each : check(text)) {
        if (each.severity == azri::Severity::error) {
            found.push_back(each);
        }
    }
    CAPTURE(text);
    REQUIRE(found.size() == 1);
    CHECK(std::string_view(found[0].code) == code);
    return found[0];
}

// The one lexer or parser diagnostic of `text`; it must have `code`.
azri::Diagnostic only_syntax(const std::string& text, std::string_view code) {
    const std::vector<azri::Diagnostic> found = parse_only(text);
    CAPTURE(text);
    REQUIRE(found.size() == 1);
    CHECK(std::string_view(found[0].code) == code);
    return found[0];
}

std::string_view slice(const std::string& text, azri::Span span) {
    return std::string_view(text).substr(span.start, span.end - span.start);
}

// The fix of `diagnostic` turns `text` into `expected`, which checks with no error.
void fixes_to(const std::string& text, const azri::Diagnostic& diagnostic,
              const std::string& expected) {
    REQUIRE(diagnostic.fix.has_value());
    const std::string fixed = azri::apply_fix(text, *diagnostic.fix);
    CHECK(fixed == expected);
    CAPTURE(fixed);
    for (const azri::Diagnostic& each : check(fixed)) {
        CAPTURE(each.code);
        CAPTURE(each.message);
        CHECK(each.severity != azri::Severity::error);
    }
}

// One AZ-E0322 program: `x` and `y` are Int64 locals, `call` is the initializer of
// `let d: <type>`, and its fix gives the same program with `free` instead.
void free_call_fix(std::string_view type, std::string_view call, std::string_view free) {
    const std::string head = "let d: " + std::string(type) + " = ";
    const std::string text = program({"let x: Int64 = 7", "let y: Int64 = 2", head + std::string(call)});
    const azri::Diagnostic diagnostic = only_error(text, "AZ-E0322");
    fixes_to(text, diagnostic,
             program({"let x: Int64 = 7", "let y: Int64 = 2", head + std::string(free)}));
}

}  // namespace

TEST_CASE("AZ-E0006 names the keyword used as a name") {
    // `while` stays a keyword; `entry` is a contextual word and a valid local (§1.3).
    const std::string text = program({"let while: Int64 = 1"});
    const azri::Diagnostic diagnostic = only_syntax(text, "AZ-E0006");
    CHECK(diagnostic.message == "`while` is a keyword and cannot be a name");
    CHECK(slice(text, diagnostic.span) == "while");
    CHECK_FALSE(diagnostic.fix.has_value());
}

TEST_CASE("AZ-E0006 names the reserved word used as a name") {
    const std::string text = program({"let loop: Int64 = 1"});
    const azri::Diagnostic diagnostic = only_syntax(text, "AZ-E0006");
    CHECK(diagnostic.message == "`loop` is a reserved word and cannot be a name");
    CHECK(slice(text, diagnostic.span) == "loop");
    CHECK_FALSE(diagnostic.fix.has_value());
}

TEST_CASE("AZ-E0006 for a declaration named `result` keeps its own wording") {
    const azri::Diagnostic diagnostic =
        only_syntax("module Hints\n\nfn result() -> Unit\neffects: none\n{\n}\n", "AZ-E0006");
    CHECK(diagnostic.message == "`result` names only locals and fields");
}

TEST_CASE("AZ-E0101 at a keyword where an expression starts says the keyword is no name") {
    // `while` stays a keyword; `entry` is a contextual word and a name here (§1.3).
    const std::string text = program({"let x: Int64 = while + 1"});
    const azri::Diagnostic diagnostic = only_syntax(text, "AZ-E0101");
    CHECK(diagnostic.message ==
          "unexpected `while`; expected an expression; `while` is a keyword, not a name");
    CHECK(slice(text, diagnostic.span) == "while");
    CHECK_FALSE(diagnostic.fix.has_value());
}

TEST_CASE("AZ-E0101 at an ordinary token is unchanged") {
    const azri::Diagnostic diagnostic = only_syntax(program({"let x: Int64 = )"}), "AZ-E0101");
    CHECK(diagnostic.message == "unexpected `)`; expected an expression");
}

TEST_CASE("AZ-E0322 an integer free function called as a method; the receiver becomes `a:`") {
    const std::string text =
        program({"let x: Int64 = 7", "let y: Int64 = 2", "let d: Int64 = x.wrapping_sub(b: y)"});
    const azri::Diagnostic diagnostic = only_error(text, "AZ-E0322");
    CHECK(diagnostic.message ==
          "`wrapping_sub` is a free function: write `wrapping_sub(a: ..., b: ...)`");
    CHECK(slice(text, diagnostic.span) == "wrapping_sub");
    free_call_fix("Int64", "x.wrapping_sub(b: y)", "wrapping_sub(a: x, b: y)");
    free_call_fix("Int64", "x.wrapping_sub(y)", "wrapping_sub(a: x, b: y)");
    free_call_fix("Option<Int64>", "x.checked_neg()", "checked_neg(a: x)");
    free_call_fix("Option<Int64>", "x.checked_add(b: y)", "checked_add(a: x, b: y)");
}

TEST_CASE("AZ-E0322 a `_neg` function names one operand in its message") {
    const std::string text = program({"let x: Int64 = 7", "let d: Int64 = x.wrapping_neg()"});
    CHECK(only_error(text, "AZ-E0322").message ==
          "`wrapping_neg` is a free function: write `wrapping_neg(a: ...)`");
}

TEST_CASE("AZ-E0322 on the other integer receivers") {
    const std::string text =
        program({"let u: UInt64 = 5", "let w: UInt64 = u.wrapping_mul(b: u)"});
    fixes_to(text, only_error(text, "AZ-E0322"),
             program({"let u: UInt64 = 5", "let w: UInt64 = wrapping_mul(a: u, b: u)"}));
    const std::string narrow = program({"let i: Int32 = 5", "let j: Option<Int32> = i.checked_div(b: i)"});
    fixes_to(narrow, only_error(narrow, "AZ-E0322"),
             program({"let i: Int32 = 5", "let j: Option<Int32> = checked_div(a: i, b: i)"}));
}

TEST_CASE("AZ-E0322 an integer free function as a type-qualified operation drops the type") {
    const std::string text = program(
        {"let x: Int64 = 7", "let y: Int64 = 2", "let d: Int64 = Int64.wrapping_add(a: x, b: y)"});
    const azri::Diagnostic diagnostic = only_error(text, "AZ-E0322");
    CHECK(diagnostic.message ==
          "`wrapping_add` is a free function: write `wrapping_add(a: ..., b: ...)`");
    CHECK(slice(text, diagnostic.span) == "wrapping_add");
    free_call_fix("Int64", "Int64.wrapping_add(a: x, b: y)", "wrapping_add(a: x, b: y)");
    free_call_fix("Int64", "Int64.wrapping_add(x, y)", "wrapping_add(a: x, b: y)");
    free_call_fix("Option<Int64>", "Int64.checked_mul(x, y)", "checked_mul(a: x, b: y)");
    free_call_fix("Int64", "Int64.wrapping_neg(x)", "wrapping_neg(a: x)");
}

TEST_CASE("AZ-E0322 with a wrong argument count offers no fix") {
    const azri::Diagnostic method = only_error(
        program({"let x: Int64 = 7", "let y: Int64 = 2", "let d: Int64 = x.wrapping_add(b: y, c: y)"}),
        "AZ-E0322");
    CHECK_FALSE(method.fix.has_value());
    const azri::Diagnostic qualified = only_error(
        program({"let x: Int64 = 7", "let y: Int64 = 2", "let d: Int64 = Int64.wrapping_neg(x, y)"}),
        "AZ-E0322");
    CHECK_FALSE(qualified.fix.has_value());
}

TEST_CASE("AZ-E0322 whose labels name other places offers no fix") {
    // The fix names the operands by place; following the labels instead would swap them,
    // and the swapped call would still check.
    const azri::Diagnostic swapped = only_error(
        program({"let x: Int64 = 7", "let y: Int64 = 2", "let d: Int64 = Int64.wrapping_sub(b: y, a: x)"}),
        "AZ-E0322");
    CHECK_FALSE(swapped.fix.has_value());
    const azri::Diagnostic receiver = only_error(
        program({"let x: Int64 = 7", "let y: Int64 = 2", "let d: Int64 = x.wrapping_sub(a: y)"}),
        "AZ-E0322");
    CHECK_FALSE(receiver.fix.has_value());
}

TEST_CASE("any other unresolved method or type-qualified operation stays AZ-E0201") {
    // A method that is none of the ten names keeps its edit-distance fix.
    const azri::Diagnostic typo =
        only_error(program({"let x: Int64 = 7", "let t: String = x.to_strin()"}), "AZ-E0201");
    CHECK(typo.message == "unresolved method `to_strin` on `Int64`");
    REQUIRE(typo.fix.has_value());
    REQUIRE(typo.fix->edits.size() == 1);
    CHECK(typo.fix->edits[0].replacement == "to_string");
    // One of the ten names on a receiver that is not an integer.
    const azri::Diagnostic bool_receiver = only_error(
        program({"let b: Bool = true", "let c: Bool = b.wrapping_add(b: b)"}), "AZ-E0201");
    CHECK(bool_receiver.message == "unresolved method `wrapping_add` on `Bool`");
    // A type-qualified operation that is none of the ten names keeps its fix.
    const azri::Diagnostic operation =
        only_error(program({"let x: Int64 = 7", "let w: Int64 = Int64.frm(x: x)"}), "AZ-E0201");
    CHECK(operation.message == "unresolved type-qualified operation `frm`");
    REQUIRE(operation.fix.has_value());
    REQUIRE(operation.fix->edits.size() == 1);
    CHECK(operation.fix->edits[0].replacement == "from");
    // One of the ten names on a type that is not an integer type.
    const azri::Diagnostic float_type = only_error(
        program({"let f: Float64 = 1.5", "let g: Float64 = Float64.wrapping_add(a: f, b: f)"}),
        "AZ-E0201");
    CHECK(float_type.message == "unresolved type-qualified operation `wrapping_add`");
}

TEST_CASE("the text and JSON renderings carry AZ-E0322 and its fix") {
    const std::string text =
        program({"let x: Int64 = 7", "let y: Int64 = 2", "let d: Int64 = x.wrapping_sub(b: y)"});
    const azri::SourceFile file(kFile, text);
    const azri::CheckResult result = azri::check_source(file);
    const std::string rendered = azri::render_text(file, result.diagnostics);
    CHECK(rendered ==
          "error[AZ-E0322]: hints.azr:8:22-8:34: `wrapping_sub` is a free function: write "
          "`wrapping_sub(a: ..., b: ...)`\n"
          "  fix: call the free function `wrapping_sub`\n"
          "    edit 8:20-8:40: \"wrapping_sub(a: x, b: y)\"\n");
    const std::string json = azri::render_json(file, result.diagnostics);
    CHECK(json.find("{\"code\":\"AZ-E0322\",\"severity\":\"error\",\"message\":\"`wrapping_sub` is a "
                    "free function: write `wrapping_sub(a: ..., b: ...)`\"") == 0);
    CHECK(json.find("\"fix\":{\"title\":\"call the free function `wrapping_sub`\",\"edits\":[{\"span\":") !=
          std::string::npos);
    CHECK(json.find("\"replacement\":\"wrapping_sub(a: x, b: y)\"}]}}") != std::string::npos);
}
