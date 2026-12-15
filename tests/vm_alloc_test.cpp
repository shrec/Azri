// VM-12: in place where the operand is unshared, and recycled cells instead of
// malloc (the "Recycled cells" paragraph of the Value class comment in
// src/azri/vm_value.hpp). First the in-place string built-ins on Values: an
// unshared receiver changes in place, a shared one or an address keeps its text.
// Then recycled cells inside a CellRecycling: every value made after releases
// holds exactly its new contents. Then thread exit and static destruction, then
// whole programs through `azri run`, whose runs recycle.
//
// In-place writes and reuse show as cell identity (Value::cell). Frees are not
// observed here: tests/vm_cow_test.cpp replaces the global operator new and
// delete for this whole test binary. A cell-identity check of recycling holds
// only while recycling is on, so it is skipped in a -DAZRI_VM_CELL_CACHE=0 build.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <doctest.h>

#include "azri/cli.hpp"
#include "azri/ir.hpp"
#include "azri/source.hpp"
#include "azri/vm.hpp"

namespace {

namespace ir = azri::ir;
namespace vm = azri::vm_detail;
using ir::Builtin;

constexpr bool kRecycling = vm::kCellCache > 0;

vm::Value number(std::int64_t value) {
    return vm::make_signed(ir::Num::int64, value);
}

// Runs one value-level built-in on `operands`, pushed in written order, and returns
// its result. Each operand is moved or copied onto the stack exactly as given (no
// initializer_list, which would copy and so share every cell).
template <typename... Operands>
vm::Value run(Builtin which, Operands&&... operands) {
    std::vector<vm::Value> stack;
    stack.reserve(sizeof...(operands));
    (stack.push_back(vm::Value(std::forward<Operands>(operands))), ...);
    ir::Module module;
    vm::run_builtin(ir::make_builtin(which, azri::Span{}), stack, module);
    REQUIRE(stack.size() == 1U);
    return std::move(stack.back());
}

}  // namespace

TEST_CASE("concat, slice and trim change an unshared receiver in place") {
    vm::Value text = vm::make_string("first part, long enough for the heap");
    const void* cell = text.cell();
    vm::Value joined = run(Builtin::string_concat, std::move(text), vm::make_string(", second"));
    CHECK(joined.cell() == cell);
    CHECK(joined.text() == "first part, long enough for the heap, second");
    const vm::Value cut = run(Builtin::string_slice, std::move(joined), number(6), number(10));
    CHECK(cut.cell() == cell);
    CHECK(cut.text() == "part");
    CHECK(cut.cell_refs() == 1U);
    vm::Value padded = vm::make_string(" \t padded text, on the heap \r\n");
    const void* padded_cell = padded.cell();
    const vm::Value trimmed = run(Builtin::string_trim, std::move(padded));
    CHECK(trimmed.cell() == padded_cell);
    CHECK(trimmed.text() == "padded text, on the heap");
}

TEST_CASE("a shared receiver keeps its text: let a = s, then s.concat, s.slice, s.trim") {
    const std::string original = "  shared text, long enough for the heap  ";
    vm::Value s = vm::make_string(original);
    const vm::Value a = s;  // let a = s
    const void* cell = a.cell();
    const vm::Value joined = run(Builtin::string_concat, std::move(s), vm::make_string("!"));
    CHECK(a.text() == original);
    CHECK(a.cell() == cell);
    CHECK(joined.text() == original + "!");
    CHECK(joined.cell() != cell);
    const vm::Value cut = run(Builtin::string_slice, a, number(2), number(8));
    const vm::Value trimmed = run(Builtin::string_trim, a);
    CHECK(cut.text() == "shared");
    CHECK(trimmed.text() == "shared text, long enough for the heap");
    CHECK(a.text() == original);
    CHECK(a.cell_refs() == 1U);
    // Nothing to trim: the result shares the cell (copy on write), changing nothing.
    const vm::Value plain = run(Builtin::string_trim, trimmed);
    CHECK(plain.cell() == trimmed.cell());
    CHECK(trimmed.cell_refs() == 2U);
}

TEST_CASE("through an address (Ref<String>, Mut<String>) the referent never changes") {
    const std::string original = "the referent, long enough for the heap";
    vm::Value s = vm::make_string(original);
    const void* cell = s.cell();
    const vm::Value joined =
        run(Builtin::string_concat, vm::make_address(&s), vm::make_string("!"));
    const vm::Value cut = run(Builtin::string_slice, vm::make_address(&s), number(4), number(12));
    const vm::Value padded = vm::make_string("  padded referent  ");
    vm::Value held = padded;
    const vm::Value trimmed = run(Builtin::string_trim, vm::make_address(&held));
    CHECK(s.text() == original);
    CHECK(s.cell() == cell);
    CHECK(s.cell_refs() == 1U);
    CHECK(joined.text() == original + "!");
    CHECK(cut.text() == "referent");
    CHECK(held.text() == "  padded referent  ");
    CHECK(trimmed.text() == "padded referent");
}

