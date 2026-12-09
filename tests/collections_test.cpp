// COL1-1 and COL1-2 (Docs/specs/2026-12-09-azri-collections-col1.md): every
// Dictionary<K, V> method and the list methods insert, remove_at, clear,
// contains and index_of, each with its panic or diagnostic; insertion order;
// ownership (C6); and one `azri run` program whose stdout is asserted exactly.

#include <algorithm>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <doctest.h>

#include "azri/cli.hpp"
#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/ir.hpp"
#include "azri/lower.hpp"
#include "azri/source.hpp"
#include "azri/vm.hpp"
#include "scratch_dir.hpp"

namespace {

std::string program(std::initializer_list<std::string_view> lines) {
    std::string text;
    for (const std::string_view line : lines) {
        text += line;
        text += '\n';
    }
    return text;
}

// The codes `azri check` reports for `text`, sorted and joined by spaces.
std::string check_codes(const std::string& name, const std::string& text) {
    const azri::SourceFile source(name, text);
    const azri::CheckResult checked = azri::check_source(source);
    std::vector<std::string> codes;
    for (const azri::Diagnostic& diagnostic : checked.diagnostics) {
        codes.push_back(diagnostic.code);
    }
    std::sort(codes.begin(), codes.end());
    std::string out;
    for (const std::string& code : codes) {
        out += out.empty() ? code : " " + code;
    }
    return out.empty() ? "none" : out;
}

struct Ran {
    int code = -1;
    std::string out;
    std::string panic;
};

// What `azri run` does after reading the file: check for run, lower, execute.
Ran run_program(const std::string& name, const std::string& text) {
    const azri::SourceFile source(name, text);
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
    const azri::RunResult result = azri::run_module(module, {}, out, err);
    ran.code = result.exit_code;
    ran.out = out.str();
    if (result.panic) {
        ran.panic = result.panic->code;
    }
    return ran;
}

// An `azri run` program: a Dictionary<String, Int64> and a Dictionary<Int64,
// Item>, changed through `d[key] = v`, `mut d[key]`, remove and re-add.
const std::string kInventory = program({
    "module Inventory",
    "",
    "struct Item { name: String, count: Int64 }",
    "",
    "entry main() -> ExitCode",
    "effects: io.stdout",
    "{",
    "    let mut prices: Dictionary<String, Int64> = Dictionary<String, Int64>.empty()",
    "    prices.add(key: \"apple\", value: 3)",
    "    prices.add(key: \"pear\", value: 5)",
    "    prices.add(key: \"plum\", value: 7)",
    "    prices[\"pear\"] = 6",
    "    let sold: Option<Int64> = prices.remove(key: \"apple\")",
    "    prices[\"apple\"] = 4",
    "    let mut total: Int64 = 0",
    "    for fruit: Ref<String> in prices {",
    "        print(text: fruit.value.concat(other: \" \").concat(other: prices[fruit].to_string()))",
    "        total = total + prices[fruit]",
    "    }",
    "    print(text: total.to_string())",
    "    let names: Vector<String> = prices.keys()",
    "    print(text: names.join(separator: \",\"))",
    "    let mut items: Dictionary<Int64, Item> = Dictionary<Int64, Item>.empty()",
    "    items.add(key: 7, value: Item { name: \"bolt\", count: 10 })",
    "    items.add(key: 3, value: Item { name: \"nut\", count: 4 })",
    "    items[9] = Item { name: \"gear\", count: 1 }",
    "    let held: Mut<Item> = mut items[3]",
    "    held.count = held.count + 20",
    "    let gone: Option<Item> = items.remove(key: 7)",
    "    items[7] = Item { name: \"washer\", count: 2 }",
    "    for id: Ref<Int64> in items {",
    "        let stocked: Ref<Item> = ref items[id]",
    "        let line: String = id.value.to_string().concat(other: \" \").concat(other: stocked.name)",
    "        print(text: line.concat(other: \" \").concat(other: stocked.count.to_string()))",
    "    }",
    "    print(text: items.length().to_string())",
    "    return ExitCode.Success",
    "}",
});

constexpr std::string_view kInventoryStdout =
    "pear 6\n"
    "plum 7\n"
    "apple 4\n"
    "17\n"
    "pear,plum,apple\n"
    "3 nut 24\n"
    "9 gear 1\n"
    "7 washer 2\n"
    "3\n";

// A program whose `main` runs `statement` after a one-entry dictionary of items.
std::string dictionary_with(std::string_view statement) {
    return program({
        "module DictPanic",
        "",
        "struct Item { count: Int64 }",
        "",
        "entry main() -> ExitCode",
        "effects: none",
        "{",
        "    let mut items: Dictionary<String, Item> = Dictionary<String, Item>.empty()",
        "    items.add(key: \"a\", value: Item { count: 1 })",
        statement,
        "    return ExitCode.Success",
        "}",
    });
}

// A program whose `main` runs `statement` after `values` holds one element.
std::string list_with(std::string_view statement) {
    return program({
        "module ListPanic",
        "",
        "entry main() -> ExitCode",
        "effects: none",
        "{",
        "    let mut values: Vector<Int64> = Vector<Int64>.empty()",
        "    values.push(x: 1)",
        statement,
        "    return ExitCode.Success",
        "}",
    });
}

}  // namespace

