#include <algorithm>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

#include <doctest.h>

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/lexer.hpp"
#include "azri/parser.hpp"
#include "azri/resolve.hpp"
#include "azri/source.hpp"
#include "azri/typecheck.hpp"

// Effects (reference §5.3), contracts (§5.4) and the statement rules of §5.2:
// typed `let`, `match`, `try`, return paths, discarded values and the `for`
// collection.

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

// `module Test`, `items`, then `fn f() -> result` with `effects` and `body`.
std::string in_function(const std::string& items, std::initializer_list<std::string_view> body,
                        std::string_view effects = "none", std::string_view result = "Unit") {
    std::string out = "module Test\n\n" + items + "fn f() -> ";
    out += result;
    out += "\neffects: ";
    out += effects;
    out += "\n{\n";
    for (const std::string_view line : body) {
        out += "    ";
        out += line;
        out += '\n';
    }
    out += "}\n";
    return out;
}

azri::Diagnostic only(const std::string& text, std::string_view code) {
    const Run result = run(text);
    CAPTURE(text);
    REQUIRE(result.earlier.empty());
    REQUIRE(codes_of(result.diagnostics) == Codes{std::string(code)});
    return result.diagnostics.front();
}

// Applies the fix and requires the pipeline to report nothing after it.
std::string fixed_clean(const std::string& text, const azri::Diagnostic& diagnostic) {
    REQUIRE(diagnostic.fix.has_value());
    const std::string out = azri::apply_fix(text, *diagnostic.fix);
    CAPTURE(out);
    CHECK(out != text);
    const Run result = run(out);
    CHECK(result.earlier.empty());
    CHECK(codes_of(result.diagnostics).empty());
    return out;
}

bool clean(const std::string& text) {
    const Run result = run(text);
    return result.earlier.empty() && result.diagnostics.empty();
}

const std::string color_items = "enum Color { Red, Green }\n\n";

const std::string error_items =
    "enum Inner { Bad }\n\nenum Outer { Wrap(Inner), Other }\n\n"
    "enum Twice { First(Inner), Second(Inner) }\n\n"
    "fn inner() -> Result<Int64, Inner>\neffects: none\n{\n    return Error(Inner.Bad)\n}\n\n"
    "fn one() -> Int64\neffects: none\n{\n    return 1\n}\n\n";

const std::string read_file = "let r: Result<String, IoError> = read_text_file(path: \"p\")";

}  // namespace

// ---------------------------------------------------------------------------
// §5.3 effects, §5.4 contracts.

TEST_CASE("AZ-E0102 missing effects clause; the fix inserts the computed set") {
    const std::string text = "module Test\n\nfn g() -> Unit\n{\n    print(text: \"x\")\n}\n";
    const azri::Diagnostic diagnostic = only(text, "AZ-E0102");
    CHECK(fixed_clean(text, diagnostic).find("-> Unit\neffects: io.stdout\n{") != std::string::npos);
    const std::string pure = "module Test\n\nfn g() -> Unit\n{\n}\n";
    CHECK(fixed_clean(pure, only(pure, "AZ-E0102")).find("effects: none\n{") != std::string::npos);
}

