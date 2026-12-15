#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <doctest.h>

#include "azri/diag.hpp"
#include "azri/ir.hpp"
#include "azri/vm.hpp"
#include "azri/vm_value.hpp"

// VM-15: the explicit hot path. The Machine's own operand stack (OperandStack, raw
// base, top and end), the 32-bit Value header, and the call path that relocates
// arguments bitwise into the callee's slots, finds its Frame through the caller's
// link and returns a verified result where it lies. These cases check the stack on
// Values directly (reference counts across many reallocations), then calls near the
// AZ-P0009 limit, addresses into callers' locals while the stacks grow, destroy events
// with on_destroy set, and a panic deep in a call stack. Frees are not counted here:
// vm_cow_test.cpp owns this binary's operator new and delete, so a release shows as
// one reference fewer on a cell this test keeps a Value of (Value::cell_refs).
namespace {

namespace ir = azri::ir;
namespace vm = azri::vm_detail;
using ir::Builtin;
using ir::Op;

// The module text is 20 lines of ten bytes.
std::string source_text() {
    std::string text;
    for (int line = 0; line < 20; ++line) {
        text += "abcdefghij\n";
    }
    return text;
}

const ir::Type kInt64 = ir::make_type(ir::TypeKind::int64);
const ir::Type kString = ir::make_type(ir::TypeKind::string);
const ir::Type kUnit = ir::make_type(ir::TypeKind::unit);

ir::Instruction i64(std::int64_t value) {
    return ir::push_int(ir::Num::int64, value);
}

ir::Instruction text(std::string value) {
    return ir::push_string(std::move(value));
}

ir::Instruction slot(Op code, std::uint32_t index) {
    return ir::make_operand(code, index);
}

// An Int64 operator (add, sub, div, eq).
ir::Instruction op(Op code) {
    return ir::make_num(code, ir::Num::int64, {});
}

ir::Instruction call(std::uint32_t function) {
    return ir::make_operand(Op::call, function);
}

ir::Function function(std::string name, std::uint32_t params, std::vector<ir::Local> locals,
                      std::vector<ir::Instruction> code) {
    ir::Function out;
    out.name = std::move(name);
    out.param_count = params;
    out.locals = std::move(locals);
    out.result = kUnit;
    out.code = std::move(code);
    return out;
}

// `entry main`: runs `body`, then returns ExitCode.Success.
ir::Function main_function(std::vector<ir::Instruction> body, std::vector<ir::Local> locals = {}) {
    body.push_back(ir::make_variant(ir::kExitSuccessTag, false));
    body.push_back(ir::make(Op::ret));
    ir::Function out = function("main", 0, std::move(locals), std::move(body));
    out.result = ir::make_type(ir::TypeKind::exit_code);
    return out;
}

ir::Module module_of(std::vector<ir::Function> functions) {
    ir::Module module;
    module.path = "calc.azr";
    module.text = source_text();
    module.functions = std::move(functions);
    module.entry = 0;
    return module;
}

struct Outcome {
    azri::RunResult result;
    std::string out;
    std::string err;
};

Outcome run(const ir::Module& module, const azri::RunHooks& hooks = {}) {
    std::ostringstream out;
    std::ostringstream err;
    azri::RunResult result = azri::run_module(module, {}, out, err, hooks);
    return Outcome{std::move(result), out.str(), err.str()};
}

// The counted run loop: a step limit far above what the cases execute.
azri::RunHooks counted() {
    azri::RunHooks hooks;
    hooks.step_limit = 50'000'000;
    return hooks;
}

// Records each destroy event as "function.local".
azri::RunHooks tracing(std::vector<std::string>& trace) {
    azri::RunHooks hooks;
    hooks.on_destroy = [&trace](const azri::DestroyEvent& event) {
        trace.push_back(std::string(event.function) + "." + std::string(event.local));
    };
    return hooks;
}

// Prints the Int64 on top of the stack through to_string.
void print_top(std::vector<ir::Instruction>& code) {
    code.push_back(ir::make_builtin(Builtin::to_string));
    code.push_back(ir::make_builtin(Builtin::print));
    code.push_back(ir::make(Op::pop));
}

// The frames of a panic report: one "  at" line each.
std::size_t report_frames(const std::string& err) {
    std::size_t frames = 0;
    for (std::size_t at = err.find("\n  at "); at != std::string::npos;
         at = err.find("\n  at ", at + 1)) {
        ++frames;
    }
    return frames;
}

// fn countdown(n: Int64) -> Int64: 0 when n == 0, else n + countdown(n - 1). Each
// frame leaves n on the operand stack under its call, so the stack grows with depth.
ir::Function countdown() {
    return function("countdown", 1, {{"n", kInt64}},
                    {slot(Op::load_local, 0), i64(0), op(Op::eq),
                     ir::make_operand(Op::jump_if_false, 6), i64(0), ir::make(Op::ret),
                     slot(Op::load_local, 0), slot(Op::load_local, 0), i64(1), op(Op::sub),
                     call(1), op(Op::add), ir::make(Op::ret)});
}

// Whether the first `count` bytes of two Values are equal, byte for byte.
bool same_bytes(const vm::Value& left, const vm::Value& right, std::size_t count) {
    return std::memcmp(static_cast<const void*>(&left), static_cast<const void*>(&right),
                       count) == 0;
}

}  // namespace

