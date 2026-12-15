// VM-9: copy on write (the Value class comment in src/azri/vm_value.hpp). A copy
// of a string, aggregate, vector or dictionary shares its cell, observed through
// the test observers cell(), cell_refs() and cell_pinned(), and a write to either
// side clones the cell first, so value semantics are unchanged: first on Values
// directly, then through hand-built ir run by run_module (a whole List or
// Dictionary held in a second local, which no source program can make: neither is
// a copy type, reference §4.3), then through `azri run` programs.
//
// Frees are counted by this test binary, not by the VM: it replaces the global
// operator new and delete (malloc and free underneath), and its operator delete
// reports every freed pointer to the FreeWatch below, so the VM's free path
// carries no observer. The count is per test binary rather than per Machine: a
// Value does not know a Machine, and RunHooks (vm.hpp) is outside this card.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <new>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <doctest.h>

#include "azri/cli.hpp"
#include "azri/ir.hpp"
#include "azri/source.hpp"
#include "azri/vm.hpp"

namespace {

// The cells a FreeWatch watches and how often each was freed. Atomic: other test
// cases of this binary may allocate and free on their own threads.
constexpr std::size_t kWatchSlots = 8;
std::atomic<const void*> watched_cells[kWatchSlots];
std::atomic<int> cell_frees[kWatchSlots];
std::atomic<bool> watch_taken[kWatchSlots];

// Counts the free of a watched pointer once and stops watching it: a later
// allocation may reuse the address, and its free is not the cell's.
void note_free(const void* pointer) noexcept {
    if (pointer == nullptr) {
        return;
    }
    for (std::size_t slot = 0; slot < kWatchSlots; ++slot) {
        const void* expected = pointer;
        if (watched_cells[slot].load(std::memory_order_relaxed) == pointer &&
            watched_cells[slot].compare_exchange_strong(expected, nullptr)) {
            cell_frees[slot].fetch_add(1);
        }
    }
}

void* allocate(std::size_t size) noexcept {
    return std::malloc(size == 0 ? 1 : size);
}

void release(void* block) noexcept {
    note_free(block);
    std::free(block);
}

}  // namespace

