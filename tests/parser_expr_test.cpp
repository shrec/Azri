#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <doctest.h>

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/lexer.hpp"
#include "azri/parser.hpp"
#include "azri/source.hpp"

namespace {

namespace ast = azri::ast;

struct Parsed {
    ast::File file;
    std::vector<azri::Diagnostic> diagnostics;
};

Parsed parse_text(const std::string& text) {
    const azri::SourceFile file("test.azr", text);
    azri::DiagnosticSink sink;
    const std::vector<azri::Token> tokens = azri::lex(file, sink);
    Parsed result;
    result.file = azri::parse(file, tokens, sink);
    result.diagnostics = sink.all();
    return result;
}

std::vector<std::string> codes(const Parsed& parsed) {
    std::vector<std::string> out;
    for (const azri::Diagnostic& diagnostic : parsed.diagnostics) {
        out.push_back(diagnostic.code);
    }
    return out;
}

// The expression as the initializer of a `let` in a function body.
std::string in_let(std::string_view expr) {
    return "module Test\n\nfn f() -> Unit\neffects: none\n{\n    let v: Int64 = " + std::string(expr) +
           "\n}\n";
}

std::string sexpr(const ast::Expr& expr, const std::string& text);

std::string with_args(std::string out, const std::vector<ast::Arg>& args, const std::string& text) {
    for (const ast::Arg& arg : args) {
        out += " ";
        if (arg.name) {
            out += arg.name->name + ":";
        }
        out += sexpr(*arg.value, text);
    }
    return out + ")";
}

// A compact rendering of the tree: binary and unary nodes as `(op ...)`,
// parentheses as `[...]`, leaves as their source text.
std::string sexpr(const ast::Expr& expr, const std::string& text) {
    if (const auto* binary = std::get_if<ast::BinaryExpr>(&expr.node)) {
        return "(" + std::string(ast::spelling(binary->op)) + " " + sexpr(*binary->lhs, text) + " " +
               sexpr(*binary->rhs, text) + ")";
    }
    if (const auto* unary = std::get_if<ast::UnaryExpr>(&expr.node)) {
        return "(" + std::string(ast::spelling(unary->op)) + " " + sexpr(*unary->operand, text) + ")";
    }
    if (const auto* paren = std::get_if<ast::ParenExpr>(&expr.node)) {
        return "[" + sexpr(*paren->inner, text) + "]";
    }
    if (const auto* field = std::get_if<ast::FieldExpr>(&expr.node)) {
        return "(field " + sexpr(*field->base, text) + " " + field->field.name + ")";
    }
    if (const auto* method = std::get_if<ast::MethodCallExpr>(&expr.node)) {
        return with_args("(method " + sexpr(*method->receiver, text) + " " + method->method.name,
                         method->args, text);
    }
    if (const auto* index = std::get_if<ast::IndexExpr>(&expr.node)) {
        return "(index " + sexpr(*index->base, text) + " " + sexpr(*index->index, text) + ")";
    }
    if (const auto* call = std::get_if<ast::CallExpr>(&expr.node)) {
        return with_args("(call " + call->callee.name, call->args, text);
    }
    if (const auto* place = std::get_if<ast::PlaceOpExpr>(&expr.node)) {
        return "(" + std::string(ast::spelling(place->kind)) + " " + sexpr(*place->operand, text) + ")";
    }
    if (const auto* attempt = std::get_if<ast::TryExpr>(&expr.node)) {
        return "(try " + sexpr(*attempt->operand, text) + ")";
    }
    return text.substr(expr.span.start, expr.span.end - expr.span.start);
}

const ast::Expr& let_value(const Parsed& parsed) {
    REQUIRE(parsed.file.items.size() == 1);
    const auto* fn = std::get_if<ast::FnDecl>(&parsed.file.items[0].node);
    REQUIRE(fn != nullptr);
    REQUIRE(fn->body.stmts.size() == 1);
    const auto* let = std::get_if<ast::LetStmt>(&fn->body.stmts[0]->node);
    REQUIRE(let != nullptr);
    return *let->value;
}

// The tree of an accepted expression.
std::string tree(std::string_view expr) {
    const std::string text = in_let(expr);
    const Parsed parsed = parse_text(text);
    CAPTURE(expr);
    CHECK(codes(parsed).empty());
    return sexpr(let_value(parsed), text);
}

// Exactly one diagnostic with `code` for `expr`.
azri::Diagnostic only(std::string_view expr, std::string_view code) {
    const Parsed parsed = parse_text(in_let(expr));
    CAPTURE(expr);
    REQUIRE(codes(parsed) == std::vector<std::string>{std::string(code)});
    return parsed.diagnostics[0];
}

// `expr` reports `code` once, and its fix rewrites it to `expected`, which parses cleanly.
void expect_fix(std::string_view expr, std::string_view code, std::string_view expected) {
    const azri::Diagnostic diagnostic = only(expr, code);
    REQUIRE(diagnostic.fix.has_value());
    CHECK(diagnostic.fix->title == "add parentheses");
    const std::string fixed = azri::apply_fix(in_let(expr), *diagnostic.fix);
    CHECK(fixed == in_let(expected));
    CHECK(codes(parse_text(fixed)).empty());
}

enum class Family { arithmetic, shift, bitwise, comparison, logic };

struct OperatorRow {
    std::string_view spelling;
    Family family;
};

// Reference §3.1, written out independently of the parser.
constexpr OperatorRow kOperators[] = {
    {"*", Family::arithmetic}, {"/", Family::arithmetic}, {"%", Family::arithmetic},
    {"+", Family::arithmetic}, {"-", Family::arithmetic}, {"<<", Family::shift},
    {">>", Family::shift},     {"&", Family::bitwise},    {"^", Family::bitwise},
    {"|", Family::bitwise},    {"==", Family::comparison}, {"!=", Family::comparison},
    {"<", Family::comparison}, {"<=", Family::comparison}, {">", Family::comparison},
    {">=", Family::comparison}, {"&&", Family::logic},     {"||", Family::logic},
};

bool multiplicative(std::string_view op) {
    return op == "*" || op == "/" || op == "%";
}

// The §3.3 table for `a first b second c`; empty when comparable.
std::string_view pair_code(const OperatorRow& first, const OperatorRow& second) {
    if (first.family != second.family) {
        return "AZ-E0401";
    }
    switch (first.family) {
    case Family::arithmetic:
        return (first.spelling == "/" || first.spelling == "%") && multiplicative(second.spelling)
                   ? "AZ-E0402"
                   : "";
    case Family::shift:
    case Family::comparison:
        return "AZ-E0403";
    case Family::bitwise:
    case Family::logic:
        return first.spelling == second.spelling ? "" : "AZ-E0404";
    }
    return "";
}

}  // namespace