TEST_CASE("a Value's header is one 32-bit word, so equal scalars have equal first 8 bytes") {
    static_assert(sizeof(vm::Value) == 16);
    static_assert(alignof(vm::Value) == 8);
    static_assert(vm::Value::payload_offset() == 8);
    // One copy is built over bytes that were 0xAB, the other over zeros: had the header
    // left padding bytes unwritten, the first 8 bytes would differ.
    const auto check = [](vm::Value (*make)(), std::size_t count) {
        alignas(vm::Value) unsigned char dirty[sizeof(vm::Value)];
        alignas(vm::Value) unsigned char clean[sizeof(vm::Value)] = {};
        std::memset(dirty, 0xAB, sizeof(dirty));
        vm::Value* left = ::new (static_cast<void*>(dirty)) vm::Value(make());
        vm::Value* right = ::new (static_cast<void*>(clean)) vm::Value(make());
        CHECK(same_bytes(*left, *right, count));
        left->~Value();
        right->~Value();
    };
    check([] { return vm::make_bool(true); }, 8);
    check([] { return vm::make_bool(false); }, 8);
    check([] { return vm::make_signed(ir::Num::int64, -42); }, 16);
    check([] { return vm::make_signed(ir::Num::int32, 7); }, 16);
    check([] { return vm::make_unsigned(9); }, 16);
    check([] { return vm::make_float(1.5); }, 16);
    check([] { return vm::make_unit(); }, 16);
    // A relocated Value is the same 16 bytes as its source.
    const vm::Value source = vm::make_signed(ir::Num::int64, 5);
    const vm::Value relocated(vm::Value::Relocate{}, source);
    CHECK(same_bytes(source, relocated, 16));
}