// Every form is replaced, so each allocation and its free meet the same malloc and
// free (a sanitizer build sees no mismatch); the aligned forms keep their pairs.
void* operator new(std::size_t size) {
    if (void* block = allocate(size)) {
        return block;
    }
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void* operator new(std::size_t size, const std::nothrow_t&) noexcept { return allocate(size); }
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept { return allocate(size); }
void operator delete(void* block) noexcept { release(block); }
void operator delete[](void* block) noexcept { release(block); }
void operator delete(void* block, std::size_t) noexcept { release(block); }
void operator delete[](void* block, std::size_t) noexcept { release(block); }
void operator delete(void* block, const std::nothrow_t&) noexcept { release(block); }
void operator delete[](void* block, const std::nothrow_t&) noexcept { release(block); }

namespace {

namespace ir = azri::ir;
namespace vm = azri::vm_detail;

// Watches one cell (Value::cell()): frees() is how often it was freed since.
class FreeWatch {
public:
    explicit FreeWatch(const void* cell) : slot_(take_slot()) {
        cell_frees[slot_].store(0);
        watched_cells[slot_].store(cell);
    }
    FreeWatch(const FreeWatch&) = delete;
    FreeWatch& operator=(const FreeWatch&) = delete;
    ~FreeWatch() {
        watched_cells[slot_].store(nullptr);
        watch_taken[slot_].store(false);
    }
    int frees() const { return cell_frees[slot_].load(); }

private:
    static std::size_t take_slot() {
        for (std::size_t slot = 0; slot < kWatchSlots; ++slot) {
            bool expected = false;
            if (watch_taken[slot].compare_exchange_strong(expected, true)) {
                return slot;
            }
        }
        throw std::logic_error("FreeWatch: all watch slots are taken");
    }

    std::size_t slot_;
};

vm::Value number(std::int64_t value) {
    return vm::make_signed(ir::Num::int64, value);
}

void set_entry(vm::Value& dictionary, std::string key, std::int64_t value) {  // d[key] = value
    std::vector<vm::Value> stack{vm::make_address(&dictionary), vm::make_string(std::move(key)),
                                 number(value)};
    vm::collection_builtin(ir::make_builtin(ir::Builtin::dictionary_set, azri::Span{}), stack);
}

std::int64_t entry_of(const vm::Value& dictionary, std::string key) {  // d[key]
    return vm::dictionary_entry(dictionary, vm::make_string(std::move(key)), azri::Span{})
        .integer();
}

std::vector<std::string> keys_of(const vm::Value& dictionary) {  // d.keys()
    std::vector<vm::Value> stack{dictionary};
    const vm::Value keys =
        vm::collection_builtin(ir::make_builtin(ir::Builtin::dictionary_keys, azri::Span{}), stack);
    std::vector<std::string> out;
    for (const vm::Value& key : keys.items()) {
        out.push_back(key.text());
    }
    return out;
}

}  // namespace

TEST_CASE("a String copy shares its cell until one side is written") {
    vm::Value original = vm::make_string("abc");
    vm::Value copy = original;
    CHECK(copy.cell() == original.cell());
    CHECK(original.cell_refs() == 2U);
    copy.text_mut() += "d";
    CHECK(copy.cell() != original.cell());
    CHECK((original.cell_refs() == 1U && copy.cell_refs() == 1U));
    CHECK(original.text() == "abc");
    CHECK(copy.text() == "abcd");
    const vm::Value second = original;
    original.text_mut() += "e";
    CHECK(original.text() == "abce");
    CHECK(second.text() == "abc");
    CHECK(copy.text() == "abcd");
    const void* own = original.cell();
    original.text_mut() += "f";  // unshared now: written in place
    CHECK(original.cell() == own);
    CHECK(original.text() == "abcef");
}

TEST_CASE("an aggregate copy shares its cell; a write to either side clones it") {
    vm::Value original = vm::make_aggregate(0, {number(1), vm::make_string("x")});
    vm::Value copy = original;
    CHECK(copy.cell() == original.cell());
    copy.items_mut()[0] = number(5);
    CHECK(copy.cell() != original.cell());
    CHECK(original.items()[0].integer() == 1);
    CHECK(copy.items()[0].integer() == 5);
    // The clone's fields share their own cells until written.
    CHECK(copy.items()[1].cell() == original.items()[1].cell());
    original.items_mut()[1].text_mut() = "y";
    CHECK(original.items()[1].text() == "y");
    CHECK(copy.items()[1].text() == "x");
    CHECK((original.tag() == 0U && copy.tag() == 0U));
}

TEST_CASE("a nested write to a copied List of Lists leaves the original untouched at every level") {
    vm::Value rows = vm::make_vector({vm::make_vector({vm::make_string("a"), vm::make_string("b")}),
                                      vm::make_vector({vm::make_string("c")})});
    vm::Value rows_copy = rows;
    CHECK(rows_copy.cell() == rows.cell());
    rows_copy.items_mut()[0].items_mut()[1].text_mut() += "z";  // rows_copy[0][1] += "z"
    CHECK(rows.items()[0].items()[1].text() == "b");
    CHECK(rows_copy.items()[0].items()[1].text() == "bz");
    CHECK(rows_copy.cell() != rows.cell());
    CHECK(rows_copy.items()[0].cell() != rows.items()[0].cell());
    // Only the path to the write was cloned: the rest is still shared.
    CHECK(rows_copy.items()[0].items()[0].cell() == rows.items()[0].items()[0].cell());
    CHECK(rows_copy.items()[1].cell() == rows.items()[1].cell());
    CHECK(rows.items()[1].cell_refs() == 2U);
    rows.items_mut()[1].items_mut().push_back(vm::make_string("d"));
    CHECK(rows.items()[1].items().size() == 2U);
    CHECK(rows_copy.items()[1].items().size() == 1U);
    CHECK(rows_copy.items()[0].items()[0].text() == "a");
}

TEST_CASE("a Dictionary copied into another variable, then inserted into: the other keeps its keys") {
    vm::Value scores = vm::make_dictionary();
    set_entry(scores, "a", 1);
    set_entry(scores, "b", 2);
    vm::Value saved = scores;  // let saved = scores
    CHECK(saved.cell() == scores.cell());
    CHECK(scores.cell_refs() == 2U);
    set_entry(scores, "c", 3);  // an insert into the original
    CHECK(saved.cell() != scores.cell());
    CHECK((saved.cell_refs() == 1U && scores.cell_refs() == 1U));
    CHECK(keys_of(saved) == std::vector<std::string>{"a", "b"});
    CHECK(keys_of(scores) == std::vector<std::string>{"a", "b", "c"});
    set_entry(saved, "a", 9);  // then a write to the copy
    CHECK((entry_of(saved, "a") == 9 && entry_of(saved, "b") == 2));
    CHECK_THROWS_AS(entry_of(saved, "c"), vm::Panic);
    CHECK(entry_of(scores, "a") == 1);
    CHECK(entry_of(scores, "c") == 3);
}

TEST_CASE("a List copied into another variable, then appended to: the other keeps its items") {
    vm::Value list = vm::make_vector({vm::make_string("x"), vm::make_string("y")});
    vm::Value copy = list;  // let copy = list
    CHECK(copy.cell() == list.cell());
    CHECK(list.cell_refs() == 2U);
    copy.items_mut().push_back(vm::make_string("z"));  // copy.add(item: "z")
    CHECK(copy.cell() != list.cell());
    CHECK((list.cell_refs() == 1U && copy.cell_refs() == 1U));
    REQUIRE(list.items().size() == 2U);
    CHECK((list.items()[0].text() == "x" && list.items()[1].text() == "y"));
    REQUIRE(copy.items().size() == 3U);
    CHECK(copy.items()[2].text() == "z");
    const vm::Value later = list;  // the other way round: append to the original
    list.items_mut().push_back(vm::make_string("w"));
    CHECK(later.cell() != list.cell());
    CHECK(later.items().size() == 2U);
    CHECK(list.items()[2].text() == "w");
}

namespace {

// `value` holds a cell and two more copies share it: the cell is freed when the
// last of the three goes, not before, and once.
void check_last_release_frees(vm::Value value) {
    const void* cell = value.cell();
    REQUIRE(cell != nullptr);
    const FreeWatch watch(cell);
    {
        const vm::Value first = std::move(value);
        {
            const vm::Value second = first;
            const vm::Value third = second;
            CHECK(third.cell() == cell);
            CHECK(first.cell_refs() == 3U);
        }
        CHECK(first.cell_refs() == 1U);
        CHECK(watch.frees() == 0);
    }
    CHECK(watch.frees() == 1);
}

}  // namespace

TEST_CASE("the last release frees a String, aggregate, List or Dictionary cell, once") {
    check_last_release_frees(vm::make_string("shared"));
    check_last_release_frees(vm::make_aggregate(0, {number(1), vm::make_string("x")}));
    check_last_release_frees(vm::make_vector({number(1), number(2)}));
    vm::Value dictionary = vm::make_dictionary();
    set_entry(dictionary, "a", 1);
    check_last_release_frees(std::move(dictionary));
}

TEST_CASE("a write to a shared cell frees nothing; each cell goes with its last holder") {
    // A List holding a String and a Dictionary; a write to a copy of each clones
    // the outer cell only, and the String stays shared until its last holder goes.
    std::optional<vm::Value> list{vm::make_vector({vm::make_string("item")})};
    std::optional<vm::Value> dictionary{vm::make_dictionary()};
    set_entry(*dictionary, "k", 1);
    std::optional<vm::Value> list_copy{*list};
    std::optional<vm::Value> dictionary_copy{*dictionary};
    const FreeWatch text(list->items()[0].cell());
    const FreeWatch list_cell(list->cell());
    const FreeWatch dictionary_cell(dictionary->cell());
    list_copy->items_mut().push_back(list->items()[0]);
    set_entry(*dictionary_copy, "m", 2);
    const FreeWatch list_clone(list_copy->cell());
    const FreeWatch dictionary_clone(dictionary_copy->cell());
    CHECK((text.frees() == 0 && list_cell.frees() == 0 && dictionary_cell.frees() == 0));
    CHECK((list->cell_refs() == 1U && dictionary->cell_refs() == 1U));
    list.reset();
    dictionary.reset();
    CHECK((list_cell.frees() == 1 && dictionary_cell.frees() == 1));
    CHECK((list_clone.frees() == 0 && dictionary_clone.frees() == 0 && text.frees() == 0));
    CHECK(list_copy->items()[0].cell_refs() == 2U);
    list_copy.reset();
    dictionary_copy.reset();
    CHECK((list_clone.frees() == 1 && dictionary_clone.frees() == 1 && text.frees() == 1));
}

TEST_CASE("a box copy still shares its referent; a copy of the referent does not") {
    const vm::Value shared = vm::make_box(vm::make_string("hi"));
    const void* text_cell = shared.boxed().cell();
    CHECK(shared.cell_refs() == 1U);
    vm::Value handle = shared;  // `second = first.clone()` on a Shared<String>
    CHECK(handle.cell() == shared.cell());  // one box cell, no deep copy
    CHECK(shared.cell_refs() == 2U);
    CHECK(handle.boxed().cell() == text_cell);  // so one referent String
    CHECK(shared.boxed().cell_refs() == 1U);    // held by the box cell alone
    const vm::Value referent = shared.boxed();  // a String copy: it shares the cell
    CHECK(referent.cell() == text_cell);
    CHECK(shared.boxed().cell_refs() == 2U);
    handle.boxed_mut().text_mut() += "!";
    CHECK(shared.boxed().text() == "hi!");  // the handles share one referent
    CHECK(referent.text() == "hi");         // the copied String does not see the write
    // A List referent: an add through one handle is seen through the other.
    const vm::Value list_box = vm::make_box(vm::make_vector({number(1)}));
    vm::Value list_handle = list_box;
    CHECK(list_box.cell_refs() == 2U);
    list_handle.boxed_mut().items_mut().push_back(number(2));
    CHECK(list_box.boxed().items().size() == 2U);
    CHECK(list_handle.boxed().cell() == list_box.boxed().cell());
}

TEST_CASE("a pinned List is never shared: a later copy gets its own cell") {
    vm::Value list = vm::make_vector({number(1), number(2)});
    const vm::Value early = list;
    CHECK(early.cell() == list.cell());
    list.items_pinned()[0] = number(7);  // clones away from `early`, then pins
    CHECK(list.cell_pinned());
    CHECK_FALSE(early.cell_pinned());
    CHECK(early.items()[0].integer() == 1);
    const vm::Value late = list;
    CHECK(late.cell() != list.cell());
    CHECK((list.cell_refs() == 1U && late.cell_refs() == 1U));
    CHECK_FALSE(late.cell_pinned());
    CHECK(late.items()[0].integer() == 7);
}

TEST_CASE("take_item moves out of an unshared cell and copies out of a shared one") {
    vm::Value some = vm::make_some(vm::make_string("payload"));
    const vm::Value kept = some;
    const vm::Value taken = some.take_item(0);
    CHECK(kept.items()[0].text() == "payload");
    CHECK(taken.cell() == kept.items()[0].cell());
    vm::Value alone = vm::make_some(vm::make_string("solo"));
    const void* text_cell = alone.items()[0].cell();
    const vm::Value moved = alone.take_item(0);
    CHECK(moved.cell() == text_cell);
    CHECK(alone.items()[0].kind() == vm::Value::Kind::unit);
}

namespace {

using ir::Builtin;
using ir::Op;

ir::Instruction at(Op code, std::uint32_t operand) {
    return ir::make_operand(code, operand);
}

ir::Instruction i64(std::int64_t value) {
    return ir::push_int(ir::Num::int64, value);
}

ir::Instruction call_builtin(Builtin which) {
    return ir::make_builtin(which, azri::Span{});
}

// Appends `head` and prints the value it leaves: a String as it is, else its to_string.
void print(std::vector<ir::Instruction>& code, std::initializer_list<ir::Instruction> head,
           bool text = false) {
    code.insert(code.end(), head);
    if (!text) {
        code.push_back(call_builtin(Builtin::to_string));
    }
    code.push_back(call_builtin(Builtin::print));
    code.push_back(ir::make(Op::pop));
}

// Runs `entry main` (`body`, then ExitCode.Success) and `callees` after it, once in
// the uncounted loop and once in the counted one (a step limit set): both decode
// the functions and classify their addresses, and must print the same.
std::string run_ir(std::vector<ir::Instruction> body, std::vector<ir::Local> locals,
                   std::vector<ir::Function> callees = {}) {
    body.push_back(ir::make_variant(ir::kExitSuccessTag, false));
    body.push_back(ir::make(Op::ret));
    ir::Module module;
    module.path = "cow.azr";
    module.text = "cow\n";
    ir::Function& entry = module.functions.emplace_back();
    entry.name = "main";
    entry.locals = std::move(locals);
    entry.result = ir::make_type(ir::TypeKind::exit_code);
    entry.code = std::move(body);
    for (ir::Function& callee : callees) {
        module.functions.push_back(std::move(callee));
    }
    module.entry = 0;
    std::vector<std::string> printed;
    for (const std::uint64_t limit : {std::uint64_t{0}, std::uint64_t{1000000}}) {
        azri::RunHooks hooks;
        hooks.step_limit = limit;
        std::ostringstream out;
        std::ostringstream err;
        const azri::RunResult result = azri::run_module(module, {}, out, err, hooks);
        const std::string errors = err.str();
        CAPTURE(errors);
        CHECK(result.exit_code == 0);
        printed.push_back(out.str());
    }
    CHECK(printed[0] == printed[1]);
    return printed[0];
}

const ir::Type kInt64 = ir::make_type(ir::TypeKind::int64);
const ir::Type kString = ir::make_type(ir::TypeKind::string);

}  // namespace

// fn bump(items: Mut<List<Int64>>) { items[1] = items[0] + 10; items[0] = 99;
// items.add(item: 7) }: the first store's right side reads another place, so its
// address takes the pinned path; the second is a plain store (vm.cpp AddressUse).
TEST_CASE("ir: a Mut<List<Int64>> parameter writes a List whose whole copy another local holds") {
    const ir::Type list = ir::make_type(ir::TypeKind::vector, {kInt64});
    ir::Function bump;
    bump.name = "bump";
    bump.param_count = 1;
    bump.locals = {{"items", ir::make_type(ir::TypeKind::mut, {list})}};
    bump.result = ir::make_type(ir::TypeKind::unit);
    bump.code = {at(Op::load_local, 0), i64(1), ir::make(Op::addr_index), at(Op::load_local, 0),
                 i64(0), ir::make(Op::addr_index), ir::make(Op::load), i64(10),
                 ir::make_num(Op::add, ir::Num::int64, azri::Span{}), ir::make(Op::store),
                 at(Op::load_local, 0), i64(0), ir::make(Op::addr_index), i64(99),
                 ir::make(Op::store), at(Op::load_local, 0), i64(7),
                 call_builtin(Builtin::vector_push), ir::make(Op::pop), ir::make(Op::push_unit),
                 ir::make(Op::ret)};
    std::vector<ir::Instruction> body{call_builtin(Builtin::vector_empty), at(Op::bind_local, 0)};
    for (const std::int64_t value : {1, 2}) {
        body.insert(body.end(), {at(Op::addr_local, 0), i64(value),
                                 call_builtin(Builtin::vector_push), ir::make(Op::pop)});
    }
    body.insert(body.end(), {at(Op::load_local, 0), at(Op::bind_local, 1),  // snapshot = points
                             at(Op::addr_local, 0), ir::make_operand(Op::call, 1),
                             ir::make(Op::pop),  // bump(items: mut points)
                             at(Op::load_local, 0), at(Op::bind_local, 2),  // later = points
                             at(Op::addr_local, 0), i64(0), ir::make(Op::addr_index), i64(5),
                             ir::make(Op::store)});  // points[0] = 5
    for (const std::uint32_t local : {1U, 0U, 2U}) {
        for (const std::int64_t index : {0, 1}) {
            print(body, {at(Op::addr_local, local), i64(index), ir::make(Op::addr_index),
                         ir::make(Op::load)});
        }
        print(body, {at(Op::addr_local, local), call_builtin(Builtin::vector_length)});
    }
    CHECK(run_ir(body, {{"points", list}, {"snapshot", list}, {"later", list}}, {bump}) ==
          "1\n2\n2\n5\n11\n3\n99\n11\n3\n");
}

TEST_CASE("ir: a List and a Dictionary held whole by a second local, then changed, stay apart") {
    const ir::Type names = ir::make_type(ir::TypeKind::vector, {kString});
    const ir::Type scores = ir::make_type(ir::TypeKind::dictionary, {kString, kInt64});
    const auto push = [](std::uint32_t local, std::string item) {
        return std::vector<ir::Instruction>{at(Op::addr_local, local), ir::push_string(item),
                                            call_builtin(Builtin::vector_push), ir::make(Op::pop)};
    };
    const auto put = [](std::uint32_t local, std::string key, std::int64_t value) {
        return std::vector<ir::Instruction>{at(Op::addr_local, local), ir::push_string(key),
                                            i64(value), call_builtin(Builtin::dictionary_set),
                                            ir::make(Op::pop)};
    };
    std::vector<ir::Instruction> body{call_builtin(Builtin::vector_empty), at(Op::bind_local, 0),
                                      call_builtin(Builtin::dictionary_empty),
                                      at(Op::bind_local, 2)};
    const std::vector<std::vector<ir::Instruction>> steps{
        push(0, "x"), {at(Op::load_local, 0), at(Op::bind_local, 1)},  // copy = names
        push(1, "y"), push(0, "z"), put(2, "a", 1),
        {at(Op::load_local, 2), at(Op::bind_local, 3)},  // right = left
        put(3, "b", 2), put(2, "a", 9)};
    for (const std::vector<ir::Instruction>& step : steps) {
        body.insert(body.end(), step.begin(), step.end());
    }
    for (const std::uint32_t local : {0U, 1U}) {
        print(body, {at(Op::addr_local, local), call_builtin(Builtin::vector_length)});
        print(body, {at(Op::addr_local, local), i64(1), ir::make(Op::addr_index),
                     ir::make(Op::load)}, true);
    }
    for (const std::uint32_t local : {2U, 3U}) {
        print(body, {at(Op::addr_local, local), call_builtin(Builtin::dictionary_length)});
        print(body, {at(Op::addr_local, local), ir::push_string("b"),
                     call_builtin(Builtin::dictionary_contains_key)});
        print(body, {at(Op::addr_local, local), ir::push_string("a"), ir::make(Op::addr_index),
                     ir::make(Op::load)});
    }
    CHECK(run_ir(body, {{"names", names}, {"copy", names}, {"left", scores}, {"right", scores}}) ==
          "2\nz\n2\ny\n1\nfalse\n9\n2\ntrue\n1\n");
}

// Two handles of one box (as `first.clone()` on a Shared<String> makes) see a
// write to the referent through either; a String copied out before it does not.
TEST_CASE("ir: a box holding a String shares its referent between handles") {
    const ir::Type handle = ir::make_type(ir::TypeKind::shared, {kString});
    std::vector<ir::Instruction> body{
        ir::push_string("hi"), ir::make(Op::make_box), at(Op::bind_local, 0),
        at(Op::load_local, 0), at(Op::bind_local, 1),  // second = first.clone()
        at(Op::addr_local, 0), ir::make(Op::deref), ir::make(Op::load),
        at(Op::bind_local, 2),  // before = first.value
        at(Op::addr_local, 1), ir::make(Op::deref), ir::push_string("changed"),
        ir::make(Op::store)};  // second.value = "changed"
    print(body, {at(Op::addr_local, 0), ir::make(Op::deref), ir::make(Op::load)}, true);
    print(body, {at(Op::load_local, 2)}, true);
    CHECK(run_ir(body, {{"first", handle}, {"second", handle}, {"before", kString}}) ==
          "changed\nhi\n");
}

namespace {

std::string program(std::initializer_list<std::string_view> lines) {
    std::string text;
    for (const std::string_view line : lines) {
        text += line;
        text += '\n';
    }
    return text;
}

struct Ran {
    int code = -1;
    std::string out;
    std::string err;
};

// `azri run cow.azr` on `text`, read from memory.
Ran azri_run(const std::string& text) {
    const azri::SourceFile source("cow.azr", text);
    std::ostringstream out;
    std::ostringstream err;
    const int code = azri::run_command(azri::Command::run, source, {}, false, out, err);
    return Ran{code, out.str(), err.str()};
}

}  // namespace

TEST_CASE("azri run: a struct passed by value and changed in the callee keeps the caller's") {
    const Ran ran = azri_run(program({
        "module Cow",
        "",
        "struct Point { x: Int64, y: Int64 }",
        "",
        "struct Segment { start: Point, stop: Point }",
        "",
        "fn stretch(segment: Segment) -> Int64",
        "effects: none",
        "{",
        "    let mut changed: Segment = segment",
        "    changed.start.x = changed.start.x + 100",
        "    changed.stop = Point { x: 7, y: 8 }",
        "    return changed.start.x + changed.stop.x",
        "}",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout",
        "{",
        "    let line: Segment = Segment { start: Point { x: 1, y: 2 }, stop: Point { x: 3, y: 4 } }",
        "    let total: Int64 = stretch(segment: line)",
        "    print(text: total.to_string())",
        "    print(text: line.start.x.to_string())",
        "    print(text: line.stop.x.to_string())",
        "    let mut twin: Segment = line",
        "    twin.start.y = 50",
        "    print(text: line.start.y.to_string())",
        "    print(text: twin.start.y.to_string())",
        "    return ExitCode.Success",
        "}",
    }));
    CAPTURE(ran.err);
    CHECK(ran.code == 0);
    CHECK(ran.out == "108\n1\n3\n2\n50\n");
}

// A List is not a copy type, so no source program copies one into another
// variable; the copies the VM makes of one are its operand reads (here `==`).
TEST_CASE("azri run: a List appended to after its operand copies keeps them apart") {
    const Ran ran = azri_run(program({
        "module Cow",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout",
        "{",
        "    let mut first: List<String> = List<String>.empty()",
        "    first.add(item: \"x\")",
        "    first.add(item: \"y\")",
        "    let mut second: List<String> = List<String>.empty()",
        "    second.add(item: \"x\")",
        "    second.add(item: \"y\")",
        "    let same_before: Bool = first == second",
        "    first.add(item: \"z\")",
        "    second[0] = \"w\"",
        "    let same_after: Bool = first == second",
        "    print(text: same_before.to_string())",
        "    print(text: same_after.to_string())",
        "    print(text: first.join(separator: \",\"))",
        "    print(text: second.join(separator: \",\"))",
        "    let mut grid: List<List<String>> = List<List<String>>.empty()",
        "    grid.add(item: move first)",
        "    grid.add(item: move second)",
        "    let same_rows: Bool = grid[0] == grid[1]",
        "    grid[0][1] = grid[0][1].concat(other: \"z\")",
        "    print(text: same_rows.to_string())",
        "    print(text: grid[0].join(separator: \",\"))",
        "    print(text: grid[1].join(separator: \",\"))",
        "    return ExitCode.Success",
        "}",
    }));
    CAPTURE(ran.err);
    CHECK(ran.code == 0);
    CHECK(ran.out == "true\nfalse\nx,y,z\nw,y\nfalse\nx,yz,z\nw,y\n");
}

TEST_CASE("azri run: a Dictionary insert after a copy, and keys copied out of it") {
    const Ran ran = azri_run(program({
        "module Cow",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout",
        "{",
        "    let mut left: Dictionary<String, Int64> = Dictionary<String, Int64>.empty()",
        "    left[\"a\"] = 1",
        "    left[\"b\"] = 2",
        "    let mut right: Dictionary<String, Int64> = Dictionary<String, Int64>.empty()",
        "    right[\"a\"] = 1",
        "    right[\"b\"] = 2",
        "    let same_before: Bool = left == right",
        "    left[\"c\"] = 3",
        "    right[\"a\"] = 7",
        "    let same_after: Bool = left == right",
        "    print(text: same_before.to_string())",
        "    print(text: same_after.to_string())",
        "    print(text: left.length().to_string())",
        "    print(text: right.length().to_string())",
        "    print(text: left[\"a\"].to_string())",
        "    print(text: right.contains_key(key: \"c\").to_string())",
        "    let mut names: List<String> = left.keys()",
        "    names.add(item: \"d\")",
        "    left[\"d\"] = 4",
        "    let removed: Option<Int64> = left.remove(key: \"b\")",
        "    let now: List<String> = left.keys()",
        "    print(text: removed.is_some().to_string())",
        "    print(text: names.join(separator: \",\"))",
        "    print(text: now.join(separator: \",\"))",
        "    return ExitCode.Success",
        "}",
    }));
    CAPTURE(ran.err);
    CHECK(ran.code == 0);
    CHECK(ran.out == "true\nfalse\n3\n2\n1\nfalse\ntrue\na,b,c,d\na,c,d\n");
}

TEST_CASE("azri run: a String built by repeated concat in a loop prints as before") {
    const Ran ran = azri_run(program({
        "module Cow",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout",
        "{",
        "    let piece: String = \"ab\"",
        "    let mut built: String = \"\"",
        "    let mut count: Int64 = 0",
        "    while count < 5 {",
        "        built = built.concat(other: piece)",
        "        print(text: built)",
        "        count = count + 1",
        "    }",
        "    let saved: String = built.clone()",
        "    built = built.concat(other: \"!\")",
        "    print(text: saved)",
        "    print(text: built)",
        "    print(text: built.length().to_string())",
        "    return ExitCode.Success",
        "}",
    }));
    CAPTURE(ran.err);
    CHECK(ran.code == 0);
    CHECK(ran.out ==
          "ab\nabab\nababab\nabababab\nababababab\nababababab\nababababab!\n11\n");
}

TEST_CASE("azri run: a Mut<List<T>> parameter writes elements copied out before the call") {
    const Ran ran = azri_run(program({
        "module Cow",
        "",
        "struct Point { x: Int64, y: Int64 }",
        "",
        "fn bump(items: Mut<List<Point>>) -> Unit",
        "effects: none",
        "{",
        "    items[0].x = 99",
        "    items[1] = Point { x: 5, y: 6 }",
        "}",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout",
        "{",
        "    let mut points: List<Point> = List<Point>.empty()",
        "    points.add(item: Point { x: 1, y: 2 })",
        "    points.add(item: Point { x: 3, y: 4 })",
        "    let first: Point = points[0]",
        "    let second: Point = points[1]",
        "    bump(items: mut points)",
        "    print(text: first.x.to_string())",
        "    print(text: second.x.to_string())",
        "    print(text: points[0].x.to_string())",
        "    print(text: points[0].y.to_string())",
        "    print(text: points[1].x.to_string())",
        "    return ExitCode.Success",
        "}",
    }));
    CAPTURE(ran.err);
    CHECK(ran.code == 0);
    CHECK(ran.out == "1\n3\n99\n2\n5\n");
}

TEST_CASE("azri run: a Shared box holding a String still shares its referent") {
    const Ran ran = azri_run(program({
        "module Cow",
        "",
        "struct Label { name: String }",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout",
        "{",
        "    let first: Shared<Label> = Shared<Label>.create(name: \"shared\")",
        "    let second: Shared<Label> = first.clone()",
        "    print(text: second.name)",
        "    print(text: first.name)",
        "    let mut owned: Own<Label> = Own<Label>.create(name: \"own\")",
        "    let before: String = owned.name.clone()",
        "    owned.name = \"changed\"",
        "    print(text: before)",
        "    print(text: owned.name)",
        "    return ExitCode.Success",
        "}",
    }));
    CAPTURE(ran.err);
    CHECK(ran.code == 0);
    CHECK(ran.out == "shared\nshared\nown\nchanged\n");
}

// Reference §5.6: a live Ref lets its root be read (so copied) and `ref`'d. The
// copy and the second `ref` must not move `pair` to a clone under `held`, so
// `held` still reads `pair.x` after `other` changes. A copy made after a Mut or
// Ref ends is independent of later writes.
TEST_CASE("azri run: a Ref into a struct survives a copy and a second ref; later copies are independent") {
    const Ran ran = azri_run(program({
        "module Cow",
        "",
        "struct Pair { x: Int64, y: Int64 }",
        "",
        "fn read_number(number: Ref<Int64>) -> Int64",
        "effects: none",
        "{",
        "    return number.value",
        "}",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout",
        "{",
        "    let pair: Pair = Pair { x: 1, y: 2 }",
        "    let held: Ref<Int64> = ref pair.x",
        "    let mut other: Pair = pair",
        "    let seen: Int64 = read_number(number: ref pair.y)",
        "    other.x = 99",
        "    print(text: held.value.to_string())",
        "    print(text: seen.to_string())",
        "    print(text: other.x.to_string())",
        "    let mut target: Pair = Pair { x: 10, y: 20 }",
        "    let writer: Mut<Int64> = mut target.x",
        "    writer.value = 11",
        "    let after: Pair = target",
        "    target.x = 12",
        "    print(text: after.x.to_string())",
        "    print(text: target.x.to_string())",
        "    let reader: Ref<Pair> = ref target",
        "    print(text: reader.y.to_string())",
        "    let later: Pair = target",
        "    target.y = 21",
        "    print(text: later.y.to_string())",
        "    print(text: target.y.to_string())",
        "    return ExitCode.Success",
        "}",
    }));
    CAPTURE(ran.err);
    CHECK(ran.code == 0);
    CHECK(ran.out == "1\n2\n99\n11\n12\n20\n20\n21\n");
}