TEST_CASE("AZ-E0501 undeclared effect, with the reference §7.3 message, note and fix") {
    const std::string text = in_function("", {"print(text: \"x\")"});
    const azri::Diagnostic diagnostic = only(text, "AZ-E0501");
    CHECK(diagnostic.message == "undeclared effect io.stdout (print)");
    REQUIRE(diagnostic.notes.size() == 1);
    CHECK(diagnostic.notes.front().message == "effects declared here");
    REQUIRE(diagnostic.fix.has_value());
    CHECK(diagnostic.fix->title == "declare io.stdout");
    CHECK(fixed_clean(text, diagnostic).find("effects: io.stdout\n") != std::string::npos);
    // Through a user function, once per effect, added in canonical order.
    const std::string noisy =
        "fn noisy() -> Unit\neffects: io.stdout\n{\n    print(text: \"x\")\n}\n\n";
    const std::string calls = in_function(noisy, {"noisy()", "noisy()"}, "io.fs");
    const Run result = run(calls);
    REQUIRE(codes_of(result.diagnostics) == Codes{"AZ-E0501", "AZ-E0502"});
    // A test case may not use `process`.
    const std::string test =
        "module Test\n\nfn g() -> Bool\neffects: none\n{\n    return true\n}\n\n"
        "test g {\n    case \"a\":\n        let v: List<String> = args()\n        expect g()\n}\n";
    CHECK_FALSE(only(test, "AZ-E0501").fix.has_value());
    CHECK(clean("module Test\n\nfn g() -> Bool\neffects: none\n{\n    return true\n}\n\n"
                "test g {\n    case \"a\":\n        print(text: \"x\")\n        expect g()\n}\n"));
}

TEST_CASE("AZ-E0502 effect declared but not used; the fix removes it or writes none") {
    const std::string unused = in_function("", {}, "io.fs");
    CHECK(fixed_clean(unused, only(unused, "AZ-E0502")).find("effects: none\n") != std::string::npos);
    const std::string partly = in_function("", {"print(text: \"x\")"}, "io.stdout, io.fs");
    CHECK(fixed_clean(partly, only(partly, "AZ-E0502")).find("effects: io.stdout\n") !=
          std::string::npos);
}

TEST_CASE("AZ-E0503 unknown or duplicate effect, none combined, non-canonical order") {
    const std::string unknown = in_function("", {}, "io.net");
    fixed_clean(unknown, only(unknown, "AZ-E0503"));
    const std::string order = in_function("", {"print(text: \"x\")", read_file}, "io.fs, io.stdout");
    CHECK(fixed_clean(order, only(order, "AZ-E0503")).find("effects: io.stdout, io.fs\n") !=
          std::string::npos);
    const std::string twice = in_function("", {"print(text: \"x\")"}, "io.stdout, io.stdout");
    fixed_clean(twice, only(twice, "AZ-E0503"));
    const std::string combined = in_function("", {"print(text: \"x\")"}, "none, io.stdout");
    fixed_clean(combined, only(combined, "AZ-E0503"));
}

TEST_CASE("process.spawn (STD-3) is an effect of its own, after process in canonical order") {
    const std::string list = "let list: List<String> = List<String>.empty()";
    const std::string input = "let input: Bytes = Bytes.empty()";
    const std::string spawn = "let done: Result<ProcessResult, IoError> = "
                              "run_process(program: \"p\", args: list, input: input)";
    // `process` does not cover run_process, and is then unused.
    const Run only_process = run(in_function("", {list, input, spawn}, "process"));
    CHECK(codes_of(only_process.diagnostics) == Codes{"AZ-E0501", "AZ-E0502"});
    CHECK(clean(in_function("", {list, input, spawn}, "process.spawn")));
    const std::string undeclared = in_function("", {list, input, spawn});
    const azri::Diagnostic missing = only(undeclared, "AZ-E0501");
    CHECK(missing.message == "undeclared effect process.spawn (run_process)");
    CHECK(fixed_clean(undeclared, missing).find("effects: process.spawn\n") != std::string::npos);
    const std::string order = in_function(
        "", {list, input, spawn, "let v: List<String> = args()"}, "process.spawn, process");
    CHECK(fixed_clean(order, only(order, "AZ-E0503")).find("effects: process, process.spawn\n") !=
          std::string::npos);
    // A test case may use neither process nor process.spawn.
    const std::string test =
        "module Test\n\nfn g() -> Bool\neffects: none\n{\n    return true\n}\n\n"
        "test g {\n    case \"a\":\n        " + list + "\n        " + input + "\n        " + spawn +
        "\n        expect g()\n}\n";
    CHECK_FALSE(only(test, "AZ-E0501").fix.has_value());
}