TEST_CASE("the operand stack keeps heap cells' counts across pushes, pops, drops and growth") {
    const vm::Value text = vm::make_string("an operand that owns a cell");
    std::vector<vm::Value> one;
    one.push_back(vm::make_signed(ir::Num::int64, 1));
    const vm::Value items = vm::make_vector(std::move(one));
    REQUIRE(text.cell_refs() == 1);
    REQUIRE(items.cell_refs() == 1);
    {
        vm::OperandStack stack;
        constexpr std::size_t kCount = 5000;  // from 64 Values: 7 reallocations at least
        std::size_t reallocations = 0;
        std::size_t capacity = stack.capacity();
        for (std::size_t index = 0; index < kCount; ++index) {
            stack.push(index % 2 == 0 ? text : items);
            if (stack.capacity() != capacity) {
                ++reallocations;
                capacity = stack.capacity();
            }
        }
        CHECK(reallocations >= 7);
        REQUIRE(stack.size() == kCount);
        // Growth relocated every Value without a copy or a release.
        CHECK(text.cell_refs() == 1 + kCount / 2);
        CHECK(items.cell_refs() == 1 + kCount / 2);
        bool shared = true;
        for (std::size_t index = 0; index < kCount; ++index) {
            shared = shared && stack[index].cell() == (index % 2 == 0 ? text : items).cell();
        }
        CHECK(shared);

        // pop hands its reference to the popped Value, which releases it when it goes.
        {
            const vm::Value top = stack.pop();
            CHECK(top.cell() == items.cell());
            CHECK(items.cell_refs() == 1 + kCount / 2);
        }
        CHECK(items.cell_refs() == kCount / 2);
        // drop releases one reference per Value: the top 100 are 50 of each.
        stack.drop(100);
        CHECK(text.cell_refs() == 1 + kCount / 2 - 50);
        CHECK(items.cell_refs() == kCount / 2 - 50);
        // truncate keeps the first 10: 5 of each.
        stack.truncate(10);
        CHECK(stack.size() == 10);
        CHECK(text.cell_refs() == 6);
        CHECK(items.cell_refs() == 6);

        // A scalar is dropped without a destructor; abandon leaves a relocated Value's
        // reference to its new owner.
        stack.push(vm::make_signed(ir::Num::int64, 3));
        stack.drop_scalar();
        {
            const vm::Value owner(vm::Value::Relocate{}, stack.back());
            stack.abandon(1);
            CHECK(items.cell_refs() == 6);
        }
        CHECK(items.cell_refs() == 5);

        // reserve makes room once; push_unchecked then never grows the buffer.
        stack.reserve(200);
        const std::size_t reserved = stack.capacity();
        for (int index = 0; index < 200; ++index) {
            stack.push_unchecked(vm::make_signed(ir::Num::int64, index));
        }
        CHECK(stack.capacity() == reserved);
        stack.drop(200);

        // Pushing a Value of the full buffer itself (dup) copies it before the growth.
        while (stack.size() < stack.capacity()) {
            stack.push(text);
        }
        const std::size_t full = stack.capacity();
        const std::size_t refs = text.cell_refs();
        stack.push(stack.back());
        CHECK(stack.capacity() > full);
        CHECK(stack.back().cell() == text.cell());
        CHECK(text.cell_refs() == refs + 1);
    }
    // The stack's destructor released every reference it still held.
    CHECK(text.cell_refs() == 1);
    CHECK(items.cell_refs() == 1);
}

TEST_CASE("an exception through a full operand stack releases every cell it held") {
    const vm::Value text = vm::make_string("held while a panic unwinds");
    const auto fill_and_throw = [&text] {
        vm::OperandStack stack;
        for (int index = 0; index < 3000; ++index) {
            stack.push(text);
        }
        throw std::runtime_error("unwinding");
    };
    CHECK_THROWS_AS(fill_and_throw(), std::runtime_error);
    CHECK(text.cell_refs() == 1);
}

TEST_CASE("recursion to the frame limit returns, one frame more raises AZ-P0009") {
    // main and countdown(9998) .. countdown(0): exactly 10,000 frames.
    std::vector<ir::Instruction> body{i64(9998), call(1)};
    print_top(body);
    const ir::Module deepest = module_of({main_function(std::move(body)), countdown()});
    for (const azri::RunHooks& hooks : {azri::RunHooks{}, counted()}) {
        const Outcome outcome = run(deepest, hooks);
        CHECK(outcome.result.exit_code == 0);
        CHECK(outcome.out == "49985001\n");
        CHECK(outcome.err.empty());
    }
    std::vector<std::string> trace;
    const Outcome traced = run(deepest, tracing(trace));
    CHECK(traced.out == "49985001\n");
    CHECK(trace.size() == 9999);  // one countdown.n per frame

    // countdown(9999) needs 10,001 frames: the call from the 10,000th panics.
    std::vector<ir::Instruction> over{i64(9999), call(1)};
    print_top(over);
    const ir::Module too_deep = module_of({main_function(std::move(over)), countdown()});
    for (const azri::RunHooks& hooks : {azri::RunHooks{}, counted()}) {
        const Outcome outcome = run(too_deep, hooks);
        REQUIRE(outcome.result.exit_code == 4);
        REQUIRE(outcome.result.panic.has_value());
        CHECK(outcome.result.panic->code == "AZ-P0009");
        CHECK(outcome.out.empty());
        CHECK(report_frames(outcome.err) == 10000);
    }
}

