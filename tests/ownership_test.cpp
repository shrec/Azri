#include <algorithm>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <doctest.h>

#include "azri/ast.hpp"
#include "azri/cli.hpp"
#include "azri/diag.hpp"
#include "azri/lexer.hpp"
#include "azri/ownership.hpp"
#include "azri/parser.hpp"
#include "azri/resolve.hpp"
#include "azri/source.hpp"
#include "azri/typecheck.hpp"

// The ownership and reference checker (reference §5.5, §5.6): one case per
// code, the reference's example programs, the loop fixed point and
// examples/calculator.azr.

namespace {

namespace ast = azri::ast;

using Codes = std::vector<std::string>;

// One pass over `text`: lex, parse, resolve, type-check, then the ownership
// stage. `earlier` holds the error diagnostics of the earlier stages,
// `diagnostics` those of the ownership stage. The programs point into `file`.
struct Run {
    ast::File file;
    azri::ResolvedProgram program;
    azri::TypedProgram typed;
    std::vector<azri::Diagnostic> earlier;
    std::vector<azri::Diagnostic> diagnostics;
};

Run run(const std::string& text, const std::string& path = "test.azr") {
    const azri::SourceFile source(path, text);
    azri::DiagnosticSink early;
    const std::vector<azri::Token> tokens = azri::lex(source, early);
    Run result;
    result.file = azri::parse(source, tokens, early);
    result.program = azri::resolve(source, result.file, early);
    result.typed = azri::check_types(source, result.file, result.program, early);
    for (const azri::Diagnostic& diagnostic : early.all()) {
        if (diagnostic.severity == azri::Severity::error) {
            result.earlier.push_back(diagnostic);
        }
    }
    azri::DiagnosticSink sink;
    azri::check_ownership(source, result.file, result.program, result.typed, sink);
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

// `module Test`, `items`, then `fn f(params) -> Unit` with `body`.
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

// Requires a clean front end and exactly one ownership diagnostic, `code`.
azri::Diagnostic only(const std::string& text, std::string_view code) {
    const Run result = run(text);
    CAPTURE(text);
    REQUIRE(codes_of(result.earlier).empty());
    REQUIRE(codes_of(result.diagnostics) == Codes{std::string(code)});
    return result.diagnostics.front();
}

void clean(const std::string& text) {
    const Run result = run(text);
    CAPTURE(text);
    CHECK(codes_of(result.earlier).empty());
    CHECK(codes_of(result.diagnostics).empty());
}

// Applies the fix and requires every stage to report nothing afterwards.
std::string fixed_clean(const std::string& text, const azri::Diagnostic& diagnostic) {
    REQUIRE(diagnostic.fix.has_value());
    const std::string fixed = azri::apply_fix(text, *diagnostic.fix);
    CAPTURE(fixed);
    CHECK(fixed != text);
    clean(fixed);
    return fixed;
}

std::string read_example(const char* name) {
    std::ifstream in(std::string(AZRI_SOURCE_DIR "/examples/") + name, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

const std::string take_fn = "fn take(s: String) -> Unit\neffects: none\n{\n}\n\n";
const std::string grow_fn =
    "fn grow(v: Mut<List<Int64>>) -> Unit\neffects: none\n{\n    v.add(item: 1)\n}\n\n";
const std::string counter = "struct Counter { count: Int64 }\n\n";

}  // namespace

TEST_CASE("AZ-E0601 use after move; a note shows the move") {
    const std::string text =
        in_function(take_fn, {"let s: String = \"a\"", "take(s: move s)", "take(s: move s)"});
    const azri::Diagnostic diagnostic = only(text, "AZ-E0601");
    CHECK(diagnostic.message == "use after move");
    CHECK_FALSE(diagnostic.fix.has_value());
    REQUIRE(diagnostic.notes.size() == 1);
    CHECK(diagnostic.notes.front().message == "moved here");
    // A move on one path leaves the variable maybe moved after the join.
    only(in_function(take_fn,
                     {"let s: String = \"a\"", "if c {", "    take(s: move s)", "}",
                      "let n: Int64 = s.length()"},
                     "c: Bool"),
         "AZ-E0601");
    // Assigning a `let mut` variable re-initializes it.
    clean(in_function(take_fn, {"let mut s: String = \"a\"", "take(s: move s)", "s = \"b\"",
                                "take(s: move s)"}));
    // Moves on both paths are fine while nothing reads the variable after them.
    clean(in_function(take_fn,
                      {"let s: String = \"a\"", "if c {", "    take(s: move s)", "} else {",
                       "    take(s: move s)", "}"},
                      "c: Bool"));
}

TEST_CASE("AZ-E0602 non-copy place used by value: the move, clone and mut fixes") {
    const std::string moved = in_function("", {"let s: String = \"a\"", "let t: String = s"});
    const std::string with_move = fixed_clean(moved, only(moved, "AZ-E0602"));
    CHECK(with_move.find("let t: String = move s\n") != std::string::npos);
    // `move` would make the later read a use after move: `.clone()` instead.
    const std::string read_later = in_function(
        "", {"let s: String = \"a\"", "let t: String = s", "let n: Int64 = s.length()"});
    const std::string with_clone = fixed_clean(read_later, only(read_later, "AZ-E0602"));
    CHECK(with_clone.find("let t: String = s.clone()\n") != std::string::npos);
    // A bare `Mut` is reborrowed.
    const std::string bare = in_function(grow_fn, {"grow(v: v)"}, "v: Mut<List<Int64>>");
    const std::string with_mut = fixed_clean(bare, only(bare, "AZ-E0602"));
    CHECK(with_mut.find("grow(v: mut v)") != std::string::npos);
}

TEST_CASE("AZ-E0602 the match scrutinee and a consuming receiver") {
    const std::string scrutinee = in_function(
        "", {"let o: Option<String> = None", "match o {", "    Some(_) => return",
             "    None => return", "}"});
    const std::string matched = fixed_clean(scrutinee, only(scrutinee, "AZ-E0602"));
    CHECK(matched.find("match move o {") != std::string::npos);
    const std::string receiver = in_function(
        "", {"let o: Option<String> = None", "let e: Int64 = 1",
             "let r: Result<String, Int64> = o.ok_or(e: e)"});
    const std::string consumed = fixed_clean(receiver, only(receiver, "AZ-E0602"));
    CHECK(consumed.find("(move o).ok_or(e: e)") != std::string::npos);
}

TEST_CASE("AZ-E0603 invalid move operand; for a copy type the fix deletes `move `") {
    const std::string copy = in_function("", {"let n: Int64 = 1", "let m: Int64 = move n"});
    const std::string fixed = fixed_clean(copy, only(copy, "AZ-E0603"));
    CHECK(fixed.find("let m: Int64 = n\n") != std::string::npos);
    // `Ref` is copy too.
    const std::string reference =
        in_function("", {"let t: Ref<String> = move r"}, "r: Ref<String>");
    fixed_clean(reference, only(reference, "AZ-E0603"));
    // A field is not a whole local; a non-copy type has no fix.
    const std::string field =
        in_function("struct Person { name: String }\n\n" + take_fn,
                    {"let p: Person = Person { name: \"a\" }", "take(s: move p.name)"});
    CHECK_FALSE(only(field, "AZ-E0603").fix.has_value());
    // A `Mut` variable is never moved.
    const std::string bare = in_function(grow_fn, {"grow(v: move v)"}, "v: Mut<List<Int64>>");
    CHECK_FALSE(only(bare, "AZ-E0603").fix.has_value());
}

TEST_CASE("AZ-E0603 and the loop fixed point: a move in a loop needs a variable of that body") {
    const std::string outer = in_function(
        take_fn, {"let s: String = \"a\"", "while c {", "    take(s: move s)", "}"}, "c: Bool");
    CHECK_FALSE(only(outer, "AZ-E0603").fix.has_value());
    // A `let` inside the loop is a fresh variable on every iteration.
    clean(in_function(take_fn, {"let mut i: Int64 = 0", "while i < 3 {",
                                "    let s: String = \"a\"", "    take(s: move s)",
                                "    i = i + 1", "}"}));
    // A mark set before the loop reaches the uses inside it.
    only(in_function(take_fn,
                     {"let s: String = \"a\"", "take(s: move s)", "while c {",
                      "    let n: Int64 = s.length()", "}"},
                     "c: Bool"),
         "AZ-E0601");
    // A conditional move inside the body joins before the later read.
    only(in_function(take_fn, {"let mut i: Int64 = 0", "while i < 3 {",
                               "    let s: String = \"a\"", "    if i == 1 {",
                               "        take(s: move s)", "    }",
                               "    let n: Int64 = s.length()", "    i = i + 1", "}"}),
         "AZ-E0601");
}

TEST_CASE("AZ-E0604 write to an immutable place; the fix inserts `mut ` in the root's let") {
    const std::string push =
        in_function("", {"let v: List<Int64> = List<Int64>.empty()", "v.add(item: 1)"});
    CHECK(fixed_clean(push, only(push, "AZ-E0604")).find("let mut v: ") != std::string::npos);
    const std::string assign = in_function("", {"let x: Int64 = 1", "x = 2"});
    fixed_clean(assign, only(assign, "AZ-E0604"));
    // An `Own<T>` is mutable only when held in a `let mut`.
    const std::string own = in_function(
        counter, {"let c: Own<Counter> = Own<Counter>.create(count: 0)", "c.count = 1"});
    fixed_clean(own, only(own, "AZ-E0604"));
    // By-value parameters are immutable and have no `let` to fix.
    CHECK_FALSE(only(in_function("", {"x = 2"}, "x: Int64"), "AZ-E0604").fix.has_value());
}

TEST_CASE("AZ-E0605 write through Ref or Shared") {
    const std::string push = in_function("", {"v.add(item: 1)"}, "v: Ref<List<Int64>>");
    CHECK_FALSE(only(push, "AZ-E0605").fix.has_value());
    only(in_function(grow_fn, {"grow(v: mut v)"}, "v: Ref<List<Int64>>"), "AZ-E0605");
    only(in_function(counter,
                     {"let mut s: Shared<Counter> = Shared<Counter>.create(count: 0)",
                      "s.count = 1"}),
         "AZ-E0605");
}

TEST_CASE("AZ-E0606 Ref or Mut in a forbidden position") {
    only(in_function("struct Holder { item: Ref<Int64> }\n\n", {}), "AZ-E0606");
    only("module Test\n\nfn pick(x: Ref<Int64>) -> Ref<Int64>\neffects: none\n{\n    return x\n}\n",
         "AZ-E0606");
    only(in_function("", {"let o: Option<Ref<Int64>> = None"}), "AZ-E0606");
    CHECK_FALSE(only(in_function("", {}, "r: Ref<Ref<Int64>>"), "AZ-E0606").fix.has_value());
    // Parameter and `let` types are allowed positions; reborrowing a `Mut`.
    clean(in_function("", {"let c: Ref<Int64> = a", "let d: Mut<Int64> = mut b"},
                      "a: Ref<Int64>, b: Mut<Int64>"));
}

TEST_CASE("AZ-E0607 locked variable changed while a Ref from it is live") {
    // The §5.6 example as written. Moving the add after `return` would make it
    // unreachable (a new error), so no fix is offered.
    const std::string example =
        "module Test\n\nfn first_then_add(values: Mut<List<Int32>>, extra: Int32) -> Int32\n"
        "requires: values.length() > 0\neffects: none\n{\n"
        "    let first: Ref<Int32> = ref values[0]\n"
        "    values.add(item: extra) // AZ-E0607: `values` is locked while `first` is live\n"
        "    return first.value\n}\n";
    CHECK_FALSE(only(example, "AZ-E0607").fix.has_value());
    // A `for` holds a `Ref` to its collection for the whole loop.
    only(in_function("", {"let mut v: List<Int64> = List<Int64>.empty()",
                          "for x: Ref<Int64> in v {", "    v.add(item: 1)", "}"}),
         "AZ-E0607");
    // The fix moves the statement after the reference's last use.
    const std::string movable = in_function(
        "", {"let mut v: List<Int64> = List<Int64>.empty()", "v.add(item: 1)",
             "let first: Ref<Int64> = ref v[0]", "v.add(item: 2)", "let n: Int64 = first.value"});
    const std::string fixed = fixed_clean(movable, only(movable, "AZ-E0607"));
    CHECK(fixed.find("let n: Int64 = first.value\n    v.add(item: 2)\n}") != std::string::npos);
}

TEST_CASE("AZ-E0608 variable used while a Mut from it is live") {
    const std::string movable = in_function(
        "", {"let mut v: List<Int64> = List<Int64>.empty()",
             "let m: Mut<List<Int64>> = mut v", "let n: Int64 = v.length()", "m.add(item: 1)"});
    const std::string fixed = fixed_clean(movable, only(movable, "AZ-E0608"));
    CHECK(fixed.find("m.add(item: 1)\n    let n: Int64 = v.length()\n}") != std::string::npos);
    // An unbound `Mut` argument lives until its call returns, so a later use in
    // the same statement is fine (no call result holds a reference, AZ-E0606).
    const std::string count =
        "fn count(v: Mut<List<Int64>>) -> Int64\neffects: none\n{\n    return v.length()\n}\n\n";
    clean(in_function(count, {"let mut v: List<Int64> = List<Int64>.empty()",
                              "let n: Int64 = count(v: mut v) + v.length()"}));
}

TEST_CASE("AZ-E0609 mut x together with another use of x in one call") {
    const auto at = [](const std::string& text, azri::Span span) {
        return text.substr(span.start, span.end - span.start);
    };
    const std::string pair =
        "fn pair(a: Mut<List<Int64>>, b: Ref<List<Int64>>) -> Unit\neffects: none\n{\n}\n\n";
    const std::string text = in_function(
        pair, {"let mut v: List<Int64> = List<Int64>.empty()", "pair(a: mut v, b: ref v)"});
    const azri::Diagnostic found = only(text, "AZ-E0609");
    CHECK_FALSE(found.fix.has_value());
    CHECK(found.message == "`mut v` together with another use of `v` in one call");
    REQUIRE(found.notes.size() == 1);
    CHECK(at(text, found.notes[0].span) == "mut v");
    // A by-reference read-only argument (written `ref`, §4.2), a mutating
    // receiver beside a nested `mut`, and a move of the root stay AZ-E0609; the
    // message names the real root and the note marks its `mut`.
    const std::string state =
        "struct State { toks: List<Int64>, name: String }\n\n"
        "fn g(a: Mut<State>, b: Ref<String>) -> Unit\neffects: none\n{\n}\n\n"
        "fn grow(c: Mut<List<Int64>>) -> Int64\neffects: none\n{\n    return 0\n}\n\n"
        "fn take(a: Mut<List<Int64>>, b: List<Int64>) -> Unit\neffects: none\n{\n}\n\n";
    const std::string by_ref = in_function(state, {"g(a: mut st, b: ref st.name)"}, "st: Mut<State>");
    const azri::Diagnostic named = only(by_ref, "AZ-E0609");
    CHECK(named.message == "`mut st` together with another use of `st` in one call");
    CHECK(at(by_ref, named.span) == "st");
    REQUIRE(named.notes.size() == 1);
    CHECK(at(by_ref, named.notes[0].span) == "mut st");
    const std::string receiver =
        in_function(state, {"st.toks.add(item: grow(c: mut st.toks))"}, "st: Mut<State>");
    const azri::Diagnostic mutating = only(receiver, "AZ-E0609");
    REQUIRE(mutating.notes.size() == 1);
    CHECK(at(receiver, mutating.notes[0].span) == "st.toks");
    only(in_function(state, {"let mut v: List<Int64> = List<Int64>.empty()",
                             "take(a: mut v, b: move v)"}),
         "AZ-E0609");
    // Value reads (§5.6 (a), (b)) beside a `mut` of the same root are clean.
    clean(in_function("", {"let mut v: List<Int64> = List<Int64>.empty()",
                           "v.add(item: v.length())", "v.add(item: v[0])"}));
    clean(in_function("", {"let mut w: List<String> = List<String>.empty()",
                           "w.add(item: w[0].clone())"}));
    const std::string lexer =
        "struct Token { t: Int64, line: Int64 }\n\n"
        "struct Mark { line: Int64, col: Int64, done: Bool }\n\n"
        "struct Lexer { toks: List<Token>, marks: List<Mark>, lineno: Int64, col: Int64, "
        "done: Bool }\n\n";
    clean(in_function(lexer,
                      {"st.toks.add(item: Token { t: t, line: st.lineno })",
                       "st.marks.add(item: Mark { line: st.lineno + 1, col: st.col, done: st.done })"},
                      "st: Mut<Lexer>, t: Int64"));
}

TEST_CASE("AZ-E0610 Ref or Mut variable rebound or declared let mut") {
    const std::string declared = in_function("", {"let x: Int64 = 1", "let mut r: Ref<Int64> = ref x"});
    const std::string fixed = fixed_clean(declared, only(declared, "AZ-E0610"));
    CHECK(fixed.find("let r: Ref<Int64> = ref x\n") != std::string::npos);
    const std::string rebound = in_function("", {"r = s"}, "r: Ref<Int64>, s: Ref<Int64>");
    CHECK_FALSE(only(rebound, "AZ-E0610").fix.has_value());
}

TEST_CASE("AZ-E0611 belongs to the parser; the ownership stage never repeats it") {
    const Run result = run(in_function("fn make() -> Int64\neffects: none\n{\n    return 1\n}\n\n",
                                       {"let r: Ref<Int64> = ref make()"}));
    const Codes earlier = codes_of(result.earlier);
    CHECK(std::find(earlier.begin(), earlier.end(), "AZ-E0611") != earlier.end());
    CHECK(codes_of(result.diagnostics).empty());
}

TEST_CASE("AZ-E0612 redundant ref on a Ref variable; the fix deletes `ref `") {
    const std::string text =
        in_function("fn show(s: Ref<String>) -> Unit\neffects: none\n{\n}\n\n", {"show(s: ref r)"},
                    "r: Ref<String>");
    const std::string fixed = fixed_clean(text, only(text, "AZ-E0612"));
    CHECK(fixed.find("show(s: r)\n") != std::string::npos);
}

namespace {

const std::string op_items = "struct Op { name: String }\n\n"
                             "fn take_op(op: Op) -> Unit\neffects: none\n{\n}\n\n"
                             "fn view(op: Ref<Op>) -> Unit\neffects: none\n{\n}\n\n"
                             "fn take_n(n: Int64) -> Unit\neffects: none\n{\n}\n\n";

}  // namespace

TEST_CASE("an owned match binder is movable like a `let` local") {
    clean(in_function(op_items,
                      {"match move o {", "    Some(op) => {", "        take_op(op: move op)", "    }",
                       "    None => {", "    }", "}"},
                      "o: Option<Op>"));
    // A binder of a match inside a loop body is declared in that body.
    clean(in_function(op_items, {"let mut i: Int64 = 0", "while i < 3 {",
                                 "    let o: Option<Op> = Some(Op { name: \"a\" })",
                                 "    match move o {", "        Some(op) => {",
                                 "            take_op(op: move op)", "        }", "        None => {",
                                 "        }", "    }", "    i = i + 1", "}"}));
    // A bare use of the binder is AZ-E0602, whose fix is now `move `.
    const std::string bare = in_function(op_items,
                                         {"match move o {", "    Some(op) => {",
                                          "        take_op(op: op)", "    }", "    None => {",
                                          "    }", "}"},
                                         "o: Option<Op>");
    const std::string fixed = fixed_clean(bare, only(bare, "AZ-E0602"));
    CHECK(fixed.find("take_op(op: move op)") != std::string::npos);
}

TEST_CASE("AZ-E0601 a second use of a moved match binder") {
    only(in_function(op_items,
                     {"match move o {", "    Some(op) => {", "        take_op(op: move op)",
                      "        take_op(op: move op)", "    }", "    None => {", "    }", "}"},
                     "o: Option<Op>"),
         "AZ-E0601");
}

TEST_CASE("`return` of an owned match binder moves it implicitly") {
    clean("module Test\n\nstruct Op { name: String }\n\n"
          "fn f(o: Option<Op>, d: Op) -> Op\neffects: none\n{\n"
          "    match move o {\n        Some(op) => {\n            return op\n        }\n"
          "        None => {\n            return d\n        }\n    }\n}\n");
}

TEST_CASE("AZ-E0603 stays for match ref binders (no fix) and copy binders (delete fix)") {
    const std::string by_ref = in_function(
        op_items,
        {"match ref o {", "    Some(op) => {", "        view(op: move op)", "    }", "    None => {",
         "    }", "}"},
        "o: Option<Op>");
    CHECK_FALSE(only(by_ref, "AZ-E0603").fix.has_value());
    const std::string copy = in_function(
        op_items,
        {"match o {", "    Some(n) => {", "        take_n(n: move n)", "    }", "    None => {",
         "    }", "}"},
        "o: Option<Int64>");
    const std::string fixed = fixed_clean(copy, only(copy, "AZ-E0603"));
    CHECK(fixed.find("take_n(n: n)") != std::string::npos);
}

TEST_CASE("`match ref r` on a Ref variable is no AZ-E0612; AZ-E0612 stays elsewhere") {
    const std::string items = "enum Color { Red, Green }\n\n";
    clean(in_function(items,
                      {"match ref r {", "    Color.Red => {", "    }", "    Color.Green => {", "    }",
                       "}"},
                      "r: Ref<Color>"));
    only(in_function(items, {"let s: Ref<Color> = ref r"}, "r: Ref<Color>"), "AZ-E0612");
}

TEST_CASE("the §5.5 example gives exactly the codes the reference states") {
    const std::string items =
        "module Test\n\nstruct Image {}\n\nstruct ImageProcessor { image: Own<Image> }\n\n";
    const std::string head =
        "fn make_processor() -> Own<ImageProcessor>\neffects: none\n{\n"
        "    let image: Own<Image> = Own<Image>.create()\n"
        "    let processor: Own<ImageProcessor> = Own<ImageProcessor>.create(image: move image)\n";
    clean(items + head + "    return processor\n}\n");
    // "any use of `image` here is AZ-E0601"
    only(items + head + "    let again: Own<Image> = move image\n    return processor\n}\n",
         "AZ-E0601");
}

TEST_CASE("examples/calculator.azr passes every stage through ownership with zero diagnostics") {
    const std::string text = read_example("calculator.azr");
    REQUIRE_FALSE(text.empty());
    const Run result = run(text, "calculator.azr");
    CHECK(codes_of(result.earlier).empty());
    CHECK(codes_of(result.diagnostics).empty());
}

TEST_CASE("a tree with type errors is checked without a crash or a second report") {
    const Run result = run(in_function(
        take_fn, {"let s: Missing = 5", "let t: Missing = s", "take(s: move q)"}));
    CHECK_FALSE(result.earlier.empty());
    CHECK(codes_of(result.diagnostics).empty());
}

TEST_CASE("AZ-E0607 while a copy of the Ref is live: derived references keep the lock") {
    const std::string copied = in_function(
        "", {"let mut x: Int64 = 1", "let r: Ref<Int64> = ref x", "let s: Ref<Int64> = r",
             "x = 5", "let n: Int64 = s.value"});
    const std::string fixed = fixed_clean(copied, only(copied, "AZ-E0607"));
    CHECK(fixed.find("let n: Int64 = s.value\n    x = 5\n}") != std::string::npos);
    // The copy's last use before the change: nothing is live there.
    clean(in_function("", {"let mut x: Int64 = 1", "let r: Ref<Int64> = ref x",
                           "let s: Ref<Int64> = r", "let n: Int64 = s.value", "x = 5"}));
}

TEST_CASE("AZ-E0607 and AZ-E0608 through a reborrow: the lock lasts while a derived Ref is live") {
    const std::string params = "p: Mut<List<Int64>>";
    only(in_function("", {"let q: Mut<List<Int64>> = mut p", "let first: Ref<Int64> = ref q[0]",
                          "q.add(item: 1)", "let n: Int64 = first.value"},
                     params),
         "AZ-E0607");
    clean(in_function("", {"let q: Mut<List<Int64>> = mut p", "let first: Ref<Int64> = ref q[0]",
                           "let n: Int64 = first.value", "q.add(item: 1)"},
                      params));
    // `first` reaches `p` through `q`, so the `Mut` on `p` is live until its use.
    only(in_function("", {"let q: Mut<List<Int64>> = mut p", "let first: Ref<Int64> = ref q[0]",
                          "let m: Int64 = p.length()", "let n: Int64 = first.value"},
                     params),
         "AZ-E0608");
    clean(in_function("", {"let q: Mut<List<Int64>> = mut p", "let first: Ref<Int64> = ref q[0]",
                           "let n: Int64 = first.value", "let m: Int64 = p.length()"},
                      params));
}

TEST_CASE("uses of a derived reference only extend the range; they are never uses of the root") {
    const std::string bump = "fn bump(v: Mut<Int64>) -> Unit\neffects: none\n{\n}\n\n";
    clean(in_function(bump,
                      {"let q: Mut<Int64> = mut p", "let w: Mut<Int64> = mut q", "bump(v: mut w)",
                       "bump(v: mut q)", "bump(v: mut q)", "bump(v: mut p)"},
                      "p: Mut<Int64>"));
}

TEST_CASE("a `let` reference forming a whole match arm lives to the end of that arm") {
    // The parser never yields a `let` arm, so the parsed `let` is moved out of
    // its block arm into a single-statement arm; every node keeps its address,
    // and with it its resolver and type-checker entries.
    const std::string text = in_function(
        "", {"let mut x: Int64 = 1", "let o: Option<Int64> = None", "match o {",
             "    Some(_) => {", "        let r: Ref<Int64> = ref x", "    }", "    None => {",
             "        let y: Int64 = 3", "        x = 2", "        let z: Int64 = y", "    }", "}",
             "x = 3"});
    Run result = run(text);
    REQUIRE(codes_of(result.earlier).empty());
    REQUIRE(codes_of(result.diagnostics).empty());
    ast::FnDecl& function = std::get<ast::FnDecl>(result.file.items.front().node);
    std::vector<ast::StmtPtr>& body = function.body.stmts;
    REQUIRE(body.size() == 4);
    auto& match = std::get<ast::MatchStmt>(body[2]->node);
    REQUIRE(match.arms.size() == 2);
    ast::Block& arm = std::get<ast::Block>(match.arms.front().body);
    REQUIRE(arm.stmts.size() == 1);
    ast::StmtPtr single = std::move(arm.stmts.front());
    REQUIRE(std::holds_alternative<ast::LetStmt>(single->node));
    match.arms.front().body = std::move(single);
    const azri::SourceFile source("test.azr", text);
    azri::DiagnosticSink sink;
    azri::check_ownership(source, result.file, result.program, result.typed, sink);
    CHECK(codes_of(sink.all()).empty());
}

namespace {

// Like `in_function` with no parameters, but declaring the effects `effects`.
std::string with_effects(const std::string& items, std::string_view effects,
                         std::initializer_list<std::string_view> body) {
    std::string out = "module Test\n\n" + items + "fn f() -> Unit\neffects: ";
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

}  // namespace

TEST_CASE("a String argument a built-in only reads is no consuming position (§5.5)") {
    clean(with_effects("", "io.stdout, io.stderr",
                       {"let s: String = \"a\"", "print(text: s)", "print_error(text: s)",
                        "print(text: s)", "let n: Int64 = s.length()"}));
    clean(in_function("", {"let a: String = \"a\"", "let b: String = \"b\"",
                           "let c: String = a.concat(other: b)", "let n: Int64 = b.length()",
                           "let d: String = a.concat(other: b)"}));
    clean(with_effects("", "io.fs",
                       {"let p: String = \"p\"", "let t: String = \"t\"",
                        "let w: Result<Unit, IoError> = write_text_file(path: p, text: t)",
                        "let r: Result<String, IoError> = read_text_file(path: p)",
                        "let n: Int64 = p.length() + t.length()"}));
    clean(in_function("", {"let s: String = \"a\"", "panic(message: s)"}));
    // A field place and an index place.
    clean(with_effects("struct Item { name: String }\n\n", "io.stdout",
                       {"let item: Item = Item { name: \"a\" }", "print(text: item.name)",
                        "print(text: item.name)"}));
    clean(with_effects("", "io.stdout",
                       {"let mut v: List<String> = List<String>.empty()", "v.add(item: \"a\")",
                        "print(text: v[0])", "print(text: v[0])"}));
    // Every String argument of the text operations, and `join` on a plain `let`.
    clean(in_function(
        "", {"let s: String = \"a,b\"", "let c: String = \",\"",
             "let parts: List<String> = s.split(separator: c)",
             "let j: String = parts.join(separator: c)", "let n: Int64 = parts.length()",
             "let has: Bool = s.contains(part: c)", "let starts: Bool = s.starts_with(prefix: c)",
             "let ends: Bool = s.ends_with(suffix: c)",
             "let found: Option<Int64> = s.find(part: c)", "let cut: String = s.trim()",
             "let m: Int64 = s.length() + j.length()"}));
    // `move x` and `x.clone()` stay legal there; a moved place is still moved.
    clean(with_effects("", "io.stdout",
                       {"let s: String = \"a\"", "print(text: s.clone())", "print(text: s)",
                        "print(text: move s)"}));
    only(with_effects("", "io.stdout",
                      {"let s: String = \"a\"", "print(text: move s)", "print(text: s)"}),
         "AZ-E0601");
}

TEST_CASE("arguments a built-in keeps still need move or clone (§5.5)") {
    const std::string push = in_function(
        "", {"let mut v: List<String> = List<String>.empty()", "let s: String = \"a\"",
             "v.add(item: s)", "let n: Int64 = s.length()"});
    only(push, "AZ-E0602");
    only(in_function("", {"let mut v: List<String> = List<String>.empty()",
                          "let s: String = \"a\"", "v.add(item: move s)",
                          "let n: Int64 = s.length()"}),
         "AZ-E0601");
    only(in_function("", {"let s: String = \"a\"", "let o: Option<String> = Some(s)"}),
         "AZ-E0602");
    only(in_function("", {"let s: String = \"a\"", "let r: Result<String, Int64> = Ok(s)"}),
         "AZ-E0602");
    only(in_function("", {"let s: String = \"a\"", "let r: Result<Int64, String> = Error(s)"}),
         "AZ-E0602");
    only(in_function("struct Op { name: String }\n\n",
                     {"let s: String = \"a\"", "let o: Op = Op { name: s }"}),
         "AZ-E0602");
    only(in_function("", {"let o: Option<Int64> = None", "let s: String = \"a\"",
                          "let r: Result<Int64, String> = o.ok_or(e: s)"}),
         "AZ-E0602");
    only(in_function(take_fn, {"let s: String = \"a\"", "take(s: s)"}), "AZ-E0602");
    clean(in_function("", {"let mut v: List<String> = List<String>.empty()",
                           "let s: String = \"a\"", "v.add(item: s.clone())",
                           "v.add(item: move s)"}));
}

TEST_CASE("a read-only built-in argument is a read for the lock and one-call rules") {
    const std::string use_fn = "fn use_it(m: Mut<String>) -> Unit\neffects: none\n{\n}\n\n";
    only(with_effects(use_fn, "io.stdout",
                      {"let mut s: String = \"a\"", "let m: Mut<String> = mut s",
                       "print(text: s)", "use_it(m: mut m)"}),
         "AZ-E0608");
    // A live `Ref` forbids changes only, so reading the String is fine.
    clean(with_effects("", "io.stdout",
                       {"let s: String = \"a\"", "let r: Ref<String> = ref s", "print(text: s)",
                        "let n: Int64 = r.length()"}));
    // `join` returns its String before `add` runs (§5.6 (b)).
    clean(in_function("", {"let mut v: List<String> = List<String>.empty()",
                           "let c: String = \",\"", "v.add(item: v.join(separator: c))"}));
}

namespace {

// `fn signature` with `effects: none` and `body`, one line or none.
std::string fn_item(std::string_view signature, std::string_view body = "") {
    std::string out = "fn ";
    out += signature;
    out += "\neffects: none\n{\n";
    if (!body.empty()) {
        out += "    ";
        out += body;
        out += '\n';
    }
    out += "}\n\n";
    return out;
}

const std::string box_struct = "struct Box { count: Int64 }\n\n";

}  // namespace

TEST_CASE("an unbound reference in a condition lives until its call returns (§5.6)") {
    const std::string box = box_struct + fn_item("peek(box: Ref<Box>) -> Bool", "return true") +
                            fn_item("bump(box: Mut<Box>) -> Int64", "return 1");
    clean(in_function(box, {"let mut b: Box = Box { count: 1 }", "let mut total: Int64 = 0",
                            "if peek(box: ref b) {", "    total = total + bump(box: mut b)", "}"}));
    clean(in_function(box,
                      {"let mut total: Int64 = 0", "while total < 3 {",
                       "    if peek(box: ref b) {", "        total = total + bump(box: mut b)",
                       "    }", "}"},
                      "b: Mut<Box>"));
    clean(in_function(box,
                      {"let mut total: Int64 = 0", "while peek(box: ref b) {",
                       "    total = total + bump(box: mut b)", "}"},
                      "b: Mut<Box>"));
    const std::string at = box_struct +
                           fn_item("peek(box: Ref<Box>, at: Int64) -> Bool", "return true") +
                           fn_item("bump(box: Mut<Box>) -> Unit");
    clean(in_function(at, {"let mut b: Box = Box { count: 1 }", "let mut i: Int64 = 0",
                           "while i < 4 {", "    if (i != 2) && peek(box: ref b, at: i) {",
                           "        bump(box: mut b)", "    }", "    i = i + 1", "}"}));
    const std::string parser = "struct Parser { pos: Int64 }\n\n" +
                               fn_item("cur(p: Mut<Parser>) -> Int64", "return 0") +
                               fn_item("advance(p: Mut<Parser>) -> Unit");
    clean(in_function(parser, {"let mut p: Parser = Parser { pos: 0 }",
                               "while cur(p: mut p) != 34 {", "    advance(p: mut p)", "}"}));
}

TEST_CASE("a call in a match scrutinee, or one of several calls, frees its root on return") {
    const std::string graph =
        "struct Graph { size: Int64 }\n\n" +
        fn_item("lookup(g: Mut<Graph>, h: Int64) -> Option<Int64>", "return Some(h)") +
        fn_item("visit(g: Mut<Graph>, x: Int64) -> Unit");
    clean(in_function(graph, {"let mut g: Graph = Graph { size: 0 }", "let n: Int64 = 1",
                              "match lookup(g: mut g, h: n) {",
                              "    Some(x) => visit(g: mut g, x: x)",
                              "    None => visit(g: mut g, x: n)", "}"}));
    clean("module Test\n\n" + counter +
          fn_item("is_handle(s: Int64, vc: Mut<Counter>) -> Bool", "return true") +
          fn_item("is_name(s: Int64, vc: Mut<Counter>) -> Bool", "return true") +
          fn_item("check(n: Int64, a: Int64, b: Int64, vc: Mut<Counter>) -> Bool",
                  "return (n == 2) && is_handle(s: a, vc: mut vc) && is_name(s: b, vc: mut vc)"));
    const std::string store =
        "struct Store { nodes: List<Int64>, snaps: List<List<Int64>> }\n\n" +
        fn_item("copy_nodes(nodes: Ref<List<Int64>>) -> List<Int64>",
                "return List<Int64>.empty()");
    clean(in_function(store, {"g.nodes = copy_nodes(nodes: ref g.snaps[k])"},
                      "g: Mut<Store>, k: Int64"));
    const std::string data = "struct Data { nodes: List<Int64>, count: Int64 }\n\n" +
                             fn_item("all_const(nodes: Ref<List<Int64>>) -> Bool", "return true");
    clean(in_function(data, {"if all_const(nodes: ref d.nodes) {", "    d.count = 1", "}"},
                      "d: Mut<Data>"));
}

TEST_CASE("`let` references, `match ref x` and one call keep their reports (§5.6)") {
    // A `let` reference still holds over an `if` body.
    only(in_function("",
                     {"let mut x: Int64 = 1", "let r: Ref<Int64> = ref x", "if c {", "    x = 2",
                      "}", "let n: Int64 = r.value"},
                     "c: Bool"),
         "AZ-E0607");
    // `match ref x` holds for the whole match.
    only(in_function("", {"let mut o: Option<Int64> = None", "match ref o {", "    Some(_) => {",
                          "        o = None", "    }", "    None => {", "    }", "}"}),
         "AZ-E0607");
    // A call nested in another argument of the same call: its `ref v` ends when
    // `size` returns, before `pair` runs (§5.6 (b)); a nested `mut v` does not.
    const std::string nested = fn_item("pair(a: Mut<List<Int64>>, b: Int64) -> Unit") +
                               fn_item("size(c: Ref<List<Int64>>) -> Int64", "return 0") +
                               fn_item("grow(c: Mut<List<Int64>>) -> Int64", "return 0");
    clean(in_function(nested, {"let mut v: List<Int64> = List<Int64>.empty()",
                               "pair(a: mut v, b: size(c: ref v))"}));
    only(in_function(nested, {"let mut v: List<Int64> = List<Int64>.empty()",
                              "pair(a: mut v, b: grow(c: mut v))"}),
         "AZ-E0609");
    only(in_function(nested, {"let mut v: List<Int64> = List<Int64>.empty()",
                              "v.add(item: grow(c: mut v))"}),
         "AZ-E0609");
}

TEST_CASE("azri run: a value read beside `mut x` in one call happens before the call") {
    const std::string text =
        "module Same\n\nstruct Point { x: Int64, y: Int64 }\n\n"
        "struct Shape { points: List<Point>, x: Int64, y: Int64 }\n\n"
        "entry main() -> ExitCode\neffects: io.stdout\n{\n"
        "    let mut v: List<Int64> = List<Int64>.empty()\n"
        "    v.add(item: 5)\n"
        "    v.add(item: v.length())\n"
        "    v.add(item: v[0] + v[1])\n"
        "    let mut words: List<String> = List<String>.empty()\n"
        "    words.add(item: \"a\")\n"
        "    words.add(item: words[0].clone())\n"
        "    let mut s: Shape = Shape { points: List<Point>.empty(), x: 3, y: 4 }\n"
        "    s.points.add(item: Point { x: s.x, y: s.points.length() })\n"
        "    s.points.add(item: Point { x: s.y, y: s.points.length() })\n"
        "    print(text: v[1].to_string())\n"
        "    print(text: v[2].to_string())\n"
        "    print(text: words.length().to_string())\n"
        "    print(text: s.points[1].x.to_string())\n"
        "    print(text: s.points[1].y.to_string())\n"
        "    return ExitCode.Success\n}\n";
    const azri::SourceFile source("same.azr", text);
    std::ostringstream out;
    std::ostringstream err;
    const int code = azri::run_command(azri::Command::run, source, {}, false, out, err);
    CAPTURE(err.str());
    CHECK(code == 0);
    // v: [5], then its length 1, then 5 + 1; words: two; the second Point reads
    // s.y = 4 and the length 1 before its own `add` runs.
    CHECK(out.str() == "1\n6\n2\n4\n1\n");
}
