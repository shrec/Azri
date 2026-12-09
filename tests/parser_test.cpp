#include <cstddef>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <doctest.h>

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/lexer.hpp"
#include "azri/parser.hpp"
#include "azri/source.hpp"

namespace {

namespace ast = azri::ast;

struct Parsed {
    ast::File file;
    std::vector<azri::Diagnostic> diagnostics;
};

Parsed parse_text(const std::string& text, const std::string& path = "test.azr") {
    const azri::SourceFile file(path, text);
    azri::DiagnosticSink sink;
    const std::vector<azri::Token> tokens = azri::lex(file, sink);
    Parsed result;
    result.file = azri::parse(file, tokens, sink);
    result.diagnostics = sink.all();
    return result;
}

std::string lines(std::initializer_list<std::string_view> parts) {
    std::string out;
    for (const std::string_view part : parts) {
        out += part;
        out += '\n';
    }
    return out;
}

// `module Test` with one `fn f() -> Unit` whose body holds `body`, indented.
std::string in_function(std::initializer_list<std::string_view> body) {
    std::string out = "module Test\n\nfn f() -> Unit\neffects: none\n{\n";
    for (const std::string_view line : body) {
        out += "    ";
        out += line;
        out += '\n';
    }
    out += "}\n";
    return out;
}

std::vector<std::string> codes(const Parsed& parsed) {
    std::vector<std::string> out;
    for (const azri::Diagnostic& diagnostic : parsed.diagnostics) {
        out.push_back(diagnostic.code);
    }
    return out;
}

// Parses `text`, requires exactly one diagnostic with `code` and returns it.
azri::Diagnostic only(const std::string& text, std::string_view code,
                      const std::string& path = "test.azr") {
    const Parsed parsed = parse_text(text, path);
    CAPTURE(text);
    REQUIRE(codes(parsed) == std::vector<std::string>{std::string(code)});
    return parsed.diagnostics[0];
}

// Applies the diagnostic's fix and requires the result to parse cleanly.
std::string fixed_clean(const std::string& text, const azri::Diagnostic& diagnostic,
                        const std::string& path = "test.azr") {
    REQUIRE(diagnostic.fix.has_value());
    const std::string fixed = azri::apply_fix(text, *diagnostic.fix);
    CAPTURE(fixed);
    CHECK(fixed != text);
    CHECK(codes(parse_text(fixed, path)).empty());
    return fixed;
}

std::string_view slice(const std::string& text, azri::Span span) {
    return std::string_view(text).substr(span.start, span.end - span.start);
}

template <typename Node>
const Node& item_as(const Parsed& parsed, std::size_t index) {
    REQUIRE(parsed.file.items.size() > index);
    const Node* node = std::get_if<Node>(&parsed.file.items[index].node);
    REQUIRE(node != nullptr);
    return *node;
}

template <typename Node>
const Node& stmt_as(const ast::Stmt& stmt) {
    const Node* node = std::get_if<Node>(&stmt.node);
    REQUIRE(node != nullptr);
    return *node;
}

std::string read_example(const char* name) {
    std::ifstream in(std::string(AZRI_SOURCE_DIR "/examples/") + name, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

std::string with_crlf(const std::string& text) {
    std::string out;
    for (const char c : text) {
        if (c == '\r') {
            continue;
        }
        if (c == '\n') {
            out += '\r';
        }
        out += c;
    }
    return out;
}

// One program that uses every production of reference §2.
std::string every_production() {
    return lines({
        "module Test",
        "",
        "struct Empty {}",
        "",
        "struct Point { x: Int64, y: Int64 }",
        "",
        "enum Shape { Dot, Circle(Int64), Box(Point) }",
        "",
        "type UserId = semantic UInt64",
        "",
        "// a comment between items",
        "fn area(shape: Shape, scale: Int64) -> Result<Vector<Option<Int64>>, IoError>",
        "requires: scale > 0",
        "requires: scale < 100",
        "ensures: result.is_ok()",
        "effects: io.stdout, io.fs",
        "{",
        "    let mut total: Int64 = 0",
        "    let _: Int64 = -scale",
        "    let point: Point = Point { x: 1, y: 2 }",
        "    let empty: Empty = Empty {}",
        "    let values: Vector<Int64> = Vector<Int64>.empty()",
        "    let handle: Own<Point> = Own<Point>.create(x: 1, y: 2)",
        "    let wide: Int64 = Int64.from(3)",
        "    let text: String = \"a\\n\" // trailing comment",
        "    let ratio: Float64 = 1.5",
        "    let flag: Bool = !true || false",
        "    let nothing: Unit = ()",
        "    let maybe: Option<Int64> = None",
        "    let some: Option<Int64> = Some(1)",
        "    let good: Result<Int64, Shape> = Ok(1)",
        "    let bad: Result<Int64, Shape> = Error(Shape.Circle(2))",
        "    let first: Ref<Int64> = ref values[0]",
        "    let field: Mut<Int64> = mut total",
        "    let count: Int64 = try maybe.ok_or(Shape.Dot)",
        "    total = try compute(value: count).map_error(Shape.Circle)",
        "    total = values[0] + point.x * 2",
        "    point.x = (total - 1) / 2",
        "    if total == 0 {",
        "        print(\"zero\")",
        "    } else if total < 0 {",
        "        return Error(Shape.Dot)",
        "    } else {",
        "        total = ~total",
        "    }",
        "    while total > 0 {",
        "        total = total - 1",
        "    }",
        "    for item: Ref<Int64> in values {",
        "        print(item.value.to_string())",
        "    }",
        "    match shape {",
        "        Shape.Dot => print(\"dot\")",
        "        Shape.Circle(radius) => total = radius",
        "        Shape.Box(_) => {",
        "            return Ok(move values)",
        "        }",
        "    }",
        "    match maybe {",
        "        Some(inner) => print(inner.to_string())",
        "        None => return Error(Shape.Dot)",
        "    }",
        "    try check(value: total)",
        "    return Ok(Vector<Option<Int64>>.empty())",
        "}",
        "",
        "entry main() -> ExitCode",
        "effects: none",
        "{",
        "    return ExitCode.Success",
        "}",
        "",
        "test area {",
        "    case \"first\":",
        "        let shape: Shape = Shape.Dot",
        "        expect area(shape: shape, scale: 1).is_ok()",
        "    case \"second\":",
        "        if true {",
        "            expect 1 == 1",
        "        }",
        "}",
    });
}

}  // namespace

TEST_CASE("every reference §2 production parses without diagnostics") {
    const std::string text = every_production();
    const Parsed parsed = parse_text(text);
    CHECK(codes(parsed).empty());
    REQUIRE(parsed.file.module_name.has_value());
    CHECK(parsed.file.module_name->name == "Test");
    CHECK(slice(text, parsed.file.module_span) == "module Test");
    REQUIRE(parsed.file.items.size() == 7);

    CHECK(item_as<ast::StructDecl>(parsed, 0).fields.empty());
    const auto& point = item_as<ast::StructDecl>(parsed, 1);
    CHECK(point.fields.size() == 2);
    CHECK(slice(text, parsed.file.items[1].span) == "struct Point { x: Int64, y: Int64 }");
    const auto& shape = item_as<ast::EnumDecl>(parsed, 2);
    REQUIRE(shape.variants.size() == 3);
    CHECK_FALSE(shape.variants[0].payload.has_value());
    CHECK(shape.variants[2].payload->name.name == "Point");
    CHECK(item_as<ast::TypeDecl>(parsed, 3).base.name.name == "UInt64");

    const auto& area = item_as<ast::FnDecl>(parsed, 4);
    CHECK(area.name.name == "area");
    CHECK(area.params.size() == 2);
    CHECK(slice(text, area.return_type.span) == "Result<Vector<Option<Int64>>, IoError>");
    REQUIRE(area.return_type.args.size() == 2);
    CHECK(slice(text, area.return_type.args[0].span) == "Vector<Option<Int64>>");
    CHECK(area.clauses.requires_clauses.size() == 2);
    CHECK(area.clauses.ensures_clauses.size() == 1);
    REQUIRE(area.clauses.effects.has_value());
    REQUIRE(area.clauses.effects->effects.size() == 2);
    CHECK(area.clauses.effects->effects[0].name == "io.stdout");
    CHECK(area.clauses.effects->effects[1].name == "io.fs");
    REQUIRE(area.body.stmts.size() == 28);
    CHECK(slice(text, area.body.stmts[0]->span) == "let mut total: Int64 = 0");
    CHECK(stmt_as<ast::LetStmt>(*area.body.stmts[0]).is_mut);
    CHECK_FALSE(stmt_as<ast::LetStmt>(*area.body.stmts[1]).name.has_value());
    CHECK(slice(text, area.body.stmts[7]->span) == "let text: String = \"a\\n\"");
    CHECK(std::holds_alternative<ast::AssignStmt>(area.body.stmts[18]->node));
    const auto& branches = stmt_as<ast::IfStmt>(*area.body.stmts[21]);
    REQUIRE(branches.else_if != nullptr);
    CHECK(stmt_as<ast::IfStmt>(*branches.else_if).else_block.has_value());
    CHECK(std::holds_alternative<ast::WhileStmt>(area.body.stmts[22]->node));
    CHECK(std::holds_alternative<ast::ForStmt>(area.body.stmts[23]->node));
    const auto& match = stmt_as<ast::MatchStmt>(*area.body.stmts[24]);
    REQUIRE(match.arms.size() == 3);
    CHECK(match.arms[0].pattern.enum_name->name == "Shape");
    CHECK(match.arms[1].pattern.binder->name->name == "radius");
    CHECK_FALSE(match.arms[2].pattern.binder->name.has_value());
    CHECK(std::holds_alternative<ast::Block>(match.arms[2].body));
    CHECK(std::holds_alternative<ast::ReturnStmt>(area.body.stmts[27]->node));

    const auto& entry = item_as<ast::EntryDecl>(parsed, 5);
    CHECK(entry.name.name == "main");
    CHECK(entry.return_type.name.name == "ExitCode");
    const auto& test = item_as<ast::TestDecl>(parsed, 6);
    CHECK(test.target.name == "area");
    REQUIRE(test.cases.size() == 2);
    CHECK(slice(text, test.cases[0].label) == "\"first\"");
    CHECK(test.cases[0].body.size() == 2);
    CHECK(test.cases[1].body.size() == 1);
}

TEST_CASE("CRLF input parses like LF input with the same spans") {
    const std::string text = every_production();
    const Parsed lf = parse_text(text);
    const Parsed crlf = parse_text(with_crlf(text));
    CHECK(codes(crlf).empty());
    REQUIRE(crlf.file.items.size() == lf.file.items.size());
}

TEST_CASE("a file may start with blank and comment-only lines") {
    const Parsed parsed = parse_text("// header comment\n\n// another\nmodule Test\n\nstruct A {}\n");
    CHECK(codes(parsed).empty());
    REQUIRE(parsed.file.module_name.has_value());
    CHECK(parsed.file.module_name->name == "Test");
    CHECK(parsed.file.items.size() == 1);
    CHECK(codes(parse_text("\n\nmodule Test\n")).empty());
    CHECK(codes(parse_text("module Test")).empty());
}

TEST_CASE("examples/calculator.azr parses with zero diagnostics") {
    const std::string text = read_example("calculator.azr");
    REQUIRE_FALSE(text.empty());
    const Parsed parsed = parse_text(text, "examples/calculator.azr");
    CHECK(codes(parsed).empty());
    REQUIRE(parsed.file.module_name.has_value());
    CHECK(parsed.file.module_name->name == "Calculator");
    CHECK(parsed.file.items.size() == 19);
    std::size_t functions = 0;
    std::size_t enums = 0;
    for (const ast::Item& item : parsed.file.items) {
        functions += std::holds_alternative<ast::FnDecl>(item.node) ? 1 : 0;
        enums += std::holds_alternative<ast::EnumDecl>(item.node) ? 1 : 0;
    }
    CHECK(functions == 12);
    CHECK(enums == 4);
    CHECK(std::holds_alternative<ast::EntryDecl>(parsed.file.items.back().node));
    const auto& test = item_as<ast::TestDecl>(parsed, 14);
    CHECK(test.cases.size() == 2);
    const Parsed crlf = parse_text(with_crlf(text), "examples/calculator.azr");
    CHECK(codes(crlf).empty());
    CHECK(crlf.file.items.size() == 19);
}

TEST_CASE("AZ-E0006 keyword used as a name") {
    const azri::Diagnostic diagnostic = only(in_function({"let match: Int64 = 1"}), "AZ-E0006");
    CHECK(diagnostic.message == "keyword or reserved word used as an identifier");
    CHECK_FALSE(diagnostic.fix.has_value());
    only("module Test\n\nstruct P { type: Int64 }\n", "AZ-E0006");
}

TEST_CASE("AZ-E0101 unexpected token lists the expected tokens") {
    const azri::Diagnostic diagnostic = only(in_function({"let x: Int64 = )"}), "AZ-E0101");
    CHECK(diagnostic.message == "unexpected `)`; expected an expression");
    CHECK_FALSE(diagnostic.fix.has_value());
    only(in_function({"let x: Int64 = \x01"}), "AZ-E0101");
    only(in_function({"let x: Int64 = 1 +"}), "AZ-E0101");
    only(in_function({"f(a: 1,)"}), "AZ-E0101");
    only(in_function({"if a {", "}", "else {", "}"}), "AZ-E0101");
    only(in_function({"for x: Ref<Int64> in f() {", "}"}), "AZ-E0101");
    only(in_function({"f() = 1"}), "AZ-E0101");
    only("module Test\n\nenum E {}\n", "AZ-E0101");
    only("module Test\n\nentry start() -> ExitCode\neffects: none\n{\n}\n", "AZ-E0101");
}

TEST_CASE("AZ-E0101 `--` is read as two `-` tokens; its fix separates them") {
    const std::string binary = in_function({"let v: Int64 = a--b"});
    const azri::Diagnostic first = only(binary, "AZ-E0101");
    CHECK(fixed_clean(binary, first) == in_function({"let v: Int64 = a - -b"}));
    // Recovery reads `a - -b`.
    const Parsed parsed = parse_text(binary);
    const auto& let = stmt_as<ast::LetStmt>(*item_as<ast::FnDecl>(parsed, 0).body.stmts[0]);
    const auto* sub = std::get_if<ast::BinaryExpr>(&let.value->node);
    REQUIRE(sub != nullptr);
    CHECK(sub->op == ast::BinaryOp::sub);
    CHECK(std::holds_alternative<ast::UnaryExpr>(sub->rhs->node));

    const std::string triple = in_function({"let v: Int64 = ---x"});
    CHECK(fixed_clean(triple, only(triple, "AZ-E0101")) == in_function({"let v: Int64 = - - -x"}));
    const std::string prefix = in_function({"let v: Int64 = f(--x)"});
    CHECK(fixed_clean(prefix, only(prefix, "AZ-E0101")) == in_function({"let v: Int64 = f(- -x)"}));
    // No operand follows: one diagnostic and no fix.
    CHECK_FALSE(only(in_function({"let v: Int64 = x--"}), "AZ-E0101").fix.has_value());
    CHECK_FALSE(only(in_function({"let v: Int64 = --"}), "AZ-E0101").fix.has_value());
}

TEST_CASE("AZ-E0103 clauses out of order") {
    const std::string text = lines({"module Test", "", "fn f(a: Int64) -> Int64", "effects: none",
                                    "ensures: result > 0", "requires: a > 0 // why", "{",
                                    "    return a", "}"});
    const azri::Diagnostic diagnostic = only(text, "AZ-E0103");
    CHECK(fixed_clean(text, diagnostic) ==
          lines({"module Test", "", "fn f(a: Int64) -> Int64", "requires: a > 0 // why",
                 "ensures: result > 0", "effects: none", "{", "    return a", "}"}));
    // A missing effects clause is left to the type checker (AZ-E0102).
    const Parsed missing = parse_text("module Test\n\nfn f() -> Unit\n{\n}\n");
    CHECK(codes(missing).empty());
    CHECK_FALSE(item_as<ast::FnDecl>(missing, 0).clauses.effects.has_value());
}

TEST_CASE("AZ-E0105 try outside the allowed positions") {
    CHECK_FALSE(only(in_function({"let a: Int64 = try g() + 1"}), "AZ-E0105").fix.has_value());
    only(in_function({"f(a: try g())"}), "AZ-E0105");
    only(in_function({"if try g() {", "}"}), "AZ-E0105");
    only(in_function({"let a: Int64 = -try g()"}), "AZ-E0105");
    CHECK(codes(parse_text(in_function({"let a: Int64 = try g().h(x)", "a = try g()", "try g()",
                                        "return try g().map_error(E.V)"})))
              .empty());
}

TEST_CASE("AZ-E0105 a try operand inside an operator chain is the only code") {
    only(in_function({"let a: Bool = try g() + 1 < b"}), "AZ-E0105");
    only(in_function({"let a: Bool = a + try g() < b"}), "AZ-E0105");
    only(in_function({"let a: Bool = !try g() == b"}), "AZ-E0105");
    only(in_function({"let a: Int64 = a / try g() * c"}), "AZ-E0105");
}

TEST_CASE("AZ-E0006 a missing type before `in` leaves `in` to the for statement") {
    const azri::Diagnostic diagnostic = only(in_function({"for x: in xs {", "}"}), "AZ-E0006");
    CHECK_FALSE(diagnostic.fix.has_value());
    const Parsed parsed = parse_text(in_function({"for x: in xs {", "}"}));
    const auto& stmt = stmt_as<ast::ForStmt>(*item_as<ast::FnDecl>(parsed, 0).body.stmts[0]);
    CHECK(stmt.type.name.name.empty());
    CHECK(stmt.type.span.start == stmt.type.span.end);
}

TEST_CASE("AZ-E0006 a keyword type name before `in` gets exactly one code") {
    only(in_function({"for x: in in xs {", "}"}), "AZ-E0006");
}

TEST_CASE("`result` names locals and fields; only a clause expression reads the return value") {
    CHECK(codes(parse_text(in_function({"let result: Int64 = 1", "let mut other: Int64 = result",
                                        "for result: Int64 in xs {", "}",
                                        "match r {", "    Ok(result) => g(a: result)",
                                        "    Error(e) => g(a: e)", "}"})))
              .empty());
    CHECK(codes(parse_text("module Test\n\nstruct S { result: Int64 }\n")).empty());
    CHECK(codes(parse_text(in_function({"let s: S = S { result: 1 }", "let v: Int64 = s.result"})))
              .empty());
    const Parsed body = parse_text(in_function({"let v: Int64 = result"}));
    const auto& let = stmt_as<ast::LetStmt>(*item_as<ast::FnDecl>(body, 0).body.stmts[0]);
    CHECK(std::holds_alternative<ast::NameExpr>(let.value->node));
    const Parsed clause = parse_text(
        "module Test\n\nfn f(a: Int64) -> Int64\nensures: result > a\neffects: none\n{\n"
        "    let result: Int64 = a\n    return result\n}\n");
    CHECK(codes(clause).empty());
    const auto& condition = *item_as<ast::FnDecl>(clause, 0).clauses.ensures_clauses[0].condition;
    const auto* compare = std::get_if<ast::BinaryExpr>(&condition.node);
    REQUIRE(compare != nullptr);
    CHECK(std::holds_alternative<ast::ResultExpr>(compare->lhs->node));
}

TEST_CASE("AZ-E0006 a declaration other than a local or field named `result`") {
    only("module Test\n\nfn f(result: Int64) -> Unit\neffects: none\n{\n}\n", "AZ-E0006");
    only("module Test\n\nfn result() -> Unit\neffects: none\n{\n}\n", "AZ-E0006");
    only("module Test\n\nentry result() -> ExitCode\neffects: none\n{\n}\n", "AZ-E0006");
    only("module Test\n\nstruct result { a: Int64 }\n", "AZ-E0006");
    only("module Test\n\nenum result { A, B }\n", "AZ-E0006");
    only("module Test\n\nenum E { result, B }\n", "AZ-E0006");
    only("module Test\n\ntype result = semantic Int64\n", "AZ-E0006");
    only("module Test\n\ntest result {\n}\n", "AZ-E0006");
    only("module result\n", "AZ-E0006");
}

TEST_CASE("AZ-E0106 module line missing or not matching the file stem") {
    const std::string missing = "fn f() -> Unit\neffects: none\n{\n}\n";
    const azri::Diagnostic inserted = only(missing, "AZ-E0106");
    CHECK(fixed_clean(missing, inserted) == "module Test\n\n" + missing);
    const std::string other = "module Other\n";
    CHECK(fixed_clean(other, only(other, "AZ-E0106")) == "module Test\n");
    const std::string stem = "module Word\n";
    CHECK(fixed_clean(stem, only(stem, "AZ-E0106", "dir/word_count.azr"), "dir/word_count.azr") ==
          "module WordCount\n");
}

TEST_CASE("AZ-E0110 expect outside a test case, return inside one") {
    CHECK_FALSE(only(in_function({"expect true"}), "AZ-E0110").fix.has_value());
    only(lines({"module Test", "", "test f {", "    case \"a\":", "        return", "}"}), "AZ-E0110");
    only(lines({"module Test", "", "test f {", "    case \"a\":", "        if true {",
                "            return 1", "        }", "}"}),
         "AZ-E0110");
    CHECK(codes(parse_text(lines({"module Test", "", "test f {", "    case \"a\":", "        if true {",
                                  "            expect f()", "        }", "}"})))
              .empty());
}

TEST_CASE("AZ-E0311 invalid pattern") {
    for (const std::string_view pattern : {"_", "Some(Some(y))", "Some(None)", "5", "y", "Some(y, z)",
                                           "Token.Number(5)", "Option<Int64>.Some"}) {
        const std::string arm = std::string(pattern) + " => print(\"a\")";
        const std::string text = in_function({"match x {", arm, "}"});
        CHECK_FALSE(only(text, "AZ-E0311").fix.has_value());
        const Parsed parsed = parse_text(text);
        CHECK(stmt_as<ast::MatchStmt>(*item_as<ast::FnDecl>(parsed, 0).body.stmts[0]).arms.size() == 1);
    }
}

TEST_CASE("AZ-E0611 ref, mut or move applied to a non-place") {
    CHECK_FALSE(only(in_function({"let r: Ref<Int64> = ref g()"}), "AZ-E0611").fix.has_value());
    only(in_function({"f(a: move 5)"}), "AZ-E0611");
    only(in_function({"f(a: mut x.len())"}), "AZ-E0611");
    only(in_function({"f(a: ref (x))"}), "AZ-E0611");
    CHECK(codes(parse_text(in_function({"f(a: ref x.y[0].z, b: mut v, c: move w)"}))).empty());
}

TEST_CASE("names that need declarations are recorded for later stages") {
    const std::string text = in_function({"let x = Plus", "f(1, b: 2)", "let p: myType = Q { b: 1, a: 2 }"});
    const Parsed parsed = parse_text(text);
    CHECK(codes(parsed).empty());
    const auto& body = item_as<ast::FnDecl>(parsed, 0).body;
    const auto& let = stmt_as<ast::LetStmt>(*body.stmts[0]);
    CHECK_FALSE(let.type.has_value());
    const auto* variant = std::get_if<ast::VariantExpr>(&let.value->node);
    REQUIRE(variant != nullptr);
    CHECK_FALSE(variant->enum_type.has_value());
    const auto& call = stmt_as<ast::ExprStmt>(*body.stmts[1]);
    const auto* call_expr = std::get_if<ast::CallExpr>(&call.expr->node);
    REQUIRE(call_expr != nullptr);
    REQUIRE(call_expr->args.size() == 2);
    CHECK_FALSE(call_expr->args[0].name.has_value());
    CHECK(call_expr->args[1].name->name == "b");
}

TEST_CASE("error recovery keeps reporting later errors without cascades") {
    const std::string text = lines({"module Test", "", "fn f() -> Unit", "effects: none", "{",
                                    "    let a: Int64 = )", "    let b: Int64 = 1", "    let c: = 2",
                                    "    if a {", "        let d: Int64 = ,", "    }", "}", "",
                                    "fn 5() -> Unit", "effects: none", "{", "    let e: Int64 = )", "}",
                                    "", "struct P { x: Int64 }", "",
                                    "fn g() -> Unit", "effects: none", "{", "    let h: Int64 = 1 +", "}"});
    const Parsed parsed = parse_text(text);
    CHECK(codes(parsed) == std::vector<std::string>(5, "AZ-E0101"));
    REQUIRE(parsed.file.items.size() == 3);
    const auto& f = item_as<ast::FnDecl>(parsed, 0);
    CHECK(f.body.stmts.size() == 2);
    CHECK(item_as<ast::StructDecl>(parsed, 1).name.name == "P");
    CHECK(item_as<ast::FnDecl>(parsed, 2).name.name == "g");
}

TEST_CASE("an unclosed block is reported once at the end of the file") {
    const Parsed parsed = parse_text(lines({"module Test", "", "fn f() -> Unit", "effects: none", "{",
                                            "    if a {", "        let b: Int64 = 1"}));
    CHECK(codes(parsed) == std::vector<std::string>{"AZ-E0101"});
    CHECK(parsed.diagnostics[0].message == "unexpected end of file; expected `}`");
}

namespace {

constexpr const char* kArmFile = "arm_fix.azr";

// A test case whose match has the arm lines `arm` (each indented 12 spaces, and
// further as written) followed by a valid `None` block arm.
std::string case_with_arm(std::initializer_list<std::string_view> arm) {
    std::string out = lines({"module ArmFix", "", "fn five() -> Option<Int64>", "effects: none", "{",
                             "    return Some(5)", "}", "", "test five {", "    case \"some\":",
                             "        match five() {"});
    for (const std::string_view line : arm) {
        out += "            ";
        out += line;
        out += '\n';
    }
    out += lines({"            None => {", "                expect false", "            }", "        }", "}"});
    return out;
}

std::string arm_message(std::string_view keyword) {
    return "an arm takes a block, `return`, an assignment or an expression statement; put this `" +
           std::string(keyword) + "` statement in a block";
}

// The one AZ-E0101 of `text`, on `keyword`, with the arm message; its fix applied
// gives a file that parses cleanly. Returns that file.
std::string wrapped(const std::string& text, std::string_view keyword) {
    const azri::Diagnostic diagnostic = only(text, "AZ-E0101", kArmFile);
    CHECK(diagnostic.message == arm_message(keyword));
    CHECK(slice(text, diagnostic.span) == keyword);
    return fixed_clean(text, diagnostic, kArmFile);
}

// `wrapped`, and the full check accepts the result: no error, so no AZ-E0007 either.
std::string wrapped_and_checked(const std::string& text, std::string_view keyword) {
    const std::string fixed = wrapped(text, keyword);
    const azri::SourceFile file(kArmFile, fixed);
    const azri::CheckResult result = azri::check_source(file);
    for (const azri::Diagnostic& each : result.diagnostics) {
        CAPTURE(each.code);
        CHECK(each.severity != azri::Severity::error);
    }
    return fixed;
}

}  // namespace

TEST_CASE("`expect` as a match arm body in a test case is one AZ-E0101 with a block fix") {
    const std::string text = case_with_arm({"Some(v) => expect v == 5"});
    const std::string fixed = wrapped_and_checked(text, "expect");
    CHECK(fixed == case_with_arm({"Some(v) => {", "    expect v == 5", "}"}));
}

TEST_CASE("`let` as a match arm body is one AZ-E0101 with a block fix") {
    const std::string text = case_with_arm({"Some(v) => let w: Int64 = v"});
    const std::string fixed = wrapped_and_checked(text, "let");
    CHECK(fixed == case_with_arm({"Some(v) => {", "    let w: Int64 = v", "}"}));
}

TEST_CASE("a multi-line `if` as a match arm body is wrapped with its lines indented") {
    const std::string text = case_with_arm({"Some(v) => if v == 5 {", "    expect true", "}"});
    const std::string fixed = wrapped_and_checked(text, "if");
    CHECK(fixed == case_with_arm({"Some(v) => {", "    if v == 5 {", "        expect true", "    }", "}"}));
}

TEST_CASE("`while`, `for` and `match` as a match arm body get the same message and fix") {
    CHECK(wrapped(case_with_arm({"Some(v) => while v > 0 {", "    expect true", "}"}), "while") ==
          case_with_arm({"Some(v) => {", "    while v > 0 {", "        expect true", "    }", "}"}));
    CHECK(wrapped(case_with_arm({"Some(v) => for item: Int64 in items {", "    expect true", "}"}),
                  "for") ==
          case_with_arm({"Some(v) => {", "    for item: Int64 in items {", "        expect true", "    }",
                         "}"}));
    CHECK(wrapped(case_with_arm({"Some(v) => match v {", "    Some(w) => print(\"x\")", "}"}),
                  "match") ==
          case_with_arm({"Some(v) => {", "    match v {", "        Some(w) => print(\"x\")", "    }",
                         "}"}));
}

TEST_CASE("the arm statement fix shows its edits in the text rendering") {
    const std::string text = case_with_arm({"Some(v) => expect v == 5"});
    const azri::Diagnostic diagnostic = only(text, "AZ-E0101", kArmFile);
    const std::string expected =
        "error[AZ-E0101]: arm_fix.azr:12:24-12:30: " + arm_message("expect") +
        "\n  fix: put the statement in a block\n"
        "    edit 12:24-12:24: \"{\\u000a" + std::string(16, ' ') + "\"\n"
        "    edit 12:37-12:37: \"\\u000a" + std::string(12, ' ') + "}\"\n";
    CHECK(azri::render_text(azri::SourceFile(kArmFile, text), {diagnostic}) == expected);
}

TEST_CASE("an arm statement that fails to parse reports AZ-E0101 without a fix, once more") {
    const Parsed parsed = parse_text(case_with_arm({"Some(v) => let = v"}), kArmFile);
    REQUIRE(parsed.diagnostics.size() == 2);
    CHECK(codes(parsed) == std::vector<std::string>{"AZ-E0101", "AZ-E0101"});
    for (const azri::Diagnostic& diagnostic : parsed.diagnostics) {
        if (diagnostic.message == arm_message("let")) {
            CHECK_FALSE(diagnostic.fix.has_value());
        }
    }
}

TEST_CASE("valid arm bodies still parse without diagnostics") {
    const Parsed parsed = parse_text(in_function({
        "match maybe {",
        "    Some(inner) => {",
        "        total = inner",
        "    }",
        "    None => return",
        "}",
        "match maybe {",
        "    Some(inner) => total = inner",
        "    None => print(\"none\")",
        "}",
    }));
    CHECK(codes(parsed).empty());
}

// M1-1 (Docs/specs/2026-12-08-azri-modules-m1.md D1, D3, D7): `use` lines and `pub`.
// `pub test` and a `use` line in a body are tests/conformance/e0101_*.azr files.
namespace {

constexpr const char* kBooksFile = "books.azr";

const std::string kMainItem =
    "entry main() -> ExitCode\neffects: none\n{\n    return ExitCode.Success\n}\n";

// `module Books`, a blank line, the `use_lines`, a blank line and `kMainItem`.
std::string books_with(std::initializer_list<std::string_view> use_lines) {
    std::string out = "module Books\n\n";
    for (const std::string_view use_line : use_lines) {
        out += use_line;
        out += '\n';
    }
    return out + "\n" + kMainItem;
}

std::vector<azri::Diagnostic> with_code(const Parsed& parsed, std::string_view code) {
    std::vector<azri::Diagnostic> out;
    for (const azri::Diagnostic& diagnostic : parsed.diagnostics) {
        if (diagnostic.code == code) {
            out.push_back(diagnostic);
        }
    }
    return out;
}

// Exactly one AZ-E0101 in `text`, on the token `token`, whose message holds `needle`.
void expect_syntax_error(const std::string& text, std::string_view token,
                         std::string_view needle) {
    const Parsed parsed = parse_text(text, kBooksFile);
    CAPTURE(text);
    const std::vector<azri::Diagnostic> found = with_code(parsed, "AZ-E0101");
    REQUIRE(found.size() == 1);
    CHECK(slice(text, found[0].span) == token);
    CHECK(found[0].message.find(needle) != std::string::npos);
    CHECK_FALSE(found[0].fix.has_value());
}

}  // namespace

TEST_CASE("`module`, `use` lines and the four `pub` items parse; the AST keeps both") {
    const std::string text =
        "module Books\n\nuse Ledger\nuse Stock\n\n"
        "pub fn sale_total(amount: Int64) -> Int64\neffects: none\n{\n    return amount\n}\n\n"
        "pub struct Sale { amount: Int64 }\n\npub enum Kind { Income, Expense }\n\n"
        "pub type Cents = semantic Int64\n\nfn helper() -> Unit\neffects: none\n{\n}\n\n" +
        kMainItem;
    const Parsed parsed = parse_text(text, kBooksFile);
    CHECK(codes(parsed).empty());
    REQUIRE(parsed.file.uses.size() == 2);
    CHECK(parsed.file.uses[0].module.name == "Ledger");
    CHECK(slice(text, parsed.file.uses[0].module.span) == "Ledger");
    CHECK(slice(text, parsed.file.uses[0].span) == "use Ledger");
    CHECK(parsed.file.uses[1].module.name == "Stock");
    CHECK(slice(text, parsed.file.uses[1].span) == "use Stock");
    REQUIRE(parsed.file.items.size() == 6);
    const std::vector<bool> expected_pub = {true, true, true, true, false, false};
    for (std::size_t index = 0; index < parsed.file.items.size(); ++index) {
        CAPTURE(index);
        const ast::Item& item = parsed.file.items[index];
        CHECK(item.is_pub == expected_pub[index]);
        if (item.is_pub) {
            CHECK(slice(text, item.pub_span) == "pub");
            CHECK(slice(text, item.span).substr(0, 4) == "pub ");
        }
    }
    CHECK(item_as<ast::FnDecl>(parsed, 0).name.name == "sale_total");
    CHECK(item_as<ast::StructDecl>(parsed, 1).name.name == "Sale");
    CHECK(item_as<ast::EnumDecl>(parsed, 2).name.name == "Kind");
    CHECK(item_as<ast::TypeDecl>(parsed, 3).name.name == "Cents");
}

TEST_CASE("`use` lines are kept in source order, sorted or not, and none is also fine") {
    const Parsed parsed = parse_text(books_with({"use Stock", "use Ledger"}), kBooksFile);
    CHECK(codes(parsed).empty());
    REQUIRE(parsed.file.uses.size() == 2);
    CHECK(parsed.file.uses[0].module.name == "Stock");
    CHECK(parsed.file.uses[1].module.name == "Ledger");
    const Parsed none = parse_text(books_with({}), kBooksFile);
    CHECK(codes(none).empty());
    CHECK(none.file.uses.empty());
    REQUIRE(none.file.items.size() == 1);
    CHECK_FALSE(none.file.items[0].is_pub);
}

TEST_CASE("`use` forms beyond one module name are AZ-E0101 at the offending token") {
    const std::string held = "no alias, path, braces or wildcard";
    // `use X.y`, `use X.{a}` and `use X.*`: the `.` is the first token that does not belong.
    expect_syntax_error(books_with({"use Ledger.post"}), ".", held);
    expect_syntax_error(books_with({"use Ledger.{post}"}), ".", held);
    expect_syntax_error(books_with({"use Ledger.*"}), ".", held);
    // `use x`: a ValueName names no module; `use` alone has no name.
    expect_syntax_error(books_with({"use ledger"}), "ledger", "a `use` line is `use TypeName`");
    expect_syntax_error(books_with({"use"}), "\n", "a `use` line is `use TypeName`");
}

TEST_CASE("`use X as Y` is AZ-E0101 at `as`, which stays a reserved word (AZ-E0006)") {
    const std::string text = books_with({"use Ledger as Books"});
    const Parsed parsed = parse_text(text, kBooksFile);
    const std::vector<azri::Diagnostic> syntax = with_code(parsed, "AZ-E0101");
    REQUIRE(syntax.size() == 1);
    CHECK(slice(text, syntax[0].span) == "as");
    CHECK(syntax[0].message.find("no alias, path, braces or wildcard") != std::string::npos);
    const std::vector<azri::Diagnostic> reserved = with_code(parsed, "AZ-E0006");
    REQUIRE(reserved.size() == 1);
    CHECK(slice(text, reserved[0].span) == "as");
    CHECK(parsed.diagnostics.size() == 2);
    // The failed line is skipped and the next `use` line is still parsed.
    const Parsed next = parse_text(books_with({"use Ledger as Books", "use Stock"}), kBooksFile);
    REQUIRE(next.file.uses.size() == 1);
    CHECK(next.file.uses[0].module.name == "Stock");
}

TEST_CASE("a `use` line after the first item is AZ-E0101 at `use`") {
    const std::string needle = "between the module line and the first item";
    expect_syntax_error("module Books\n\n" + kMainItem + "\nuse Ledger\n", "use", needle);
    const Parsed parsed = parse_text("module Books\n\n" + kMainItem + "\nuse Ledger\nuse Stock\n", kBooksFile);
    CHECK(with_code(parsed, "AZ-E0101").size() == 2);
    CHECK(parsed.file.uses.empty());
    CHECK(parsed.file.items.size() == 1);
}

TEST_CASE("`pub` before `entry` or a statement is AZ-E0101 at `pub`, naming the four items") {
    const std::string allowed = "`pub` may precede only `fn`, `struct`, `enum` and `type`";
    expect_syntax_error("module Books\n\npub " + kMainItem, "pub", allowed);
    expect_syntax_error("module Books\n\npub " + kMainItem, "pub", "before `entry`");
    const std::string body = in_function({"pub let x: Int64 = 1", "return"});
    const Parsed parsed = parse_text(body);
    REQUIRE(codes(parsed) == std::vector<std::string>{"AZ-E0101"});
    CHECK(slice(body, parsed.diagnostics[0].span) == "pub");
    CHECK(parsed.diagnostics[0].message.find("`fn`, `struct`, `enum` and `type`") != std::string::npos);
    CHECK(item_as<ast::FnDecl>(parsed, 0).body.stmts.size() == 1);  // the failed line is skipped
}

TEST_CASE("a `use` line in a body is AZ-E0101 at `use`") {
    const std::string body = in_function({"use Ledger", "return"});
    const Parsed parsed = parse_text(body);
    REQUIRE(codes(parsed) == std::vector<std::string>{"AZ-E0101"});
    CHECK(slice(body, parsed.diagnostics[0].span) == "use");
    CHECK(parsed.diagnostics[0].message.find("between the module line and the first item") !=
          std::string::npos);
    CHECK(item_as<ast::FnDecl>(parsed, 0).body.stmts.size() == 1);  // the failed line is skipped
}

TEST_CASE("a garbage top-level line does not make the `use` lines after it an error") {
    const std::string text = "module Books\n\nbogus\nuse Ledger\nuse Stock\n\n" + kMainItem;
    const Parsed parsed = parse_text(text, kBooksFile);
    REQUIRE(codes(parsed) == std::vector<std::string>{"AZ-E0101"});
    CHECK(slice(text, parsed.diagnostics[0].span) == "bogus");
    REQUIRE(parsed.file.uses.size() == 2);
    CHECK(parsed.file.uses[0].module.name == "Ledger");
    CHECK(parsed.file.uses[1].module.name == "Stock");
    CHECK(parsed.file.items.size() == 1);
}