TEST_CASE("addresses into callers' locals stay valid while the callees grow both stacks") {
    // fn down(r: Mut<Int64>, n: Int64) -> Int64: *r = *r + 1 and 0 when n == 0, else
    // n + down(r, n - 1). 3001 frames: n pending on the operand stack under each call,
    // 6002 local slots over several LocalStack chunks.
    const ir::Function down = function(
        "down", 2, {{"r", kInt64}, {"n", kInt64}},
        {slot(Op::load_local, 1), i64(0), op(Op::eq), ir::make_operand(Op::jump_if_false, 12),
         slot(Op::load_local, 0), slot(Op::load_local, 0), ir::make(Op::load), i64(1),
         op(Op::add), ir::make(Op::store), i64(0), ir::make(Op::ret), slot(Op::load_local, 1),
         slot(Op::load_local, 0), slot(Op::load_local, 1), i64(1), op(Op::sub), call(1),
         op(Op::add), ir::make(Op::ret)});
    // fn holder(n: Int64) -> Int64 { let own = 100; down(&own, n); own }
    const ir::Function holder = function(
        "holder", 1, {{"n", kInt64}, {"own", kInt64}},
        {i64(100), slot(Op::bind_local, 1), slot(Op::addr_local, 1), slot(Op::load_local, 0),
         call(1), ir::make(Op::pop), slot(Op::load_local, 1), ir::make(Op::ret)});
    // main: x = 10; down(&x, 3000) twice; holder(3000); x.
    std::vector<ir::Instruction> body{i64(10), slot(Op::bind_local, 0)};
    for (int round = 0; round < 2; ++round) {
        body.push_back(slot(Op::addr_local, 0));
        body.push_back(i64(3000));
        body.push_back(call(1));
        print_top(body);
    }
    body.push_back(i64(3000));
    body.push_back(call(2));
    print_top(body);
    body.push_back(slot(Op::load_local, 0));
    print_top(body);
    const ir::Module module =
        module_of({main_function(std::move(body), {{"x", kInt64}}), down, holder});
    for (const azri::RunHooks& hooks : {azri::RunHooks{}, counted()}) {
        const Outcome outcome = run(module, hooks);
        CHECK(outcome.result.exit_code == 0);
        CHECK(outcome.out == "4501500\n4501500\n101\n12\n");
        CHECK(outcome.err.empty());
    }
}

TEST_CASE("destroy events keep their order with parameters taken by the live list's size") {
    // fn three(a, b, c: String) { let d = "d"; { let e = "e" }; c = "c2" }: e at its
    // scope's end, the old c at the store, then d and the parameters newest first.
    const ir::Function three = function(
        "three", 3, {{"a", kString}, {"b", kString}, {"c", kString}, {"d", kString},
                     {"e", kString}},
        {text("d"), slot(Op::bind_local, 3), ir::make(Op::scope_begin), text("e"),
         slot(Op::bind_local, 4), ir::make(Op::scope_end), text("c2"), slot(Op::store_local, 2),
         ir::make(Op::push_unit), ir::make(Op::ret)});
    // fn take(p, q: String) { move q }: q was moved, so only p fires.
    const ir::Function take = function(
        "take", 2, {{"p", kString}, {"q", kString}},
        {slot(Op::move_local, 1), ir::make(Op::pop), ir::make(Op::push_unit), ir::make(Op::ret)});
    const ir::Function entry = main_function(
        {text("m"), slot(Op::bind_local, 0), text("A"), text("B"), text("C"), call(1),
         ir::make(Op::pop), text("P"), text("Q"), call(2), ir::make(Op::pop), text("A"),
         text("B"), text("C"), call(1), ir::make(Op::pop)},
        {{"m", kString}});
    const ir::Module module = module_of({entry, three, take});
    std::vector<std::string> trace;
    const Outcome outcome = run(module, tracing(trace));
    CHECK(outcome.result.exit_code == 0);
    CHECK(outcome.err.empty());
    const std::vector<std::string> one_three{"three.e", "three.c", "three.d",
                                             "three.c", "three.b", "three.a"};
    std::vector<std::string> expected = one_three;
    expected.emplace_back("take.p");
    expected.insert(expected.end(), one_three.begin(), one_three.end());
    expected.emplace_back("main.m");
    CHECK(trace == expected);
    // Without the hook the same module runs its verified codes.
    CHECK(run(module).result.exit_code == 0);

    // A parameter is live from the call on: binding it again faults, as before.
    const ir::Function rebind = function("rebind", 1, {{"p", kInt64}},
                                         {i64(1), slot(Op::bind_local, 0),
                                          ir::make(Op::push_unit), ir::make(Op::ret)});
    const ir::Module twice = module_of(
        {main_function({i64(5), call(1), ir::make(Op::pop)}), rebind});
    CHECK_THROWS(run(twice));
    std::vector<std::string> ignored;
    CHECK_THROWS(run(twice, tracing(ignored)));
}

