#include <algorithm>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <doctest.h>

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/ir.hpp"
#include "azri/lexer.hpp"
#include "azri/lower.hpp"
#include "azri/parser.hpp"
#include "azri/resolve.hpp"
#include "azri/source.hpp"
#include "azri/typecheck.hpp"

// Expression typing: literals (reference §1.4), assignability and equality
// (§4.2, §4.3), §5.2 operand rules, converters (§4.6) and the argument codes
// AZ-E0107 to AZ-E0109 and AZ-E0308.

namespace {

namespace ast = azri::ast;

using Codes = std::vector<std::string>;

struct Run {
    ast::File file;
    azri::ResolvedProgram program;
    azri::TypedProgram typed;
    std::vector<azri::Diagnostic> earlier;
    std::vector<azri::Diagnostic> diagnostics;  // the checker's errors
};

Run run(const std::string& text) {
    const azri::SourceFile source("test.azr", text);
    azri::DiagnosticSink early;
    const std::vector<azri::Token> tokens = azri::lex(source, early);
    Run result;
    result.file = azri::parse(source, tokens, early);
    result.program = azri::resolve(source, result.file, early);
    result.earlier = early.all();
    azri::DiagnosticSink sink;
    result.typed = azri::check_types(source, result.file, result.program, sink);
    for (const azri::Diagnostic& diagnostic : sink.all()) {
        if (diagnostic.severity != azri::Severity::warning) {
            result.diagnostics.push_back(diagnostic);
        }
    }
    return result;
}

Codes codes_of(const std::vector<azri::Diagnostic>& diagnostics) {
    Codes out;
    for (const azri::Diagnostic& diagnostic : diagnostics) {
        out.push_back(diagnostic.code);
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::string in_function(const std::string& items, std::initializer_list<std::string_view> body) {
    std::string out = "module Test\n\n" + items + "fn f() -> Unit\neffects: none\n{\n";
    for (const std::string_view line : body) {
        out += "    ";
        out += line;
        out += '\n';
    }
    out += "}\n";
    return out;
}

std::string unit_fn(const std::string& header) {
    return "fn " + header + " -> Unit\neffects: none\n{\n}\n\n";
}

azri::Diagnostic only(const std::string& text, std::string_view code) {
    const Run result = run(text);
    CAPTURE(text);
    REQUIRE(result.earlier.empty());
    REQUIRE(codes_of(result.diagnostics) == Codes{std::string(code)});
    return result.diagnostics.front();
}

// Returns the diagnostic with `code` among exactly `codes`.
azri::Diagnostic among(const std::string& text, const Codes& codes, std::string_view code) {
    const Run result = run(text);
    CAPTURE(text);
    REQUIRE(result.earlier.empty());
    REQUIRE(codes_of(result.diagnostics) == codes);
    for (const azri::Diagnostic& diagnostic : result.diagnostics) {
        if (diagnostic.code == code) {
            return diagnostic;
        }
    }
    FAIL("missing code");
    return result.diagnostics.front();
}

// Applies the fix; the checker must then report exactly `remaining`.
std::string fixed(const std::string& text, const azri::Diagnostic& diagnostic,
                  const Codes& remaining = {}) {
    REQUIRE(diagnostic.fix.has_value());
    const std::string out = azri::apply_fix(text, *diagnostic.fix);
    CAPTURE(out);
    CHECK(out != text);
    const Run result = run(out);
    CHECK(result.earlier.empty());
    CHECK(codes_of(result.diagnostics) == remaining);
    return out;
}

bool clean(const std::string& text) {
    const Run result = run(text);
    return result.earlier.empty() && result.diagnostics.empty();
}

const std::string semantic_items = "type UserId = semantic UInt64\n\n";

const std::string converter_items =
    "enum Inner { Bad }\n\nenum Outer { Wrap(Inner), Other }\n\n"
    "fn inner() -> Result<Int64, Inner>\neffects: none\n{\n    return Error(Inner.Bad)\n}\n\n"
    "fn wrap(e: Inner) -> Outer\neffects: none\n{\n    return Outer.Wrap(e)\n}\n\n";

// An entry that tests `(test) != literal` on `let x: type = value`, the shape of
// the bit test that once passed check and then aborted in lowering.
std::string operand_test(std::string_view type, std::string_view value, const std::string& test,
                         const std::string& literal) {
    return "module Test\n\nentry main() -> ExitCode\neffects: io.stdout, process\n{\n"
           "    let x: " +
           std::string(type) + " = " + std::string(value) + "\n    if (" + test + ") != " +
           literal + " {\n        print(text: \"yes\")\n    }\n    exit(code: 0)\n}\n";
}

// Check reports an error, or the clean program lowers without an internal error
// (a literal the checker left without its constant).
bool reported_or_lowers(const std::string& text) {
    const azri::SourceFile source("test.azr", text);
    azri::DiagnosticSink sink;
    const std::vector<azri::Token> tokens = azri::lex(source, sink);
    const ast::File file = azri::parse(source, tokens, sink);
    const azri::ResolvedProgram resolved = azri::resolve(source, file, sink);
    const azri::TypedProgram typed = azri::check_types(source, file, resolved, sink);
    for (const azri::Diagnostic& diagnostic : sink.all()) {
        if (diagnostic.severity == azri::Severity::error) {
            return true;
        }
    }
    try {
        const azri::ir::Module module = azri::lower(source, file, resolved, typed);
        static_cast<void>(module);
    } catch (const std::logic_error& error) {
        MESSAGE(error.what());
        return false;
    }
    return true;
}

}  // namespace

TEST_CASE("AZ-E0301 type mismatch, with the ref, from and semantic fixes") {
    const std::string ref = in_function(unit_fn("g(x: Ref<Int64>)"), {"let a: Int64 = 1", "g(x: a)"});
    CHECK(fixed(ref, only(ref, "AZ-E0301")).find("g(x: ref a)") != std::string::npos);
    const std::string widen = in_function("", {"let a: Int32 = 1", "let b: Int64 = a"});
    CHECK(fixed(widen, only(widen, "AZ-E0301")).find("Int64.from(x: a)") != std::string::npos);
    const std::string to_float = in_function("", {"let a: Int32 = 1", "let b: Float64 = a"});
    CHECK(fixed(to_float, only(to_float, "AZ-E0301")).find("Float64.from(x: a)") !=
          std::string::npos);
    const std::string wrap = in_function(semantic_items, {"let a: UInt64 = 1", "let b: UserId = a"});
    CHECK(fixed(wrap, only(wrap, "AZ-E0301")).find("UserId.from(x: a)") != std::string::npos);
    const std::string literal = in_function(semantic_items, {"let b: UserId = 5"});
    CHECK(fixed(literal, only(literal, "AZ-E0301")).find("UserId.from(x: 5)") !=
          std::string::npos);
    CHECK_FALSE(only(in_function("", {"let a: String = true"}), "AZ-E0301").fix.has_value());
    CHECK_FALSE(only(in_function("", {"let a: Int64 = 1", "let b: UInt64 = a"}), "AZ-E0301")
                    .fix.has_value());
    // No subtyping: two semantic types over one base are distinct.
    only(in_function("type OrderId = semantic UInt64\n\n" + semantic_items,
                     {"let a: UserId = UserId.from(x: 1)", "let b: OrderId = a"}),
         "AZ-E0301");
}

TEST_CASE("AZ-E0302 non-Bool condition or logic operand") {
    only(in_function("", {"let a: Int64 = 1", "if a {", "}"}), "AZ-E0302");
    only(in_function("", {"let a: Int64 = 1", "while a {", "}"}), "AZ-E0302");
    only(in_function("", {"let a: Int64 = 1", "let b: Bool = !a"}), "AZ-E0302");
    only(in_function("", {"let a: Int64 = 1", "let b: Bool = (a > 0) && a"}), "AZ-E0302");
    // An untyped literal in a Bool position is AZ-E0302, not AZ-E0306.
    only(in_function("", {"if 1 {", "}"}), "AZ-E0302");
    const std::string contract = "module Test\n\nfn f(a: Int64) -> Unit\nrequires: a\neffects: none\n{\n}\n";
    only(contract, "AZ-E0302");
}

TEST_CASE("AZ-E0303 operator or method not defined; the (-L).m(...) fix") {
    // §1.4: `-5.to_string()` is `-(5.to_string())`; the receiver `5` stays AZ-E0306.
    const std::string integer = in_function("", {"let s: String = -5.to_string()"});
    const azri::Diagnostic negated = among(integer, {"AZ-E0303", "AZ-E0306"}, "AZ-E0303");
    CHECK(fixed(integer, negated, {"AZ-E0306"}).find("(-5).to_string()") != std::string::npos);
    const std::string real = in_function("", {"let s: String = -1.5.to_string()"});
    CHECK(fixed(real, only(real, "AZ-E0303")).find("(-1.5).to_string()") != std::string::npos);
    CHECK_FALSE(only(in_function("", {"let s: String = \"a\" + \"b\""}), "AZ-E0303").fix.has_value());
    only(in_function("", {"let a: Int64 = 1", "let b: Int32 = 2", "let c: Int64 = a + b"}),
         "AZ-E0303");
    only(in_function("", {"let a: Int64 = 1", "let b: Int64 = a << a"}), "AZ-E0303");
    only(in_function("", {"let a: Float64 = 1.0", "let b: Float64 = a % a"}), "AZ-E0303");
    only(in_function("", {"let a: UInt64 = 1", "let b: UInt64 = -a"}), "AZ-E0303");
    only(in_function(semantic_items,
                     {"let a: UserId = UserId.from(x: 1)", "let b: UserId = a + a"}),
         "AZ-E0303");
    CHECK(clean(in_function("", {"let a: UInt64 = 1", "let b: UInt64 = (a << 2) & ~a"})));
}

TEST_CASE("AZ-E0303 for a known operand type beside a literal, once, at the operator") {
    // The literal takes the other operand's type (§5.2); a type the operator does
    // not take used to leave the literal silent and untyped, and lowering aborted.
    // LANG-2: `&` takes Int64 now, so a signed shift carries the case.
    const std::string text =
        "module Test\n\nentry main() -> ExitCode\neffects: io.stdout, process\n{\n"
        "    let flags: Int64 = 5\n    if (flags >> 4) != 0 {\n        print(text: \"yes\")\n    }\n"
        "    exit(code: 0)\n}\n";
    const azri::Diagnostic bit = only(text, "AZ-E0303");
    CHECK(text.substr(bit.span.start, bit.span.end - bit.span.start) == "flags >> 4");
    CHECK(bit.message ==
          "operator or method not defined for the operand type: `>>` on `Int64` and `Int64`");
    CHECK(bit.notes.size() == 1);
    only(in_function("", {"let a: Float64 = 1.0", "let b: Float64 = 1 % a"}), "AZ-E0303");
    only(in_function("", {"let a: String = \"a\"", "let b: String = a + 1"}), "AZ-E0303");
    only(in_function("", {"let a: Bool = true", "let b: Bool = 1 - a"}), "AZ-E0303");
    only(in_function("", {"let b: Int64 = 1 << 2"}), "AZ-E0303");
    only(in_function(semantic_items, {"let a: UserId = UserId.from(x: 1)", "let b: UserId = a + 1"}),
         "AZ-E0303");
    CHECK(clean(in_function("", {"let a: UInt64 = 1", "let b: UInt64 = 1 << a"})));
}

TEST_CASE("every operator, scalar type and literal position: check reports or lowering succeeds") {
    // Controls: the harness program is clean and lowers when the operator fits, so
    // a pass below is not one error the harness itself causes.
    const std::string fits = operand_test("UInt64", "5", "x & 1", "1");
    CHECK(clean(fits));
    CHECK(reported_or_lowers(fits));
    const std::string real = operand_test("Float64", "5.0", "1.0 + x", "1.0");
    CHECK(clean(real));
    CHECK(reported_or_lowers(real));
    struct Scalar {
        std::string_view type;
        std::string_view value;
    };
    const Scalar scalars[] = {{"Bool", "true"},    {"Int32", "5"},   {"Int64", "5"},
                              {"UInt64", "5"},     {"Int256", "5"},  {"UInt256", "5"},
                              {"Float64", "5.0"},  {"String", "\"s\""}};
    for (int raw = 0; raw <= static_cast<int>(ast::BinaryOp::logical_or); ++raw) {
        const auto op = static_cast<ast::BinaryOp>(raw);
        const ast::OperatorFamily family = ast::family(op);
        if (family == ast::OperatorFamily::comparison || family == ast::OperatorFamily::logic) {
            continue;
        }
        const std::string spelled(ast::spelling(op));
        for (const Scalar& scalar : scalars) {
            for (const std::string_view spelled_literal : {"1", "1.0"}) {
                const std::string literal(spelled_literal);
                for (const std::string& test :
                     {"x " + spelled + " " + literal, literal + " " + spelled + " x"}) {
                    const std::string text = operand_test(scalar.type, scalar.value, test, literal);
                    CAPTURE(text);
                    CHECK(reported_or_lowers(text));
                }
            }
        }
    }
}

TEST_CASE("AZ-E0304 == or ordering between different types") {
    only(in_function("", {"let a: Int64 = 1", "let b: Int32 = 2", "let c: Bool = a == b"}),
         "AZ-E0304");
    only(in_function("", {"let a: Int64 = 1", "let b: Float64 = 2.0", "let c: Bool = a < b"}),
         "AZ-E0304");
    CHECK(clean(in_function("", {"let a: Option<Int64> = None", "let c: Bool = a == Some(1)"})));
}

TEST_CASE("AZ-E0305 literal out of range for its type") {
    only(in_function("", {"let a: Int32 = 2147483648"}), "AZ-E0305");
    only(in_function("", {"let a: UInt64 = -1"}), "AZ-E0305");
    only(in_function("", {"let a: Int64 = 99999999999999999999"}), "AZ-E0305");
    only(in_function("", {"let a: Float64 = 1.0e999"}), "AZ-E0305");
    CHECK(clean(in_function("", {"let a: Int32 = -2147483648", "let b: UInt64 = 0xFFFFFFFFFFFFFFFF",
                                 "let c: Int64 = -9223372036854775808", "let d: Int32 = 0b101"})));
}

TEST_CASE("AZ-E0306 type of a literal or constructor cannot be determined") {
    only(in_function("", {"let s: String = 5.to_string()"}), "AZ-E0306");
    only(in_function("", {"None"}), "AZ-E0306");
    only(in_function("", {"let a: Bool = 1 == 1"}), "AZ-E0306");
    CHECK(clean(in_function("", {"let a: Int64 = 1", "let b: Bool = 1 == a"})));
}

TEST_CASE("AZ-E0307 integer literal where Float64 is expected; no fix for hex or binary") {
    const std::string decimal = in_function("", {"let x: Float64 = 5"});
    CHECK(fixed(decimal, only(decimal, "AZ-E0307")).find("= 5.0") != std::string::npos);
    const std::string negative = in_function("", {"let x: Float64 = -5"});
    CHECK(fixed(negative, only(negative, "AZ-E0307")).find("= -5.0") != std::string::npos);
    CHECK_FALSE(only(in_function("", {"let x: Float64 = 0x10"}), "AZ-E0307").fix.has_value());
    CHECK_FALSE(only(in_function("", {"let x: Float64 = 0b10"}), "AZ-E0307").fix.has_value());
}

TEST_CASE("AZ-E0308 wrong number of arguments") {
    only(in_function(unit_fn("g()"), {"g(a: 1)"}), "AZ-E0308");
    only(in_function(unit_fn("g(a: Int64, b: Int64)"), {"g(a: 1)"}), "AZ-E0308");
    only(in_function("", {"panic(message: \"a\", text: \"b\")"}), "AZ-E0308");
    only(in_function("", {"let s: String = \"a\"", "let t: String = s.slice(start: 1)"}),
         "AZ-E0308");
}

TEST_CASE("AZ-E0318 equality or ordering on a type that lacks it") {
    only(in_function("", {"let a: Bool = true", "let b: Bool = a < a"}), "AZ-E0318");
    only(in_function("struct Box { v: Int64 }\n\n",
                     {"let a: Own<Box> = Own<Box>.create(v: 1)", "let b: Bool = a == a"}),
         "AZ-E0318");
    only(in_function(semantic_items,
                     {"let a: UserId = UserId.from(x: 1)", "let b: Bool = a < a"}),
         "AZ-E0318");
    CHECK(clean(in_function(semantic_items,
                            {"let a: UserId = UserId.from(x: 1)", "let b: Bool = a == a"})));
}

TEST_CASE("AZ-E0319 invalid converter or converter reference") {
    only(in_function(unit_fn("g()"), {"let x: Int64 = g"}), "AZ-E0319");
    only(in_function(converter_items,
                     {"let r: Result<Int64, Outer> = inner().map_error(c: Outer.Other)"}),
         "AZ-E0319");
    only(in_function(converter_items, {"let r: Result<Int64, Outer> = inner().map_error(c: 5)"}),
         "AZ-E0319");
    only(in_function(converter_items,
                     {"let r: Result<Int64, Outer> = inner().map_error(c: print)"}),
         "AZ-E0319");
    only(in_function(converter_items, {"let o: Outer = Outer.Wrap"}), "AZ-E0319");
    CHECK(clean(in_function(converter_items,
                            {"let r: Result<Int64, Outer> = inner().map_error(c: Outer.Wrap)",
                             "let s: Result<Int64, Outer> = inner().map_error(c: wrap)"})));
}

TEST_CASE("AZ-E0320 result in requires, or in ensures of a Unit function") {
    only("module Test\n\nfn g(a: Int64) -> Int64\nrequires: result > 0\neffects: none\n{\n"
         "    return a\n}\n",
         "AZ-E0320");
    only("module Test\n\nfn g() -> Unit\nensures: result == ()\neffects: none\n{\n}\n",
         "AZ-E0320");
    CHECK(clean("module Test\n\nfn g(a: Int64) -> Int64\nensures: result > a\neffects: none\n{\n"
                "    return a + 1\n}\n"));
    // A local named `result` does not change what the clause means.
    CHECK(clean("module Test\n\nfn g(a: Int64) -> Int64\nensures: result > a\neffects: none\n{\n"
                "    let result: Int64 = a + 1\n    return result\n}\n"));
}

TEST_CASE("AZ-E0107 positional arguments where named ones are required") {
    const std::string named = in_function(unit_fn("g(a: Int64, b: Int64)"), {"g(1, 2)"});
    CHECK(fixed(named, only(named, "AZ-E0107")).find("g(a: 1, b: 2)") != std::string::npos);
    // Every built-in call takes named arguments too; a mix is AZ-E0107 as well.
    CHECK(clean(in_function("", {"panic(message: \"x\")"})));
    const std::string builtin = in_function("", {"panic(\"x\")"});
    CHECK(fixed(builtin, only(builtin, "AZ-E0107")).find("panic(message: \"x\")") !=
          std::string::npos);
    const std::string mixed = in_function(
        "", {"let one: Int64 = 1", "let sum: Option<Int64> = checked_add(one, b: one)"});
    CHECK(fixed(mixed, only(mixed, "AZ-E0107")).find("checked_add(a: one, b: one)") !=
          std::string::npos);
    CHECK_FALSE(only(in_function(unit_fn("g(a: Int64, b: Int64)"), {"g(1)"}), "AZ-E0107")
                    .fix.has_value());
}

TEST_CASE("AZ-E0108 named arguments missing, unknown, duplicated or out of order") {
    const std::string swapped = in_function(unit_fn("g(a: Int64, b: Int64)"), {"g(b: 1, a: 2)"});
    CHECK(fixed(swapped, only(swapped, "AZ-E0108")).find("g(a: 2, b: 1)") != std::string::npos);
    CHECK_FALSE(only(in_function(unit_fn("g(a: Int64, b: Int64)"), {"g(a: 1, c: 2)"}), "AZ-E0108")
                    .fix.has_value());
    CHECK_FALSE(only(in_function(unit_fn("g(a: Int64, b: Int64)"), {"g(a: 1, a: 2)"}), "AZ-E0108")
                    .fix.has_value());
}

TEST_CASE("AZ-E0109 struct literal fields missing, unknown, duplicated or out of order") {
    const std::string items = "struct Point { x: Int64, y: Int64 }\n\n";
    const std::string swapped = in_function(items, {"let p: Point = Point { y: 1, x: 2 }"});
    CHECK(fixed(swapped, only(swapped, "AZ-E0109")).find("Point { x: 2, y: 1 }") != std::string::npos);
    CHECK_FALSE(only(in_function(items, {"let p: Point = Point { x: 1 }"}), "AZ-E0109")
                    .fix.has_value());
    // `create` takes the struct's fields as named arguments (§4.4).
    const std::string create =
        in_function(items, {"let p: Own<Point> = Own<Point>.create(y: 1, x: 2)"});
    fixed(create, only(create, "AZ-E0108"));
}