TEST_CASE("Dictionary empty, length, add, d[key], contains_key, remove, keys and clear run") {
    const Ran ran = run_program("dict_methods.azr", program({
        "module DictMethods",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout",
        "{",
        "    let mut stock: Dictionary<String, Int64> = Dictionary<String, Int64>.empty()",
        "    print(text: stock.length().to_string())",
        "    stock.add(key: \"bolt\", value: 10)",
        "    stock.add(key: \"nut\", value: 4)",
        "    print(text: stock.length().to_string())",
        "    print(text: stock[\"nut\"].to_string())",
        "    print(text: stock.contains_key(key: \"bolt\").to_string())",
        "    print(text: stock.contains_key(key: \"gear\").to_string())",
        "    let taken: Option<Int64> = stock.remove(key: \"bolt\")",
        "    match taken {",
        "        Some(count) => print(text: count.to_string())",
        "        None => print(text: \"none\")",
        "    }",
        "    let missing: Option<Int64> = stock.remove(key: \"bolt\")",
        "    print(text: missing.is_none().to_string())",
        "    let names: Vector<String> = stock.keys()",
        "    print(text: names.join(separator: \",\"))",
        "    stock.clear()",
        "    print(text: stock.length().to_string())",
        "    print(text: stock.contains_key(key: \"nut\").to_string())",
        "    return ExitCode.Success",
        "}",
    }));
    CHECK(ran.code == 0);
    CHECK(ran.panic.empty());
    CHECK(ran.out == "0\n2\n4\ntrue\nfalse\n10\ntrue\nnut\n0\nfalse\n");
}

TEST_CASE("Dictionary.add of a present key panics AZ-P0012") {
    const Ran ran = run_program("dict_panic.azr",
                                dictionary_with("    items.add(key: \"a\", value: Item { count: 2 })"));
    CHECK(ran.code == 4);
    CHECK(ran.panic == "AZ-P0012");
}

TEST_CASE("reading, ref, mut or a field write of an absent key panics AZ-P0013") {
    for (const std::string_view statement : {
             std::string_view("    let count: Int64 = items[\"b\"].count"),
             std::string_view("    let seen: Ref<Item> = ref items[\"b\"]"),
             std::string_view("    let held: Mut<Item> = mut items[\"b\"]"),
             std::string_view("    items[\"b\"].count = 5"),
         }) {
        CAPTURE(statement);
        const Ran ran = run_program("dict_panic.azr", dictionary_with(statement));
        CHECK(ran.code == 4);
        CHECK(ran.panic == "AZ-P0013");
    }
    // `d[key] = v` on an absent key inserts it.
    const Ran inserted =
        run_program("dict_panic.azr", dictionary_with("    items[\"b\"] = Item { count: 5 }"));
    CHECK(inserted.code == 0);
    CHECK(inserted.panic.empty());
}