TEST_CASE("postfix binds tighter than prefix: -5.to_string() parses as -(5.to_string())") {
    CHECK(tree("-5.to_string()") == "(- (method 5 to_string))");
    CHECK(tree("!a.b[0]") == "(! (index (field a b) 0))");
    CHECK(tree("-x.f(1).g") == "(- (field (method x f 1) g))");
    CHECK(tree("~-!a") == "(~ (- (! a)))");
    const std::string text = in_let("-5.to_string()");
    const Parsed parsed = parse_text(text);
    const ast::Expr& value = let_value(parsed);
    CHECK(text.substr(value.span.start, value.span.end - value.span.start) == "-5.to_string()");
}

TEST_CASE("accepted chains get the §3.3 reading") {
    CHECK(tree("a + b * c") == "(+ a (* b c))");
    CHECK(tree("a * b + c") == "(+ (* a b) c)");
    CHECK(tree("a - b + c") == "(+ (- a b) c)");
    CHECK(tree("a * b / c") == "(/ (* a b) c)");
    CHECK(tree("a / b + c % d") == "(+ (/ a b) (% c d))");
    CHECK(tree("(b != 0) && (a > 1)") == "(&& [(!= b 0)] [(> a 1)])");
    CHECK(tree("a & b & c") == "(& (& a b) c)");
    CHECK(tree("a || b || c") == "(|| (|| a b) c)");
    CHECK(tree("x << 1") == "(<< x 1)");
    CHECK(tree("-a * b") == "(* (- a) b)");
    CHECK(tree("-a == b") == "(== (- a) b)");
    CHECK(tree("!a && b") == "(&& (! a) b)");
    CHECK(tree("~a ^ b") == "(^ (~ a) b)");
    CHECK(tree("f(x: ref a, y: mut b.c, z: move d)") == "(call f x:(ref a) y:(mut (field b c)) z:(move d))");
}

TEST_CASE("type arguments and struct literals in expressions") {
    CHECK(tree("Vector<Vector<Int64>>.empty()") == "Vector<Vector<Int64>>.empty()");
    const Parsed parsed = parse_text(in_let("Own<Point>.create(x: 1, y: Int64.from(2))"));
    CHECK(codes(parsed).empty());
    const auto* call = std::get_if<ast::StaticCallExpr>(&let_value(parsed).node);
    REQUIRE(call != nullptr);
    CHECK(call->type.name.name == "Own");
    CHECK(call->type.args.size() == 1);
    CHECK(call->method.name == "create");
    CHECK(call->args.size() == 2);
    const Parsed conditions = parse_text(
        "module Test\n\nfn f() -> Unit\neffects: none\n{\n    if a == B {\n    }\n"
        "    while (P { a: 1 }) == p {\n    }\n    match E.V {\n        E.V => f()\n    }\n}\n");
    CHECK(codes(conditions).empty());
}