TEST_CASE("s.concat(s) gives the doubled text, whichever copy is the receiver") {
    vm::Value s = vm::make_string("twice, on the heap-");
    const vm::Value doubled = run(Builtin::string_concat, s, s);
    CHECK(doubled.text() == "twice, on the heap-twice, on the heap-");
    CHECK(s.text() == "twice, on the heap-");
    vm::Value other = s;  // the two operands share one cell, held by nothing else
    const vm::Value moved = run(Builtin::string_concat, std::move(s), std::move(other));
    CHECK(moved.text() == "twice, on the heap-twice, on the heap-");
}

TEST_CASE("a 1000-step concat chain has the expected length and content") {
    const vm::CellRecycling recycling;
    vm::Value line = vm::make_string("");
    std::string expected;
    const void* cell = nullptr;
    for (int step = 0; step < 1000; ++step) {
        const std::string piece = std::to_string(step % 10);
        line = run(Builtin::string_concat, std::move(line), vm::make_string(piece));
        line = run(Builtin::string_concat, std::move(line), vm::make_string(","));
        expected += piece + ",";
        if (step == 0) {
            cell = line.cell();
        }
    }
    CHECK(line.text().size() == 2000U);
    CHECK(line.text() == expected);
    CHECK(line.cell() == cell);  // every step after the first appended in place
    // The benchmark's shape: the receiver is a local's copy, so each step's first
    // concat makes a new cell and the second appends to it in place.
    vm::Value shared = vm::make_string("");
    for (int step = 0; step < 1000; ++step) {
        vm::Value next = run(Builtin::string_concat, shared, vm::make_string(std::to_string(step % 10)));
        next = run(Builtin::string_concat, std::move(next), vm::make_string(","));
        shared = std::move(next);
    }
    CHECK(shared.text() == expected);
}

TEST_CASE("a released cell is reused empty, unshared and unpinned") {
    const vm::CellRecycling recycling;
    vm::Value list = vm::make_vector({number(1), number(2), number(3)});
    list.items_pinned()[0] = number(5);
    const void* list_cell = list.cell();
    list = vm::Value{};
    const vm::Value fresh = vm::make_single(ir::kSomeTag, number(8));
    if constexpr (kRecycling) {
        CHECK(fresh.cell() == list_cell);
    }
    REQUIRE(fresh.items().size() == 1U);
    CHECK(fresh.items()[0].integer() == 8);
    CHECK(fresh.cell_refs() == 1U);
    CHECK_FALSE(fresh.cell_pinned());
    vm::Value text = vm::make_string("a released text, long enough for the heap");
    const void* text_cell = text.cell();
    text = vm::Value{};
    const vm::Value reused = vm::make_string("ab");
    if constexpr (kRecycling) {
        CHECK(reused.cell() == text_cell);
    }
    CHECK(reused.text() == "ab");
    CHECK(reused.cell_refs() == 1U);
}

TEST_CASE("struct, variant, list and string values made after many releases hold only their new contents") {
    const vm::CellRecycling recycling;
    for (int round = 0; round < 300; ++round) {
        const vm::Value nested = vm::make_vector(
            {vm::make_vector({vm::make_string("inner, long enough " + std::to_string(round)),
                              number(round)}),
             vm::make_aggregate(0, {number(1), number(2), number(3), number(4)})});
        const vm::Value some = vm::make_some(vm::make_string("payload, long enough for the heap"));
        const vm::Value text = vm::make_string(std::string(40 + static_cast<std::size_t>(round % 7), 'x'));
    }
    std::vector<vm::Value> fields{number(7), vm::make_string("y")};
    const vm::Value point = vm::make_aggregate_from(0, fields);  // make_struct's path
    REQUIRE(point.items().size() == 2U);
    CHECK(point.items()[0].integer() == 7);
    CHECK(point.items()[1].text() == "y");
    CHECK((point.cell_refs() == 1U && !point.cell_pinned()));
    const vm::Value variant = vm::make_single(3, number(9));  // make_variant's path
    REQUIRE(variant.items().size() == 1U);
    CHECK((variant.tag() == 3U && variant.items()[0].integer() == 9));
    const vm::Value list = vm::make_vector({number(1)});
    REQUIRE(list.items().size() == 1U);
    CHECK(list.items()[0].integer() == 1);
    const vm::Value text = vm::make_string("ab");
    CHECK(text.text() == "ab");
    CHECK(vm::make_text("c", "d").text() == "cd");
    vm::Value empty_list = vm::make_vector({});
    CHECK(empty_list.cell() == nullptr);
    CHECK(empty_list.items_mut().empty());  // the cell it gets now holds no items
    vm::Value empty_text = vm::make_string("");
    CHECK(empty_text.text_mut().empty());
}