TEST_CASE("keys() and `for` follow insertion order after a replace, a remove and a re-add") {
    const Ran ran = run_program("dict_order.azr", program({
        "module DictOrder",
        "",
        "fn total(prices: Ref<Dictionary<String, Int64>>) -> Int64",
        "effects: none",
        "{",
        "    let mut sum: Int64 = 0",
        "    for name: Ref<String> in prices {",
        "        sum = sum + prices[name]",
        "    }",
        "    return sum",
        "}",
        "",
        "fn restock(prices: Mut<Dictionary<String, Int64>>) -> Unit",
        "effects: none",
        "{",
        "    prices[\"e\"] = 5",
        "    prices.add(key: \"f\", value: 6)",
        "}",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout",
        "{",
        "    let mut order: Dictionary<String, Int64> = Dictionary<String, Int64>.empty()",
        "    order.add(key: \"a\", value: 1)",
        "    order.add(key: \"b\", value: 2)",
        "    order.add(key: \"c\", value: 3)",
        "    order[\"b\"] = 20",
        "    let dropped: Option<Int64> = order.remove(key: \"a\")",
        "    order.add(key: \"d\", value: 4)",
        "    order[\"a\"] = 10",
        "    let listed: Vector<String> = order.keys()",
        "    print(text: listed.join(separator: \" \"))",
        "    for key: Ref<String> in order {",
        "        print(text: key.value.concat(other: \"=\").concat(other: order[key].to_string()))",
        "    }",
        "    restock(prices: mut order)",
        "    print(text: total(prices: ref order).to_string())",
        "    let mut many: Dictionary<Int64, Int64> = Dictionary<Int64, Int64>.empty()",
        "    let mut next: Int64 = 0",
        "    while next < 40 {",
        "        many.add(key: next, value: next * 2)",
        "        next = next + 1",
        "    }",
        "    let mut gone: Int64 = 0",
        "    while gone < 30 {",
        "        let removed: Option<Int64> = many.remove(key: gone)",
        "        gone = gone + 1",
        "    }",
        "    many[5] = 55",
        "    let rest: Vector<Int64> = many.keys()",
        "    print(text: many.length().to_string())",
        "    print(text: rest[0].to_string().concat(other: \" \").concat(other: rest[10].to_string()))",
        "    print(text: many[39].to_string().concat(other: \" \").concat(other: many[5].to_string()))",
        "    print(text: many.contains_key(key: 3).to_string())",
        "    return ExitCode.Success",
        "}",
    }));
    CHECK(ran.code == 0);
    CHECK(ran.panic.empty());
    // A replaced value keeps its place; a removed key added again goes to the end;
    // thirty removals compact the entries without reordering the rest.
    CHECK(ran.out == "b c d a\nb=20\nc=3\nd=4\na=10\n48\n11\n30 5\n78 55\nfalse\n");
}

TEST_CASE("Dictionary == compares contents regardless of order, and needs `==` on V") {
    const Ran ran = run_program("dict_equality.azr", program({
        "module DictEquality",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout",
        "{",
        "    let mut left: Dictionary<String, Int64> = Dictionary<String, Int64>.empty()",
        "    left.add(key: \"x\", value: 1)",
        "    left.add(key: \"y\", value: 2)",
        "    let mut right: Dictionary<String, Int64> = Dictionary<String, Int64>.empty()",
        "    right.add(key: \"y\", value: 2)",
        "    right.add(key: \"x\", value: 1)",
        "    print(text: (left == right).to_string())",
        "    right[\"x\"] = 5",
        "    print(text: (left == right).to_string())",
        "    return ExitCode.Success",
        "}",
    }));
    CHECK(ran.out == "true\nfalse\n");
    CHECK(check_codes("dict_no_equality.azr", program({
              "module DictNoEquality",
              "",
              "struct Item { count: Int64 }",
              "",
              "entry main() -> ExitCode",
              "effects: none",
              "{",
              "    let left: Dictionary<String, Own<Item>> = Dictionary<String, Own<Item>>.empty()",
              "    let right: Dictionary<String, Own<Item>> = Dictionary<String, Own<Item>>.empty()",
              "    let same: Bool = left == right",
              "    return ExitCode.Success",
              "}",
          })) == "AZ-E0318");
}