TEST_CASE("AZ-E0401 operators of different families mixed without parentheses") {
    const azri::Diagnostic diagnostic = only("flags & mask == 0", "AZ-E0401");
    CHECK(diagnostic.message == "operators of different families mixed without parentheses");
    expect_fix("flags & mask == 0", "AZ-E0401", "(flags & mask) == 0");
    expect_fix("a + 1 < b", "AZ-E0401", "(a + 1) < b");
    expect_fix("a == b + c", "AZ-E0401", "a == (b + c)");
    expect_fix("a && b == c", "AZ-E0401", "a && (b == c)");
    expect_fix("a << 1 + b", "AZ-E0401", "a << (1 + b)");
}

TEST_CASE("AZ-E0402 operator after `/` or `%` in one multiplicative run") {
    expect_fix("a / b * c", "AZ-E0402", "(a / b) * c");
    expect_fix("a / b / c", "AZ-E0402", "(a / b) / c");
    expect_fix("a % b * c", "AZ-E0402", "(a % b) * c");
    expect_fix("a / b * c / d", "AZ-E0402", "(a / b) * c / d");
    expect_fix("x + a % b % c", "AZ-E0402", "x + (a % b) % c");
}

TEST_CASE("AZ-E0403 chained comparison or shift operators") {
    CHECK_FALSE(only("a < b < c", "AZ-E0403").fix.has_value());
    CHECK_FALSE(only("a == b != c", "AZ-E0403").fix.has_value());
    expect_fix("x << 1 << 2", "AZ-E0403", "(x << 1) << 2");
    expect_fix("x >> 1 << 2 >> 3", "AZ-E0403", "((x >> 1) << 2) >> 3");
}

TEST_CASE("AZ-E0404 different bitwise or logic operators mixed") {
    expect_fix("a & b | c", "AZ-E0404", "(a & b) | c");
    expect_fix("a && b || c", "AZ-E0404", "(a && b) || c");
    expect_fix("a | b & c", "AZ-E0404", "a | (b & c)");
    expect_fix("a & b ^ c | d", "AZ-E0404", "((a & b) ^ c) | d");
}

TEST_CASE("AZ-E0405 `!` or `~` operand under another family's operator") {
    expect_fix("!a == b", "AZ-E0405", "(!a) == b");
    expect_fix("~a + b", "AZ-E0405", "(~a) + b");
    expect_fix("a == !b", "AZ-E0405", "a == (!b)");
    expect_fix("!a & b", "AZ-E0405", "(!a) & b");
}

TEST_CASE("every operator pair of §3.3 without parentheses reports its code") {
    for (const OperatorRow& first : kOperators) {
        for (const OperatorRow& second : kOperators) {
            const std::string expr =
                "a " + std::string(first.spelling) + " b " + std::string(second.spelling) + " c";
            CAPTURE(expr);
            const std::string_view code = pair_code(first, second);
            if (code.empty()) {
                CHECK(codes(parse_text(in_let(expr))).empty());
                continue;
            }
            const azri::Diagnostic diagnostic = only(expr, code);
            const bool comparison_chain = code == "AZ-E0403" && first.family == Family::comparison;
            if (comparison_chain) {
                CHECK_FALSE(diagnostic.fix.has_value());
                continue;
            }
            REQUIRE(diagnostic.fix.has_value());
            const std::string fixed = azri::apply_fix(in_let(expr), *diagnostic.fix);
            CAPTURE(fixed);
            CHECK(fixed.find('(') != std::string::npos);
            CHECK(codes(parse_text(fixed)).empty());
        }
    }
}

TEST_CASE("a chain with several violations reports only the lowest code") {
    expect_fix("!a == b && c", "AZ-E0401", "((!a) == b) && c");
    expect_fix("a / b * c + d < e", "AZ-E0401", "((a / b) * c + d) < e");
    CHECK_FALSE(only("!a < b < c", "AZ-E0403").fix.has_value());
    expect_fix("!a / b * c", "AZ-E0402", "((!a) / b) * c");
}

TEST_CASE("parenthesized operands are single operands of a chain") {
    CHECK(tree("(a & b) | (c & d)") == "(| [(& a b)] [(& c d)])");
    CHECK(tree("(!a) == b") == "(== [(! a)] b)");
    CHECK(tree("(a < b) == (c < d)") == "(== [(< a b)] [(< c d)])");
    CHECK(tree("f(a + b * c, d)") == "(call f (+ a (* b c)) d)");
}

TEST_CASE("AZ-E0401 a chain with a chained comparison offers no fix") {
    CHECK_FALSE(only("a < b < c && d", "AZ-E0401").fix.has_value());
    CHECK_FALSE(only("a < b + c < d", "AZ-E0401").fix.has_value());
    CHECK_FALSE(only("a == b & c == d", "AZ-E0401").fix.has_value());
    // Comparisons separated by `&&` or `||` are not chained: the fix stays.
    expect_fix("a < b && c < d", "AZ-E0401", "(a < b) && (c < d)");
    expect_fix("a < b || c + 1 < d", "AZ-E0401", "(a < b) || ((c + 1) < d)");
}