TEST_CASE("nested lists released and reused hold only their new elements") {
    const vm::CellRecycling recycling;
    for (int round = 0; round < 200; ++round) {
        vm::Value grid = vm::make_vector({});
        std::vector<vm::Value>& rows = grid.items_mut();
        for (int r = 0; r < 4; ++r) {
            vm::Value row = vm::make_vector({});
            for (int c = 0; c <= (round + r) % 5; ++c) {
                row.items_mut().push_back(vm::make_string(
                    std::to_string(round) + ":" + std::to_string(r) + ":" + std::to_string(c)));
            }
            rows.push_back(std::move(row));
        }
        for (int r = 0; r < 4; ++r) {
            const std::vector<vm::Value>& row = rows[static_cast<std::size_t>(r)].items();
            REQUIRE(row.size() == static_cast<std::size_t>((round + r) % 5 + 1));
            for (std::size_t c = 0; c < row.size(); ++c) {
                CHECK(row[c].text() ==
                      std::to_string(round) + ":" + std::to_string(r) + ":" + std::to_string(c));
            }
        }
    }  // each grid goes: its rows, then their strings, are listed for the next round
}

TEST_CASE("the lists keep at most AZRI_VM_CELL_CACHE cells; values made past that are whole") {
    const vm::CellRecycling recycling;
    const std::size_t count = vm::kCellCache + 16;
    {
        std::vector<vm::Value> many;
        for (std::size_t i = 0; i < count; ++i) {
            many.push_back(vm::make_vector(
                {number(static_cast<std::int64_t>(i)), vm::make_string("element " + std::to_string(i))}));
        }
    }
    std::vector<vm::Value> again;
    for (std::size_t i = 0; i < count; ++i) {
        again.push_back(vm::make_single(1, number(static_cast<std::int64_t>(2 * i))));
    }
    for (std::size_t i = 0; i < count; ++i) {
        REQUIRE(again[i].items().size() == 1U);
        CHECK(again[i].items()[0].integer() == static_cast<std::int64_t>(2 * i));
    }
}

TEST_CASE("a cell whose buffer is over AZRI_VM_CELL_CACHE_BYTES is freed, not kept") {
    const vm::CellRecycling recycling;
    vm::Value small = vm::make_string("small, but on the heap: over sixteen bytes");
    vm::Value large = vm::make_string(std::string(vm::kCellCacheBytes + 1, 'z'));
    const void* small_cell = small.cell();
    small = vm::Value{};  // listed
    large = vm::Value{};  // over the limit: deleted, so not on top of the list
    const vm::Value next = vm::make_string("next");
    if constexpr (kRecycling) {
        CHECK(next.cell() == small_cell);
    }
    CHECK(next.text() == "next");
}

namespace {

std::atomic<bool> late_release_done{false};

// Made on a thread before that thread's cell lists, so destroyed after them at
// thread exit: its own releases, and a CellRecycling opened in its destructor,
// find the lists gone and take new and delete directly, never the dead lists.
struct LateRelease {
    vm::Value held = vm::make_vector({vm::make_string("held until thread exit, on the heap")});

    LateRelease() = default;
    LateRelease(const LateRelease&) = delete;
    LateRelease& operator=(const LateRelease&) = delete;
    ~LateRelease() {
        const vm::CellRecycling recycling;
        vm::Value made = vm::make_vector({vm::make_string("made during thread exit, on the heap")});
        made = vm::Value{};
        const vm::Value again = vm::make_single(ir::kSomeTag, vm::make_string("again"));
        late_release_done.store(again.items()[0].text() == "again");
    }
};

}  // namespace

TEST_CASE("a release during thread exit, after the thread's lists are gone, does not crash") {
    late_release_done.store(false);
    std::atomic<bool> replaced{false};
    // No doctest assertion runs on the worker: it only records what it saw.
    std::thread worker([&replaced] {
        thread_local LateRelease late;  // constructed here, before the lists
        const vm::CellRecycling recycling;  // makes this thread's lists, after `late`
        for (int round = 0; round < 50; ++round) {
            const vm::Value churn = vm::make_some(vm::make_string("churn, long enough for the heap"));
        }
        late.held = vm::make_vector({vm::make_string("replaced inside the run")});
        replaced.store(late.held.items().size() == 1U &&
                       late.held.items()[0].text() == "replaced inside the run");
    });
    worker.join();
    CHECK(replaced.load());
    CHECK(late_release_done.load());
}