TEST_CASE("a key type other than an integer, Bool, String, payload-less enum or semantic one is AZ-E0317") {
    CHECK(check_codes("dict_bad_keys.azr", program({
              "module DictBadKeys",
              "",
              "struct Point { x: Int64 }",
              "",
              "enum Shape { Dot, Line(Int64) }",
              "",
              "struct Tables { by_real: Dictionary<Float64, Int64>, by_point: Dictionary<Point, Int64>, "
              "by_shape: Dictionary<Shape, Int64>, by_list: Dictionary<Vector<Int64>, Int64> }",
              "",
              "entry main() -> ExitCode",
              "effects: none",
              "{",
              "    return ExitCode.Success",
              "}",
          })) == "AZ-E0317 AZ-E0317 AZ-E0317 AZ-E0317");
    // A semantic key declared after its first use is judged by its base too.
    const Ran ran = run_program("dict_good_keys.azr", program({
        "module DictGoodKeys",
        "",
        "enum Side { Buy, Sell }",
        "",
        "struct Tables { by_small: Dictionary<Int32, Int64>, by_big: Dictionary<UInt64, Int64>, "
        "by_flag: Dictionary<Bool, Int64>, by_side: Dictionary<Side, Int64>, by_user: "
        "Dictionary<UserId, Int64>, by_code: Dictionary<ExitCode, Int64> }",
        "",
        "type UserId = semantic String",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout",
        "{",
        "    let mut sides: Dictionary<Side, Int64> = Dictionary<Side, Int64>.empty()",
        "    sides[Side.Sell] = 2",
        "    sides[Side.Buy] = 1",
        "    let mut users: Dictionary<UserId, Int64> = Dictionary<UserId, Int64>.empty()",
        "    users.add(key: UserId.from(x: \"ann\"), value: 7)",
        "    let mut small: Dictionary<Int32, Bool> = Dictionary<Int32, Bool>.empty()",
        "    small[3] = true",
        "    print(text: sides[Side.Buy].to_string())",
        "    print(text: users[UserId.from(x: \"ann\")].to_string())",
        "    print(text: small[3].to_string())",
        "    return ExitCode.Success",
        "}",
    }));
    CHECK(ran.code == 0);
    CHECK(ran.out == "1\n7\ntrue\n");
}

TEST_CASE("add, `d[key] = v` and insert consume a non-copy value: AZ-E0602 without `move`") {
    const auto moves = [](std::string_view mark) {
        const std::string m(mark);
        const std::string add_value = "    names.add(key: 1, value: " + m + "first)";
        const std::string assign = "    names[2] = " + m + "second";
        const std::string insert = "    list.insert(index: 0, item: " + m + "third)";
        const std::string add_key = "    ids.add(key: " + m + "label, value: 4)";
        return program({
            "module DictMoves",
            "",
            "entry main() -> ExitCode",
            "effects: none",
            "{",
            "    let mut names: Dictionary<Int64, String> = Dictionary<Int64, String>.empty()",
            "    let mut ids: Dictionary<String, Int64> = Dictionary<String, Int64>.empty()",
            "    let mut list: Vector<String> = Vector<String>.empty()",
            "    let first: String = \"ann\"",
            "    let second: String = \"bob\"",
            "    let third: String = \"cy\"",
            "    let label: String = \"dee\"",
            add_value,
            assign,
            insert,
            add_key,
            "    return ExitCode.Success",
            "}",
        });
    };
    CHECK(check_codes("dict_moves.azr", moves("")) == "AZ-E0602 AZ-E0602 AZ-E0602 AZ-E0602");
    CHECK(check_codes("dict_moves.azr", moves("move ")) == "none");
}

TEST_CASE("contains_key, contains and index_of only read a String place: no `move`") {
    const Ran ran = run_program("dict_reads.azr", program({
        "module DictReads",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout",
        "{",
        "    let mut ages: Dictionary<String, Int64> = Dictionary<String, Int64>.empty()",
        "    let mut names: Vector<String> = Vector<String>.empty()",
        "    let name: String = \"ann\"",
        "    ages.add(key: \"ann\", value: 30)",
        "    names.push(x: \"ann\")",
        "    print(text: ages.contains_key(key: name).to_string())",
        "    print(text: names.contains(item: name).to_string())",
        "    match names.index_of(item: name) {",
        "        Some(at) => print(text: at.to_string())",
        "        None => print(text: \"none\")",
        "    }",
        "    print(text: name)",
        "    return ExitCode.Success",
        "}",
    }));
    CHECK(ran.code == 0);
    CHECK(ran.out == "true\ntrue\n0\nann\n");
}