TEST_CASE("AZ-E0504 contract calls a function that has effects") {
    const std::string noisy =
        "fn noisy() -> Bool\neffects: io.stdout\n{\n    print(text: \"x\")\n    return true\n}\n\n";
    only("module Test\n\n" + noisy + "fn g() -> Unit\nrequires: noisy()\neffects: none\n{\n}\n",
         "AZ-E0504");
    only("module Test\n\nfn g() -> Unit\nrequires: read_text_file(path: \"p\").is_ok()\n"
         "effects: none\n{\n}\n",
         "AZ-E0504");
    CHECK(clean("module Test\n\nfn g(a: String) -> Unit\nrequires: a.length() > 0\neffects: none\n{\n}\n"));
}

// ---------------------------------------------------------------------------
// §5.2 statements.

TEST_CASE("AZ-E0104 let without a type; the fix inserts the computed type") {
    const std::string text = in_function("", {"let a: Int64 = 1", "let b = a"});
    CHECK(fixed_clean(text, only(text, "AZ-E0104")).find("let b: Int64 = a") != std::string::npos);
    CHECK_FALSE(only(in_function("", {"let c = 5"}), "AZ-E0104").fix.has_value());
}

TEST_CASE("AZ-E0309 non-exhaustive match lists the missing variants") {
    const azri::Diagnostic colors = only(in_function(color_items, {"let c: Color = Color.Red", "match c {",
                                                                   "    Color.Red => {", "    }", "}"}),
                                         "AZ-E0309");
    CHECK(colors.message.find("Color.Green") != std::string::npos);
    const azri::Diagnostic option = only(in_function("", {"let o: Option<Int64> = None", "match o {",
                                                          "    Some(v) => {", "    }", "}"}),
                                         "AZ-E0309");
    CHECK(option.message.find("None") != std::string::npos);
}

TEST_CASE("AZ-E0310 duplicate match arm; the fix deletes the later arm") {
    const std::string text =
        in_function(color_items, {"let c: Color = Color.Red", "match c {", "    Color.Red => {", "    }",
                                  "    Color.Green => {", "    }", "    Color.Red => {", "    }", "}"});
    fixed_clean(text, only(text, "AZ-E0310"));
}

TEST_CASE("AZ-E0311 invalid pattern or scrutinee type") {
    only(in_function(color_items, {"let c: Color = Color.Red", "match c {", "    Color.Red(x) => {",
                                   "    }", "    Color.Green => {", "    }", "}"}),
         "AZ-E0311");
    only(in_function("", {"let o: Option<Int64> = None", "match o {", "    Some => {", "    }",
                          "    None => {", "    }", "}"}),
         "AZ-E0311");
    only(in_function("", {"let a: Int64 = 1", "match a {", "    Some(v) => {", "    }", "}"}),
         "AZ-E0311");
    CHECK(clean(in_function(color_items, {"let c: Color = Color.Red", "match ref c {",
                                          "    Color.Red => {", "    }", "    Color.Green => {",
                                          "    }", "}"})));
}

TEST_CASE("AZ-E0311 `match r` on a Ref or Mut enum: the fix inserts `ref `") {
    for (const char* handle : {"Ref", "Mut"}) {
        const std::string text = "module Test\n\n" + color_items + "fn f(r: " + handle +
                                 "<Color>) -> Unit\neffects: none\n{\n    match r {\n"
                                 "        Color.Red => {\n        }\n        Color.Green => {\n"
                                 "        }\n    }\n}\n";
        const azri::Diagnostic diagnostic = only(text, "AZ-E0311");
        CHECK(diagnostic.message.find("match ref r") != std::string::npos);
        const std::string fixed = fixed_clean(text, diagnostic);
        CHECK(fixed.find("match ref r {") != std::string::npos);
    }
    // Any other bad scrutinee type has no fix.
    const std::string other =
        "module Test\n\nfn f(n: Int32) -> Unit\neffects: none\n{\n    match n {\n"
        "        Some(v) => {\n        }\n    }\n}\n";
    CHECK_FALSE(only(other, "AZ-E0311").fix.has_value());
}