TEST_CASE("a panic deep in a call stack reports every frame and releases what they held") {
    // fn sink(n: Int64, s: String) -> Int64: 1 / 0 (AZ-P0002) when n == 0, else
    // n + sink(n - 1, s). Each of the 2001 frames holds a copy of s and leaves n on the
    // operand stack when the panic unwinds the run.
    const ir::Function sink = function(
        "sink", 2, {{"n", kInt64}, {"s", kString}},
        {slot(Op::load_local, 0), i64(0), op(Op::eq), ir::make_operand(Op::jump_if_false, 8),
         i64(1), i64(0), op(Op::div), ir::make(Op::ret), slot(Op::load_local, 0),
         slot(Op::load_local, 0), i64(1), op(Op::sub), slot(Op::load_local, 1), call(1),
         op(Op::add), ir::make(Op::ret)});
    std::vector<ir::Instruction> body{i64(2000), text("held by every frame"), call(1)};
    print_top(body);
    const ir::Module module = module_of({main_function(std::move(body)), sink});
    for (const azri::RunHooks& hooks : {azri::RunHooks{}, counted()}) {
        const Outcome outcome = run(module, hooks);
        REQUIRE(outcome.result.exit_code == 4);
        REQUIRE(outcome.result.panic.has_value());
        CHECK(outcome.result.panic->code == "AZ-P0002");
        CHECK(outcome.out.empty());
        CHECK(report_frames(outcome.err) == 2002);  // main and sink(2000) .. sink(0)
        const std::string bottom = "\n  at main calc.azr:1:1\n";
        REQUIRE(outcome.err.size() >= bottom.size());
        CHECK(outcome.err.compare(outcome.err.size() - bottom.size(), bottom.size(), bottom) ==
              0);
    }
    // A panic runs no return, so no destroy event fires; the Machine's stacks release
    // the values when run_module returns.
    std::vector<std::string> trace;
    CHECK(run(module, tracing(trace)).result.exit_code == 4);
    CHECK(trace.empty());
    // The same module runs again from a fresh Machine.
    CHECK(run(module).result.panic->code == "AZ-P0002");
}

TEST_CASE("a built-in reads its operands where they lie on the operand stack") {
    // concat on an unshared receiver: it moves out of its slot (unit now) and is
    // appended to in place, keeping its cell; the other operand is read where it lies,
    // its count unchanged until the operands are dropped.
    const ir::Module none{};
    vm::OperandStack stack;
    stack.push(vm::make_string("first part, long enough for the heap"));
    const void* cell = stack[0].cell();
    const vm::Value other = vm::make_string(", second");
    stack.push(other);
    REQUIRE(other.cell_refs() == 2U);
    const vm::Value joined =
        vm::builtin_in_place(ir::make_builtin(Builtin::string_concat), stack.last(2), none);
    CHECK(joined.cell() == cell);
    CHECK(joined.cell_refs() == 1U);
    CHECK(joined.text() == "first part, long enough for the heap, second");
    CHECK(stack[0].kind() == vm::Value::Kind::unit);
    CHECK(stack[1].cell() == other.cell());
    CHECK(other.cell_refs() == 2U);
    stack.drop(2);
    CHECK(other.cell_refs() == 1U);

    // A shared receiver keeps its text and its count; the result is a new cell.
    const vm::Value shared = vm::make_string("shared, long enough for the heap");
    stack.push(shared);
    stack.push(vm::make_string("!"));
    const vm::Value copied =
        vm::builtin_in_place(ir::make_builtin(Builtin::string_concat), stack.last(2), none);
    stack.drop(2);
    CHECK(copied.text() == "shared, long enough for the heap!");
    CHECK(copied.cell() != shared.cell());
    CHECK(shared.cell_refs() == 1U);
    CHECK(stack.size() == 0U);

    // Through the Machine: value_builtin in the uncounted loop, step in the counted one.
    std::vector<ir::Instruction> body{text("abc, long enough for the heap"), text("|def"),
                                      ir::make_builtin(Builtin::string_concat),
                                      ir::make_builtin(Builtin::print), ir::make(Op::pop)};
    const ir::Module program = module_of({main_function(std::move(body))});
    for (const azri::RunHooks& hooks : {azri::RunHooks{}, counted()}) {
        const Outcome outcome = run(program, hooks);
        CHECK(outcome.result.exit_code == 0);
        CHECK(outcome.out == "abc, long enough for the heap|def\n");
        CHECK(outcome.err.empty());
    }
}
