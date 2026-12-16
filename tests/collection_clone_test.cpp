// STD-5: `v.clone()` on a List<T> and `d.clone()` on a Dictionary<K, V> (reference
// §4.6): the type the receiver has, for element types without an Own however deeply
// nested; AZ-E0303 naming the Own an element type holds; value semantics at run time
// (changing the clone never changes the original, nor the reverse) in the fused loop
// and on the counted path (a step limit); and AZ-E0602's `.clone()` fix on a List or
// Dictionary place where `move` is not valid (§5.5).

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <doctest.h>

#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/ir.hpp"
#include "azri/lower.hpp"
#include "azri/source.hpp"
#include "azri/vm.hpp"

namespace {

std::string program(std::initializer_list<std::string_view> lines) {
    std::string text;
    for (const std::string_view line : lines) {
        text += line;
        text += '\n';
    }
    return text;
}

// The error diagnostics `azri check` reports for `text`.
std::vector<azri::Diagnostic> errors_of(const std::string& text) {
    const azri::SourceFile source("test.azr", text);  // AZ-E0106: the stem names `module Test`
    const azri::CheckResult checked = azri::check_source(source);
    std::vector<azri::Diagnostic> out;
    for (const azri::Diagnostic& diagnostic : checked.diagnostics) {
        if (diagnostic.severity == azri::Severity::error) {
            out.push_back(diagnostic);
        }
    }
    return out;
}

void clean(const std::string& text) {
    CAPTURE(text);
    for (const azri::Diagnostic& diagnostic : errors_of(text)) {
        CAPTURE(diagnostic.code);
        CAPTURE(diagnostic.message);
        CHECK(false);
    }
}

// Requires exactly one error, `code`, and returns it.
azri::Diagnostic only(const std::string& text, std::string_view code) {
    CAPTURE(text);
    const std::vector<azri::Diagnostic> found = errors_of(text);
    REQUIRE(found.size() == 1);
    CHECK(found.front().code == code);
    return found.front();
}

// Applies the fix and requires a clean program afterwards.
std::string fixed_clean(const std::string& text, const azri::Diagnostic& diagnostic) {
    REQUIRE(diagnostic.fix.has_value());
    const std::string fixed = azri::apply_fix(text, *diagnostic.fix);
    CAPTURE(fixed);
    CHECK(fixed != text);
    clean(fixed);
    return fixed;
}

// `module Test`, `items`, then `fn f() -> Unit` with `body`.
std::string in_function(const std::string& items, std::initializer_list<std::string_view> body,
                        std::string_view params = "") {
    std::string out = "module Test\n\n" + items + "fn f(";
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

struct Ran {
    int code = -1;
    std::string out;
    std::string panic;
};

// What `azri run` does after reading the file; a nonzero `step_limit` takes the counted
// path, zero the fused loop (vm.hpp RunHooks).
Ran run_program(const std::string& text, std::uint64_t step_limit) {
    const azri::SourceFile source("clone_run.azr", text);
    const azri::CheckResult checked = azri::check_source_for_run(source);
    Ran ran;
    for (const azri::Diagnostic& diagnostic : checked.diagnostics) {
        CAPTURE(diagnostic.code);
        CAPTURE(diagnostic.message);
        CHECK(diagnostic.severity != azri::Severity::error);
    }
    if (checked.has_errors() || !checked.file || !checked.resolved || !checked.typed) {
        return ran;
    }
    const azri::ir::Module module =
        azri::lower(source, *checked.file, *checked.resolved, *checked.typed);
    std::ostringstream out;
    std::ostringstream err;
    azri::RunHooks hooks;
    hooks.step_limit = step_limit;
    const azri::RunResult result = azri::run_module(module, {}, out, err, hooks);
    ran.code = result.exit_code;
    ran.out = out.str();
    if (result.panic) {
        ran.panic = result.panic->code;
    }
    return ran;
}

// Runs `text` in the fused loop and on the counted path; both print `expected`.
void runs_both(const std::string& text, std::string_view expected) {
    for (const std::uint64_t limit : {std::uint64_t{0}, std::uint64_t{10000000}}) {
        CAPTURE(limit);
        const Ran ran = run_program(text, limit);
        CHECK(ran.code == 0);
        CHECK(ran.panic.empty());
        CHECK(ran.out == expected);
    }
}

const std::string kTypes =
    "struct Item { name: String, count: Int64 }\n\n"
    "struct Counter { count: Int64 }\n\n"
    "struct Tree { size: Int64 }\n\n"
    "struct Node { label: String, child: Own<Tree> }\n\n";

}  // namespace

TEST_CASE("clone() on a List or Dictionary without Own has the receiver's type") {
    clean(in_function(
        kTypes,
        {"let a: List<String> = List<String>.empty()",
         "let b: List<String> = a.clone()",
         "let c: List<List<String>> = List<List<String>>.empty()",
         "let d: List<List<String>> = c.clone()",
         "let e: Dictionary<String, List<Int64>> = Dictionary<String, List<Int64>>.empty()",
         "let f2: Dictionary<String, List<Int64>> = e.clone()",
         "let g: List<Item> = List<Item>.empty()",
         "let h: List<Item> = g.clone()",
         "let i: List<Option<String>> = List<Option<String>>.empty()",
         "let j: List<Option<String>> = i.clone()",
         "let k: List<Shared<Counter>> = List<Shared<Counter>>.empty()",
         "let l: List<Shared<Counter>> = k.clone()",
         "let m: List<String> = r.clone()",
         "let n: Int64 = a.length() + c.length() + e.length() + g.length() + i.length()",
         "let o: Int64 = k.length() + r.length()"},
        "r: Ref<List<String>>"));
}

TEST_CASE("clone() on an element type holding an Own is AZ-E0303 naming the Own") {
    const azri::Diagnostic direct = only(
        in_function(kTypes, {"let a: List<Own<Tree>> = List<Own<Tree>>.empty()",
                              "let b: List<Own<Tree>> = a.clone()"}),
        "AZ-E0303");
    CHECK(direct.message ==
          "operator or method not defined for the operand type: method `clone` on "
          "`List<Own<Tree>>`: `Own<Tree>` has one owner");
    const azri::Diagnostic field = only(
        in_function(kTypes, {"let a: List<Node> = List<Node>.empty()",
                              "let b: List<Node> = a.clone()"}),
        "AZ-E0303");
    CHECK(field.message ==
          "operator or method not defined for the operand type: method `clone` on "
          "`List<Node>`: `Node` holds `Own<Tree>`, which has one owner");
    const azri::Diagnostic nested = only(
        in_function(kTypes,
                    {"let a: Dictionary<String, Option<Own<Tree>>> = "
                     "Dictionary<String, Option<Own<Tree>>>.empty()",
                     "let b: Dictionary<String, Option<Own<Tree>>> = a.clone()"}),
        "AZ-E0303");
    CHECK(nested.message ==
          "operator or method not defined for the operand type: method `clone` on "
          "`Dictionary<String, Option<Own<Tree>>>`: `Option<Own<Tree>>` holds `Own<Tree>`, "
          "which has one owner");
}

TEST_CASE("a List clone and its original change independently, in both directions") {
    runs_both(program({
                  "module CloneRun",
                  "",
                  "entry main() -> ExitCode",
                  "effects: io.stdout",
                  "{",
                  "    let mut original: List<String> = List<String>.empty()",
                  "    original.add(item: \"a\")",
                  "    original.add(item: \"b\")",
                  "    let mut copy: List<String> = original.clone()",
                  "    print(text: (copy == original).to_string())",
                  "    copy.add(item: \"c\")",
                  "    copy[0] = \"z\"",
                  "    let gone: String = copy.remove_at(index: 1)",
                  "    print(text: original.join(separator: \",\"))",
                  "    print(text: copy.join(separator: \",\"))",
                  "    original[1] = \"y\"",
                  "    original.add(item: \"w\")",
                  "    print(text: original.join(separator: \",\"))",
                  "    print(text: copy.join(separator: \",\"))",
                  "    let mut total: Int64 = 0",
                  "    for word: Ref<String> in original {",
                  "        let mut snapshot: List<String> = original.clone()",
                  "        snapshot.add(item: word.value.clone())",
                  "        total = total + snapshot.length()",
                  "    }",
                  "    print(text: total.to_string())",
                  "    print(text: original.length().to_string())",
                  "    return ExitCode.Success",
                  "}",
              }),
              "true\na,b\nz,c\na,y,w\nz,c\n12\n3\n");
}

TEST_CASE("a Dictionary clone keeps its order, and nested lists change independently") {
    runs_both(program({
                  "module CloneRun",
                  "",
                  "fn describe(values: Ref<List<Int64>>) -> String",
                  "effects: none",
                  "{",
                  "    let mut text: String = \"\"",
                  "    for value: Ref<Int64> in values {",
                  "        text = text.concat(other: value.value.to_string()).concat(other: \";\")",
                  "    }",
                  "    return text",
                  "}",
                  "",
                  "entry main() -> ExitCode",
                  "effects: io.stdout",
                  "{",
                  "    let mut groups: Dictionary<String, List<Int64>> = "
                  "Dictionary<String, List<Int64>>.empty()",
                  "    let mut first: List<Int64> = List<Int64>.empty()",
                  "    first.add(item: 1)",
                  "    first.add(item: 2)",
                  "    groups.add(key: \"a\", value: move first)",
                  "    groups.add(key: \"b\", value: List<Int64>.empty())",
                  "    let mut copy: Dictionary<String, List<Int64>> = groups.clone()",
                  "    print(text: (copy == groups).to_string())",
                  "    copy[\"a\"][0] = 10",
                  "    copy[\"a\"].add(item: 3)",
                  "    copy[\"c\"] = List<Int64>.empty()",
                  "    let dropped: Option<List<Int64>> = copy.remove(key: \"b\")",
                  "    print(text: describe(values: ref groups[\"a\"]))",
                  "    print(text: describe(values: ref copy[\"a\"]))",
                  "    let names: List<String> = groups.keys()",
                  "    print(text: names.join(separator: \",\"))",
                  "    let copied: List<String> = copy.keys()",
                  "    print(text: copied.join(separator: \",\"))",
                  "    groups[\"a\"][1] = 20",
                  "    print(text: describe(values: ref copy[\"a\"]))",
                  "    print(text: describe(values: ref groups[\"a\"]))",
                  "    print(text: (copy == groups).to_string())",
                  // A clone taken while `for` pins the dictionary's cell: its own copy,
                  // whose index still finds every key.
                  "    let mut sizes: Int64 = 0",
                  "    for key: Ref<String> in groups {",
                  "        let mut snap: Dictionary<String, List<Int64>> = groups.clone()",
                  "        snap.add(key: \"zz\", value: List<Int64>.empty())",
                  "        print(text: snap.contains_key(key: \"a\").to_string())",
                  "        print(text: snap[key].length().to_string())",
                  "        sizes = sizes + snap.length()",
                  "    }",
                  "    print(text: sizes.to_string())",
                  "    print(text: groups.length().to_string())",
                  "    return ExitCode.Success",
                  "}",
              }),
              "true\n1;2;\n10;2;3;\na,b\na,c\n10;2;3;\n1;20;\nfalse\ntrue\n2\ntrue\n0\n6\n2\n");
}

TEST_CASE("clones of struct, nested list, Option and Shared elements are independent") {
    runs_both(program({
                  "module CloneRun",
                  "",
                  "struct Item { name: String, count: Int64 }",
                  "",
                  "struct Counter { count: Int64 }",
                  "",
                  "entry main() -> ExitCode",
                  "effects: io.stdout",
                  "{",
                  "    let mut items: List<Item> = List<Item>.empty()",
                  "    items.add(item: Item { name: \"bolt\", count: 1 })",
                  "    let mut copy: List<Item> = items.clone()",
                  "    copy[0].name = \"nut\"",
                  "    copy[0].count = 5",
                  "    print(text: items[0].name.concat(other: items[0].count.to_string()))",
                  "    print(text: copy[0].name.concat(other: copy[0].count.to_string()))",
                  "    let line: String = \"a,b\"",
                  "    let mut rows: List<List<String>> = List<List<String>>.empty()",
                  "    rows.add(item: line.split(separator: \",\"))",
                  "    let mut grid: List<List<String>> = rows.clone()",
                  "    grid[0][1] = \"x\"",
                  "    grid[0].add(item: \"y\")",
                  "    rows[0][0] = \"q\"",
                  "    print(text: rows[0].join(separator: \",\"))",
                  "    print(text: grid[0].join(separator: \",\"))",
                  "    let mut maybe: List<Option<String>> = List<Option<String>>.empty()",
                  "    maybe.add(item: Some(\"p\"))",
                  "    let mut other: List<Option<String>> = maybe.clone()",
                  "    other[0] = None",
                  "    print(text: maybe[0].is_some().to_string())",
                  "    print(text: other[0].is_none().to_string())",
                  "    let mut shared: List<Shared<Counter>> = List<Shared<Counter>>.empty()",
                  "    shared.add(item: Shared<Counter>.create(count: 7))",
                  "    let handles: List<Shared<Counter>> = shared.clone()",
                  "    shared.clear()",
                  "    print(text: handles[0].count.to_string())",
                  "    print(text: shared.length().to_string())",
                  "    return ExitCode.Success",
                  "}",
              }),
              "bolt1\nnut5\nq,b\na,x,y\ntrue\ntrue\n7\n0\n");
}

TEST_CASE("AZ-E0602 on a List or Dictionary place offers `.clone()` where `move` is not valid") {
    // A later read makes `move` a use after move: `.clone()` instead.
    const std::string list = in_function(
        "", {"let v: List<String> = List<String>.empty()", "let w: List<String> = v",
             "let n: Int64 = v.length()"});
    const std::string list_fixed = fixed_clean(list, only(list, "AZ-E0602"));
    CHECK(list_fixed.find("let w: List<String> = v.clone()\n") != std::string::npos);
    const std::string table = in_function(
        "", {"let d: Dictionary<String, Int64> = Dictionary<String, Int64>.empty()",
             "let e: Dictionary<String, Int64> = d", "let n: Int64 = d.length()"});
    const std::string table_fixed = fixed_clean(table, only(table, "AZ-E0602"));
    CHECK(table_fixed.find("let e: Dictionary<String, Int64> = d.clone()\n") !=
          std::string::npos);
    // A field reached through a `Ref` is never moved.
    const std::string field =
        in_function("struct Bag { items: List<List<String>> }\n\n",
                    {"let w: List<List<String>> = b.items"}, "b: Ref<Bag>");
    const std::string field_fixed = fixed_clean(field, only(field, "AZ-E0602"));
    CHECK(field_fixed.find("let w: List<List<String>> = b.items.clone()\n") !=
          std::string::npos);
    // Where `move` is valid it stays the fix.
    const std::string movable =
        in_function("", {"let v: List<String> = List<String>.empty()", "let w: List<String> = v"});
    const std::string moved = fixed_clean(movable, only(movable, "AZ-E0602"));
    CHECK(moved.find("let w: List<String> = move v\n") != std::string::npos);
}

TEST_CASE("AZ-E0602 on a List whose element type holds an Own offers no fix") {
    const std::string owned = in_function(
        kTypes, {"let v: List<Own<Tree>> = List<Own<Tree>>.empty()",
                 "let w: List<Own<Tree>> = v", "let n: Int64 = v.length()"});
    CHECK_FALSE(only(owned, "AZ-E0602").fix.has_value());
    const std::string held = in_function(
        kTypes, {"let v: Dictionary<String, Node> = Dictionary<String, Node>.empty()",
                 "let w: Dictionary<String, Node> = v", "let n: Int64 = v.length()"});
    CHECK_FALSE(only(held, "AZ-E0602").fix.has_value());
}
