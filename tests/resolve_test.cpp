#include <algorithm>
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
#include "azri/lexer.hpp"
#include "azri/parser.hpp"
#include "azri/resolve.hpp"
#include "azri/source.hpp"

namespace {

namespace ast = azri::ast;

using Codes = std::vector<std::string>;

// One pass over `text`: lex, parse and resolve, keeping the parser's and the
// resolver's diagnostics apart. The program points into `file`, so a Run is
// never copied.
struct Run {
    ast::File file;
    azri::ResolvedProgram program;
    std::vector<azri::Diagnostic> parse_diagnostics;
    std::vector<azri::Diagnostic> diagnostics;
};

Run run(const std::string& text, const std::string& path = "test.azr", bool with_source = true) {
    const azri::SourceFile source(path, text);
    azri::DiagnosticSink parse_sink;
    const std::vector<azri::Token> tokens = azri::lex(source, parse_sink);
    Run result;
    result.file = azri::parse(source, tokens, parse_sink);
    result.parse_diagnostics = parse_sink.all();
    azri::DiagnosticSink sink;
    result.program = with_source ? azri::resolve(source, result.file, sink)
                                 : azri::resolve(result.file, sink);
    result.diagnostics = sink.all();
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

std::string lines(std::initializer_list<std::string_view> parts) {
    std::string out;
    for (const std::string_view part : parts) {
        out += part;
        out += '\n';
    }
    return out;
}

// `module Test`, `items` (each ending with a blank line), then `fn f(params)`
// whose body holds `body`.
std::string in_function(const std::string& items, std::initializer_list<std::string_view> body,
                        std::string_view params = "") {
    std::string out = "module Test\n\n" + items;
    out += "fn f(";
    out += params;
    out += ") -> Unit\neffects: none\n{\n";
    for (const std::string_view line : body) {
        out += "    ";
        out += line;
        out += '\n';
    }
    out += "}\n";
    return out;
}

std::string unit_fn(const std::string& name) {
    return "fn " + name + "() -> Unit\neffects: none\n{\n}\n\n";
}

// The resolver's codes for `text`, which the parser must accept without one.
Codes resolver_codes(const std::string& text) {
    const Run result = run(text);
    CAPTURE(text);
    REQUIRE(result.parse_diagnostics.empty());
    return codes_of(result.diagnostics);
}

// Requires exactly one resolver diagnostic with `code` and returns it.
azri::Diagnostic only(const std::string& text, std::string_view code) {
    const Run result = run(text);
    CAPTURE(text);
    REQUIRE(result.parse_diagnostics.empty());
    REQUIRE(codes_of(result.diagnostics) == Codes{std::string(code)});
    return result.diagnostics[0];
}

// Applies the fix and requires the pipeline to report nothing afterwards.
std::string fixed_clean(const std::string& text, const azri::Diagnostic& diagnostic) {
    REQUIRE(diagnostic.fix.has_value());
    const std::string fixed = azri::apply_fix(text, *diagnostic.fix);
    CAPTURE(fixed);
    CHECK(fixed != text);
    const Run result = run(fixed);
    CHECK(result.parse_diagnostics.empty());
    CHECK(result.diagnostics.empty());
    return fixed;
}

std::size_t count_of(const std::string& text, std::string_view needle) {
    std::size_t count = 0;
    for (std::size_t at = text.find(needle); at != std::string::npos;
         at = text.find(needle, at + needle.size())) {
        ++count;
    }
    return count;
}

template <typename Node>
const Node& item_as(const Run& result, std::size_t index) {
    REQUIRE(result.file.items.size() > index);
    const Node* node = std::get_if<Node>(&result.file.items[index].node);
    REQUIRE(node != nullptr);
    return *node;
}

template <typename Node>
const Node& stmt_as(const ast::StmtPtr& stmt) {
    REQUIRE(stmt != nullptr);
    const Node* node = std::get_if<Node>(&stmt->node);
    REQUIRE(node != nullptr);
    return *node;
}

std::string read_example(const char* name) {
    std::ifstream in(std::string(AZRI_SOURCE_DIR "/examples/") + name, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

}  // namespace

TEST_CASE("AZ-E0106 stays with the parser and its fix clears it") {
    const std::string wrong = "module Other\n";
    const Run result = run(wrong);
    CHECK(codes_of(result.parse_diagnostics) == Codes{"AZ-E0106"});
    CHECK(result.diagnostics.empty());
    REQUIRE(result.parse_diagnostics.size() == 1);
    REQUIRE(result.parse_diagnostics[0].fix.has_value());
    const Run fixed = run(azri::apply_fix(wrong, *result.parse_diagnostics[0].fix));
    CHECK(fixed.parse_diagnostics.empty());
    CHECK(fixed.diagnostics.empty());

    const Run missing = run("fn f() -> Unit\neffects: none\n{\n}\n");
    CHECK(codes_of(missing.parse_diagnostics) == Codes{"AZ-E0106"});
    CHECK(missing.diagnostics.empty());
}

TEST_CASE("AZ-E0201 unresolved name, variant or operation") {
    SUBCASE("a value name with one near candidate gets that fix") {
        const std::string text =
            in_function("", {"let count: Int64 = 1", "let other: Int64 = coutn"});
        const azri::Diagnostic diagnostic = only(text, "AZ-E0201");
        const std::string fixed = fixed_clean(text, diagnostic);
        CHECK(fixed.find("= count") != std::string::npos);
        CHECK(fixed.find("coutn") == std::string::npos);
    }
    SUBCASE("no candidate, no fix") {
        CHECK_FALSE(only(in_function("", {"let a: Int64 = zzzzzz"}), "AZ-E0201").fix.has_value());
    }
    SUBCASE("several candidates, no fix") {
        const std::string text = in_function("", {"let c: Int64 = ad"}, "ab: Int64, ac: Int64");
        CHECK_FALSE(only(text, "AZ-E0201").fix.has_value());
    }
    SUBCASE("an unresolved callee") {
        CHECK_FALSE(only(in_function("", {"let a: Int64 = missing(x: 1)"}), "AZ-E0201")
                        .fix.has_value());
    }
    SUBCASE("main is not a value") {
        const azri::Diagnostic diagnostic = only(in_function("", {"let a: Int64 = main()"}), "AZ-E0201");
        CHECK_FALSE(diagnostic.fix.has_value());
        CHECK(diagnostic.message.find("main") != std::string::npos);
    }
    SUBCASE("a variant of a known enum, with and without a candidate") {
        const std::string enum_item = "enum Color { Red, Green }\n\n";
        const std::string typo = in_function(enum_item, {"let c: Color = Color.Gren"});
        const std::string fixed = fixed_clean(typo, only(typo, "AZ-E0201"));
        CHECK(fixed.find("Color.Green") != std::string::npos);
        const std::string unknown = in_function(enum_item, {"let c: Color = Color.Purple"});
        CHECK_FALSE(only(unknown, "AZ-E0201").fix.has_value());
    }
    SUBCASE("a variant of a type that is not an enum") {
        CHECK_FALSE(only(in_function("", {"let c: Int64 = Int64.Foo"}), "AZ-E0201").fix.has_value());
    }
    SUBCASE("an unqualified variant that no enum declares") {
        const std::string text = in_function("enum Color { Red }\n\n", {"let c: Color = Zzzzzz"});
        CHECK_FALSE(only(text, "AZ-E0201").fix.has_value());
    }
    SUBCASE("a struct literal naming no type") {
        only(in_function("", {"let p: Int64 = Nope { a: 1 }"}), "AZ-E0201");
    }
    SUBCASE("the enum of a pattern") {
        const std::string text = in_function("enum Color { Red }\n\n",
                                             {"match c {", "    Colr.Red => print(\"r\")", "}"},
                                             "c: Color");
        fixed_clean(text, only(text, "AZ-E0201"));
    }
    SUBCASE("a type-qualified operation outside the five") {
        const std::string typo = in_function("", {"let a: Int64 = Int64.frm(1)"});
        CHECK(fixed_clean(typo, only(typo, "AZ-E0201")).find("Int64.from(1)") != std::string::npos);
        CHECK_FALSE(only(in_function("", {"let a: Int64 = Int64.zzzzzz(1)"}), "AZ-E0201")
                        .fix.has_value());
    }
    SUBCASE("every error is reported once") {
        const std::string text =
            in_function("", {"let a: Int64 = missing_one", "let b: Int64 = missing_two"});
        CHECK(resolver_codes(text) == Codes{"AZ-E0201", "AZ-E0201"});
    }
}

TEST_CASE("AZ-E0201 is not reported for receiver fields, methods or unknown types") {
    const std::string text = in_function("", {"let a: Int64 = text.nonexistent(1)",
                                              "let b: Int64 = text.missing_field",
                                              "let c: Nope = a"},
                                         "text: String");
    const Run result = run(text);
    CHECK(result.parse_diagnostics.empty());
    CHECK(result.diagnostics.empty());
    CHECK(result.program.unresolved_types.size() == 1);
}

TEST_CASE("AZ-E0202 duplicate declaration or redeclared built-in name") {
    SUBCASE("a duplicate function") {
        const azri::Diagnostic diagnostic =
            only(in_function(unit_fn("g") + unit_fn("g"), {}), "AZ-E0202");
        CHECK_FALSE(diagnostic.fix.has_value());
        CHECK(diagnostic.notes.size() == 1);
    }
    SUBCASE("a type declared twice, across struct and enum") {
        only(in_function("struct Point {}\n\nenum Point { A }\n\n", {}), "AZ-E0202");
    }
    SUBCASE("a duplicate field") {
        only(in_function("struct P { a: Int64, a: Int64 }\n\n", {}), "AZ-E0202");
    }
    SUBCASE("a duplicate variant") {
        only(in_function("enum E { A, A }\n\n", {}), "AZ-E0202");
    }
    SUBCASE("a duplicate parameter is AZ-E0202 only") {
        only(in_function("", {}, "a: Int64, a: Int64"), "AZ-E0202");
    }
    SUBCASE("a duplicate case label") {
        const std::string text = lines({"module Test", "", "fn f() -> Unit", "effects: none", "{", "}",
                                        "", "test f {", "    case \"a\":", "        expect true",
                                        "    case \"a\":", "        expect true", "}"});
        only(text, "AZ-E0202");
        CHECK(run(text, "test.azr", false).diagnostics.empty());
    }
    SUBCASE("a built-in function, type or constructor name") {
        only(in_function(unit_fn("print"), {}), "AZ-E0202");
        only(in_function("struct String {}\n\n", {}), "AZ-E0202");
        only(in_function("enum E { Some }\n\n", {}), "AZ-E0202");
        only(in_function("type Weak = semantic Int64\n\n", {}), "AZ-E0202");
    }
}

TEST_CASE("AZ-E0203 shadowing") {
    SUBCASE("a local reuses a parameter") {
        const azri::Diagnostic diagnostic =
            only(in_function("", {"let a: Int64 = 1"}, "a: Int64"), "AZ-E0203");
        CHECK_FALSE(diagnostic.fix.has_value());
        CHECK(diagnostic.notes.size() == 1);
    }
    SUBCASE("a local reuses a top-level function") {
        only(in_function(unit_fn("g"), {"let g: Int64 = 1"}), "AZ-E0203");
    }
    SUBCASE("a local reuses a built-in function") {
        only(in_function("", {"let print: Int64 = 1"}), "AZ-E0203");
        only(in_function("", {"let checked_add: Int64 = 1"}), "AZ-E0203");
    }
    SUBCASE("a nested local reuses an outer local") {
        only(in_function("", {"let a: Int64 = 1", "if true {", "    let a: Int64 = 2", "}"}),
             "AZ-E0203");
    }
    SUBCASE("a binder and a for variable reuse a visible local") {
        only(in_function("", {"let a: Int64 = 1", "match x {", "    Some(a) => print(\"a\")",
                              "    None => print(\"b\")", "}"},
                         "x: Option<Int64>"),
             "AZ-E0203");
        only(in_function("", {"let a: Int64 = 1", "for a: Ref<Int64> in xs {", "}"},
                         "xs: Vector<Int64>"),
             "AZ-E0203");
    }
    SUBCASE("entry main is not a value") {
        const std::string text = lines({"module Test", "", "entry main() -> ExitCode", "effects: none",
                                        "{", "    let main: Int64 = 1", "    return ExitCode.Success",
                                        "}"});
        CHECK(resolver_codes(text).empty());
    }
}

TEST_CASE("AZ-E0204 naming shape") {
    SUBCASE("a value name is renamed everywhere") {
        const std::string text =
            in_function("", {"let myValue: Int64 = 1", "let other: Int64 = myValue"});
        const std::string fixed = fixed_clean(text, only(text, "AZ-E0204"));
        CHECK(count_of(fixed, "my_value") == 2);
        CHECK(count_of(fixed, "myValue") == 0);
    }
    SUBCASE("a type name is renamed everywhere") {
        const std::string text = in_function("struct My_Type { a: Int64 }\n\n",
                                             {"let p: My_Type = My_Type { a: 1 }"});
        const std::string fixed = fixed_clean(text, only(text, "AZ-E0204"));
        CHECK(count_of(fixed, "MyType") == 3);
    }
    SUBCASE("a leading underscore is dropped") {
        const std::string text = in_function("", {"let _x: Int64 = 1"});
        CHECK(fixed_clean(text, only(text, "AZ-E0204")).find("let x:") != std::string::npos);
    }
    SUBCASE("no fix when the converted name is already used") {
        const std::string text =
            in_function("", {"let myValue: Int64 = 1", "let my_value: Int64 = 2"});
        CHECK_FALSE(only(text, "AZ-E0204").fix.has_value());
    }
    SUBCASE("one diagnostic per spelling") {
        const std::string text = in_function(
            "", {"let myValue: Int64 = 1", "let a: Int64 = myValue", "let b: Int64 = myValue"});
        CHECK(only(text, "AZ-E0204").fix->edits.size() == 3);
    }
}

TEST_CASE("`result` is an ordinary name outside clauses (§1.3)") {
    SUBCASE("locals, loop variables, binders and fields resolve") {
        const std::string items = "struct S { result: Int64 }\n\n";
        CHECK(resolver_codes(in_function(items, {"let result: Int64 = 1", "let mut r: Int64 = result",
                                                 "let s: S = S { result: r }",
                                                 "let v: Int64 = s.result"}))
                  .empty());
        CHECK(resolver_codes(in_function("", {"for result: Int64 in xs {", "}"}, "xs: Vector<Int64>"))
                  .empty());
    }
    SUBCASE("an undeclared use is the undeclared-name code, not AZ-E0320") {
        const azri::Diagnostic diagnostic = only(in_function("", {"let a: Int64 = result"}), "AZ-E0201");
        CHECK_FALSE(diagnostic.fix.has_value());
    }
    SUBCASE("a type named result gets AZ-E0006 from the parser and no AZ-E0204") {
        const Run result = run("module Test\n\nstruct result { a: Int64 }\n");
        CHECK(codes_of(result.parse_diagnostics) == Codes{"AZ-E0006"});
        CHECK(result.diagnostics.empty());
    }
    SUBCASE("no rename fix produces `result`") {
        const std::string text = in_function("", {"let _result: Int64 = 1"});
        CHECK_FALSE(only(text, "AZ-E0204").fix.has_value());
    }
}

TEST_CASE("AZ-E0205 unqualified user variant") {
    const std::string enum_item = "enum Color { Red, Green }\n\n";
    SUBCASE("in an expression") {
        const std::string text = in_function(enum_item, {"let c: Color = Red"});
        CHECK(fixed_clean(text, only(text, "AZ-E0205")).find("= Color.Red") != std::string::npos);
    }
    SUBCASE("in a pattern") {
        const std::string text =
            in_function(enum_item, {"match c {", "    Red => print(\"r\")", "}"}, "c: Color");
        CHECK(fixed_clean(text, only(text, "AZ-E0205")).find("Color.Red =>") != std::string::npos);
    }
    SUBCASE("several enums declare it: no fix") {
        const std::string text =
            in_function("enum A { Red }\n\nenum B { Red }\n\n", {"let c: A = Red"});
        CHECK_FALSE(only(text, "AZ-E0205").fix.has_value());
    }
    SUBCASE("Some, None, Ok and Error stay unqualified") {
        const std::string text = in_function("", {"let a: Option<Int64> = None",
                                                  "let b: Option<Int64> = Some(1)",
                                                  "let c: Result<Int64, Int64> = Ok(1)",
                                                  "let d: Result<Int64, Int64> = Error(1)"});
        CHECK(resolver_codes(text).empty());
    }
}

TEST_CASE("scope rules: visibility from declaration to the end of the block") {
    SUBCASE("a local is not visible before its declaration or in its own initializer") {
        CHECK(resolver_codes(in_function("", {"let a: Int64 = b", "let b: Int64 = 1"})) ==
              Codes{"AZ-E0201"});
        CHECK(resolver_codes(in_function("", {"let a: Int64 = a"})) == Codes{"AZ-E0201"});
    }
    SUBCASE("sibling blocks may reuse a name; the name ends with its block") {
        CHECK(resolver_codes(in_function("", {"if true {", "    let a: Int64 = 1", "} else {",
                                              "    let a: Int64 = 2", "}"}))
                  .empty());
        CHECK(resolver_codes(in_function("", {"if true {", "    let a: Int64 = 1", "}",
                                              "let b: Int64 = a"})) == Codes{"AZ-E0201"});
    }
    SUBCASE("a binder is visible inside its arm only") {
        const std::string two_arms = in_function(
            "", {"match x {", "    Ok(v) => print(v.to_string())", "    Error(v) => print(v.to_string())",
                 "}"},
            "x: Result<Int64, Int64>");
        CHECK(resolver_codes(two_arms).empty());
        const std::string leaked = in_function(
            "", {"match x {", "    Some(v) => print(\"a\")", "    None => print(v.to_string())", "}"},
            "x: Option<Int64>");
        CHECK(resolver_codes(leaked) == Codes{"AZ-E0201"});
    }
    SUBCASE("a for variable is visible in the loop body only") {
        CHECK(resolver_codes(in_function("", {"for item: Ref<Int64> in xs {",
                                              "    print(item.to_string())", "}"},
                                         "xs: Vector<Int64>"))
                  .empty());
        CHECK(resolver_codes(in_function("", {"for item: Ref<Int64> in xs {", "}",
                                              "print(item.to_string())"},
                                         "xs: Vector<Int64>")) == Codes{"AZ-E0201"});
    }
    SUBCASE("each test case body is its own scope") {
        const std::string head = "module Test\n\nfn f() -> Unit\neffects: none\n{\n}\n\ntest f {\n";
        const std::string same = head + "    case \"a\":\n        let s: String = \"x\"\n" +
                                 "        expect true\n    case \"b\":\n" +
                                 "        let s: String = \"y\"\n        expect true\n}\n";
        CHECK(resolver_codes(same).empty());
        const std::string leaked = head + "    case \"a\":\n        let s: String = \"x\"\n" +
                                   "        expect true\n    case \"b\":\n" +
                                   "        let t: String = s\n        expect true\n}\n";
        CHECK(resolver_codes(leaked) == Codes{"AZ-E0201"});
    }
    SUBCASE("items are visible in any order and contracts see the parameters") {
        const std::string text = lines({"module Test", "", "test g {", "    case \"a\":",
                                        "        expect g(a: 1)", "}", "", "fn f() -> Unit",
                                        "effects: none", "{", "    g(a: 1)", "}", "",
                                        "fn g(a: Int64) -> Bool", "requires: a > 0",
                                        "ensures: result", "effects: none", "{",
                                        "    return a > 0", "}"});
        CHECK(resolver_codes(text).empty());
    }
}

TEST_CASE("built-in methods are not values; built-in functions are") {
    const std::string text = in_function(
        "", {"let length: Int64 = text.length()", "let slice: String = text.slice(0, 1)",
             "let clone: String = text.clone()", "let to_string: String = length.to_string()"},
        "text: String");
    CHECK(resolver_codes(text).empty());
    CHECK(resolver_codes(in_function("", {"let sum: Option<Int64> = checked_add(1, 2)"})).empty());
}

TEST_CASE("ResolvedProgram maps every use to its declaration") {
    const std::string text = lines({
        "module Test",
        "",
        "struct Point { x: Int64 }",
        "",
        "enum Color { Red, Green(Int64) }",
        "",
        "fn g(a: Int64) -> Int64",
        "effects: none",
        "{",
        "    return a",
        "}",
        "",
        "fn f(p: Point, c: Color) -> Unit",
        "effects: io.stdout",
        "{",
        "    let n: Int64 = g(a: 1)",
        "    print(\"x\")",
        "    match c {",
        "        Color.Red => print(\"r\")",
        "        Color.Green(v) => print(v.to_string())",
        "    }",
        "}",
        "",
        "test g {",
        "    case \"a\":",
        "        expect g(a: 1) == 1",
        "}",
        "",
        "test missing {",
        "    case \"a\":",
        "        expect true",
        "}",
    });
    const Run result = run(text);
    REQUIRE(result.parse_diagnostics.empty());
    CHECK(result.diagnostics.empty());
    const azri::ResolvedProgram& program = result.program;
    CHECK(program.module_name == "Test");

    const ast::FnDecl& g = item_as<ast::FnDecl>(result, 2);
    const ast::FnDecl& f = item_as<ast::FnDecl>(result, 3);
    const ast::ExprPtr& returned = stmt_as<ast::ReturnStmt>(g.body.stmts[0]).value;
    const azri::ValueBinding* parameter_use = program.value(*returned);
    REQUIRE(parameter_use != nullptr);
    CHECK(parameter_use->kind == azri::ValueKind::local);
    const azri::Local* parameter = program.local(g.params[0]);
    REQUIRE(parameter != nullptr);
    CHECK(parameter == &program.locals[parameter_use->local]);
    CHECK(parameter->kind == azri::LocalKind::parameter);
    CHECK(parameter->type == &g.params[0].type);

    const ast::LetStmt& let = stmt_as<ast::LetStmt>(f.body.stmts[0]);
    const azri::ValueBinding* callee = program.value(*let.value);
    REQUIRE(callee != nullptr);
    CHECK(callee->kind == azri::ValueKind::function);
    CHECK(callee->function == &result.file.items[2]);
    const azri::Local* declared = program.local(let);
    REQUIRE(declared != nullptr);
    CHECK(declared->name == "n");
    CHECK(declared->kind == azri::LocalKind::let);
    CHECK(program.scopes[declared->scope].owner == &result.file.items[3]);

    const ast::ExprPtr& printed = stmt_as<ast::ExprStmt>(f.body.stmts[1]).expr;
    const azri::ValueBinding* builtin = program.value(*printed);
    REQUIRE(builtin != nullptr);
    CHECK(builtin->kind == azri::ValueKind::builtin_function);
    CHECK(builtin->name == "print");

    const ast::MatchStmt& match = stmt_as<ast::MatchStmt>(f.body.stmts[2]);
    REQUIRE(match.arms.size() == 2);
    const azri::VariantBinding* red = program.variant(match.arms[0].pattern);
    REQUIRE(red != nullptr);
    CHECK(red->enum_name == "Color");
    CHECK(red->name == "Red");
    CHECK(red->index == 0);
    CHECK_FALSE(red->has_payload);
    const azri::VariantBinding* green = program.variant(match.arms[1].pattern);
    REQUIRE(green != nullptr);
    CHECK(green->index == 1);
    CHECK(green->has_payload);
    CHECK(green->enum_item == &result.file.items[1]);
    REQUIRE(match.arms[1].pattern.binder.has_value());
    const azri::Local* binder = program.local(*match.arms[1].pattern.binder);
    REQUIRE(binder != nullptr);
    CHECK(binder->kind == azri::LocalKind::pattern_binder);
    CHECK(binder->name == "v");

    const azri::TypeBinding* point = program.type(f.params[0].type);
    REQUIRE(point != nullptr);
    CHECK(point->kind == azri::TypeKind::structure);
    CHECK(point->item == &result.file.items[0]);
    CHECK(program.field(*point, "x") != nullptr);
    CHECK(program.field(*point, "y") == nullptr);
    const azri::TypeBinding* int64 = program.type(g.return_type);
    REQUIRE(int64 != nullptr);
    CHECK(int64->kind == azri::TypeKind::builtin);
    CHECK(int64->item == nullptr);
    CHECK(program.unresolved_types.empty());

    CHECK(program.test_target(result.file.items[4]) == &result.file.items[2]);
    CHECK(program.test_target(result.file.items[5]) == nullptr);
    CHECK(program.functions.size() == 2);
}

TEST_CASE("the built-in enums resolve qualified; Option and Result do not") {
    CHECK(resolver_codes(in_function("", {"let a: ExitCode = ExitCode.Success",
                                          "let b: IoError = IoError.NotFound"}))
              .empty());
    only(in_function("", {"let a: ExitCode = ExitCode.Success2"}), "AZ-E0201");
    only(in_function("", {"let a: Option<Int64> = Option<Int64>.None"}), "AZ-E0201");
}

TEST_CASE("every diagnostic of several errors is reported exactly once") {
    const std::string text = in_function(
        unit_fn("g") + unit_fn("g"),
        {"let a: Int64 = missing", "let g: Int64 = 1", "let myValue: Int64 = 2"}, "a: Int64");
    CHECK(resolver_codes(text) ==
          Codes{"AZ-E0201", "AZ-E0202", "AZ-E0203", "AZ-E0203", "AZ-E0204"});
}

TEST_CASE("examples/calculator.azr resolves with zero diagnostics") {
    const std::string text = read_example("calculator.azr");
    REQUIRE_FALSE(text.empty());
    const Run result = run(text, "calculator.azr");
    CHECK(result.parse_diagnostics.empty());
    CHECK(result.diagnostics.empty());
    const azri::ResolvedProgram& program = result.program;
    CHECK(program.module_name == "Calculator");
    CHECK(program.functions.size() == 12);
    CHECK(program.unresolved_types.empty());
    CHECK(program.test_targets.size() == 1);
    // `let length: Int64 = text.length()` is legal: methods are not values.
    bool found_length = false;
    for (const azri::Local& local : program.locals) {
        if (local.name == "length" && local.kind == azri::LocalKind::let) {
            found_length = true;
        }
    }
    CHECK(found_length);
}