// Outside a CellRecycling no cell is listed, and a thread's lists are destroyed
// before the statics, so a static Value released at exit is a plain delete.
TEST_CASE("a static Value made during a run is released at exit as a plain delete") {
    static vm::Value survivor;
    {
        const vm::CellRecycling recycling;
        vm::Value released = vm::make_string("recycled, long enough for the heap");
        released = vm::Value{};
        survivor = vm::make_vector({vm::make_string("kept until exit")});
    }
    REQUIRE(survivor.items().size() == 1U);
    CHECK(survivor.items()[0].text() == "kept until exit");
}

namespace {

struct Ran {
    int code = -1;
    std::string out;
    std::string err;
};

// `azri run alloc.azr` on the lines of a program, read from memory.
Ran azri_run(std::initializer_list<std::string_view> lines) {
    std::string text;
    for (const std::string_view line : lines) {
        text += line;
        text += '\n';
    }
    const azri::SourceFile source("alloc.azr", text);
    std::ostringstream out;
    std::ostringstream err;
    const int code = azri::run_command(azri::Command::run, source, {}, false, out, err);
    return Ran{code, out.str(), err.str()};
}

}  // namespace

TEST_CASE("azri run: a concat chain, then slices and trim of it, print as before") {
    const Ran ran = azri_run({
        "module Alloc",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout",
        "{",
        "    let mut line: String = \"\"",
        "    let mut j: Int64 = 0",
        "    while j < 1000 {",
        "        line = line.concat(other: (j % 10).to_string()).concat(other: \",\")",
        "        j = j + 1",
        "    }",
        "    let head: String = line.slice(start: 0, end: 20)",
        "    let padded: String = \"  \".concat(other: head).concat(other: \"  \")",
        "    print(text: line.length().to_string())",
        "    print(text: head)",
        "    print(text: padded.trim())",
        "    print(text: line.slice(start: 1990, end: 2000))",
        "    print(text: line.slice(start: 0, end: 4))",
        "    return ExitCode.Success",
        "}",
    });
    CAPTURE(ran.err);
    CHECK(ran.code == 0);
    CHECK(ran.out == "2000\n0,1,2,3,4,5,6,7,8,9,\n0,1,2,3,4,5,6,7,8,9,\n5,6,7,8,9,\n0,1,\n");
}

TEST_CASE("azri run: structs, lists, nested lists and options made over many releases") {
    const Ran ran = azri_run({
        "module Alloc",
        "",
        "struct Point { x: Int64, y: Int64 }",
        "",
        "fn build(count: Int64) -> List<Point>",
        "effects: none",
        "{",
        "    let mut points: List<Point> = List<Point>.empty()",
        "    let mut i: Int64 = 0",
        "    while i < count {",
        "        points.add(item: Point { x: i, y: i * 2 })",
        "        i = i + 1",
        "    }",
        "    return points",
        "}",
        "",
        "fn total(points: Ref<List<Point>>) -> Int64",
        "effects: none",
        "{",
        "    let mut sum: Int64 = 0",
        "    let mut k: Int64 = 0",
        "    while k < points.length() {",
        "        let p: Point = points[k]",
        "        sum = sum + p.x + p.y",
        "        k = k + 1",
        "    }",
        "    return sum",
        "}",
        "",
        "fn grid_text(round: Int64) -> String",
        "effects: none",
        "{",
        "    let mut grid: List<List<String>> = List<List<String>>.empty()",
        "    let mut r: Int64 = 0",
        "    while r < 3 {",
        "        let mut row: List<String> = List<String>.empty()",
        "        let mut c: Int64 = 0",
        "        while c <= ((round + r) % 4) {",
        "            row.add(item: c.to_string())",
        "            c = c + 1",
        "        }",
        "        grid.add(item: move row)",
        "        r = r + 1",
        "    }",
        "    return grid[0].join(separator: \",\").concat(other: \"|\").concat(other: grid[2].join(separator: \",\"))",
        "}",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout",
        "{",
        "    let mut checksum: Int64 = 0",
        "    let mut round: Int64 = 0",
        "    while round < 200 {",
        "        let points: List<Point> = build(count: round % 7 + 1)",
        "        checksum = checksum + total(points: ref points) + points.length()",
        "        let parsed: Option<Int64> = round.to_string().to_int64()",
        "        if parsed.is_some() {",
        "            checksum = checksum + 1",
        "        }",
        "        round = round + 1",
        "    }",
        "    print(text: checksum.to_string())",
        "    print(text: grid_text(round: 0))",
        "    print(text: grid_text(round: 5))",
        "    return ExitCode.Success",
        "}",
    });
    std::int64_t checksum = 0;
    for (std::int64_t round = 0; round < 200; ++round) {
        const std::int64_t count = round % 7 + 1;
        checksum += 3 * count * (count - 1) / 2 + count + 1;  // sum of x + y = 3i, length, Some
    }
    CAPTURE(ran.err);
    CHECK(ran.code == 0);
    CHECK(ran.out == std::to_string(checksum) + "\n0|0,1,2\n0,1|0,1,2,3\n");
}