TEST_CASE("AZ-E0312 non-Unit function can finish without return") {
    only("module Test\n\nfn g() -> Int64\neffects: none\n{\n}\n", "AZ-E0312");
    only("module Test\n\nfn g(a: Bool) -> Int64\neffects: none\n{\n    if a {\n        return 1\n"
         "    }\n}\n",
         "AZ-E0312");
    CHECK(clean("module Test\n\nfn g() -> Int64\neffects: none\n{\n    panic(message: \"x\")\n}\n"));
    CHECK(clean("module Test\n\nfn g(a: Bool) -> Int64\neffects: none\n{\n    if a {\n"
                "        return 1\n    } else {\n        return 2\n    }\n}\n"));
}

TEST_CASE("AZ-E0313 unreachable statement; the fix deletes the unreachable statements") {
    const std::string text =
        in_function("", {"return", "panic(message: \"x\")", "panic(message: \"y\")"});
    const std::string out = fixed_clean(text, only(text, "AZ-E0313"));
    CHECK(out.find("panic") == std::string::npos);
}

TEST_CASE("AZ-E0314 non-Unit value discarded; the fix binds it to _") {
    const std::string items = "fn g() -> Int64\neffects: none\n{\n    return 1\n}\n\n";
    const std::string text = in_function(items, {"g()"});
    CHECK(fixed_clean(text, only(text, "AZ-E0314")).find("let _: Int64 = g()") != std::string::npos);
    CHECK_FALSE(only(in_function("", {"let s: String = \"a\"", "s"}), "AZ-E0314").fix.has_value());
}

TEST_CASE("AZ-E0315 try error type differs; the fix appends map_error when unique") {
    const std::string text =
        in_function(error_items, {"let v: Int64 = try inner()", "return Ok(v)"}, "none",
                    "Result<Int64, Outer>");
    CHECK(fixed_clean(text, only(text, "AZ-E0315"))
              .find("try inner().map_error(c: Outer.Wrap)") != std::string::npos);
    CHECK_FALSE(only(in_function(error_items, {"let v: Int64 = try inner()", "return Ok(v)"},
                                 "none", "Result<Int64, Twice>"),
                     "AZ-E0315")
                    .fix.has_value());
}

TEST_CASE("AZ-E0316 try operand is not a Result or Option, or the kind differs") {
    only(in_function(error_items, {"let v: Int64 = try one()", "return Ok(v)"}, "none",
                     "Result<Int64, Outer>"),
         "AZ-E0316");
    only(in_function(error_items, {"let o: Option<Int64> = None", "let v: Int64 = try o",
                                   "return Ok(v)"},
                     "none", "Result<Int64, Outer>"),
         "AZ-E0316");
    only(in_function(error_items, {"let v: Int64 = try inner()"}), "AZ-E0316");
    CHECK(clean(in_function(error_items, {"let o: Option<Int64> = None", "let v: Int64 = try o",
                                          "return Some(v)"},
                            "none", "Option<Int64>")));
}

TEST_CASE("AZ-E0321 for collection whose type is not a vector") {
    only(in_function("", {"let s: String = \"abc\"", "for c: Ref<Int64> in s {", "}"}), "AZ-E0321");
    // A loop variable other than `Ref<T>` is AZ-E0301 (§5.6).
    only(in_function("", {"let v: List<Int64> = List<Int64>.empty()", "for c: Int64 in v {", "}"}),
         "AZ-E0301");
    CHECK(clean(in_function("", {"let v: List<Int64> = List<Int64>.empty()",
                                 "for c: Ref<Int64> in v {", "}"})));
}