TEST_CASE("changing a dictionary inside `for` over it, or under a live `ref d[key]`, is AZ-E0607") {
    CHECK(check_codes("dict_for_lock.azr", program({
              "module DictForLock",
              "",
              "entry main() -> ExitCode",
              "effects: none",
              "{",
              "    let mut totals: Dictionary<String, Int64> = Dictionary<String, Int64>.empty()",
              "    totals.add(key: \"a\", value: 1)",
              "    for key: Ref<String> in totals {",
              "        totals.add(key: \"b\", value: 2)",
              "        totals[key] = 5",
              "        let gone: Option<Int64> = totals.remove(key: \"a\")",
              "    }",
              "    return ExitCode.Success",
              "}",
          })) == "AZ-E0607 AZ-E0607 AZ-E0607");
    CHECK(check_codes("dict_ref_lock.azr", program({
              "module DictRefLock",
              "",
              "entry main() -> ExitCode",
              "effects: none",
              "{",
              "    let mut ages: Dictionary<String, Int64> = Dictionary<String, Int64>.empty()",
              "    ages.add(key: \"ann\", value: 30)",
              "    let first: Ref<Int64> = ref ages[\"ann\"]",
              "    ages.add(key: \"bob\", value: 40)",
              "    let seen: Int64 = first.value",
              "    return ExitCode.Success",
              "}",
          })) == "AZ-E0607");
}

TEST_CASE("Vector insert, remove_at, clear, contains and index_of run") {
    const Ran ran = run_program("list_methods.azr", program({
        "module ListMethods",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout",
        "{",
        "    let mut queue: Vector<Int64> = Vector<Int64>.empty()",
        "    queue.push(x: 10)",
        "    queue.push(x: 30)",
        "    queue.insert(index: 1, item: 20)",
        "    queue.insert(index: 0, item: 5)",
        "    queue.insert(index: 4, item: 40)",
        "    let taken: Int64 = queue.remove_at(index: 2)",
        "    print(text: taken.to_string())",
        "    let mut index: Int64 = 0",
        "    while index < queue.length() {",
        "        print(text: queue[index].to_string())",
        "        index = index + 1",
        "    }",
        "    print(text: queue.contains(item: 30).to_string())",
        "    print(text: queue.contains(item: 20).to_string())",
        "    match queue.index_of(item: 40) {",
        "        Some(at) => print(text: at.to_string())",
        "        None => print(text: \"none\")",
        "    }",
        "    match queue.index_of(item: 7) {",
        "        Some(at) => print(text: at.to_string())",
        "        None => print(text: \"none\")",
        "    }",
        "    queue.clear()",
        "    print(text: queue.length().to_string())",
        "    return ExitCode.Success",
        "}",
    }));
    CHECK(ran.code == 0);
    CHECK(ran.out == "20\n5\n10\n30\n40\ntrue\nfalse\n3\nnone\n0\n");
}

TEST_CASE("insert and remove_at outside their index range panic AZ-P0003") {
    for (const std::string_view statement : {
             std::string_view("    values.insert(index: 2, item: 9)"),
             std::string_view("    values.insert(index: -1, item: 9)"),
             std::string_view("    let taken: Int64 = values.remove_at(index: 1)"),
             std::string_view("    let taken: Int64 = values.remove_at(index: -1)"),
         }) {
        CAPTURE(statement);
        const Ran ran = run_program("list_panic.azr", list_with(statement));
        CHECK(ran.code == 4);
        CHECK(ran.panic == "AZ-P0003");
    }
    const Ran at_end = run_program("list_panic.azr", list_with("    values.insert(index: 1, item: 9)"));
    CHECK(at_end.code == 0);
    CHECK(at_end.panic.empty());
}

TEST_CASE("contains and index_of on an element type without `==` are AZ-E0318") {
    CHECK(check_codes("list_no_equality.azr", program({
              "module ListNoEquality",
              "",
              "struct Item { count: Int64 }",
              "",
              "entry main() -> ExitCode",
              "effects: none",
              "{",
              "    let boxes: Vector<Own<Item>> = Vector<Own<Item>>.empty()",
              "    let found: Bool = boxes.contains(item: Own<Item>.create(count: 1))",
              "    let at: Option<Int64> = boxes.index_of(item: Own<Item>.create(count: 2))",
              "    return ExitCode.Success",
              "}",
          })) == "AZ-E0318 AZ-E0318");
}

TEST_CASE("azri run prints a Dictionary program in insertion order") {
    const azri_test::ScratchDir dir("collections_test");
    const std::string path = (dir.path() / "inventory.azr").generic_string();
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file.write(kInventory.data(), static_cast<std::streamsize>(kInventory.size()));
    }
    const std::vector<std::string> words{"run", path};
    const std::vector<std::string_view> args(words.begin(), words.end());
    std::ostringstream out;
    std::ostringstream err;
    const int code = azri::run_cli(args, out, err);
    CHECK(err.str().empty());
    CHECK(code == 0);
    CHECK(out.str() == kInventoryStdout);
}
