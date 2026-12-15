#include <cstddef>
#include <cstdint>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <doctest.h>

#include "azri/diag.hpp"
#include "azri/ir.hpp"
#include "azri/vm.hpp"

// Frame reuse (VM-3, VM-7): a later call at the same depth reuses a returned call's
// Frame and the slots of its locals, so these cases run calls whose frames were
// reused, with different local counts, and check that nothing of the earlier call
// shows through. The "free list" of the case names is now that per-depth pool.
namespace {

namespace ir = azri::ir;
using ir::Builtin;
using ir::Op;

// The module text is 20 lines of ten bytes, so offset = (line - 1) * 11 + (column - 1).
std::string source_text() {
    std::string text;
    for (int line = 0; line < 20; ++line) {
        text += "abcdefghij\n";
    }
    return text;
}

constexpr azri::Span span_at(std::uint32_t line, std::uint32_t column, std::uint32_t length) {
    const std::uint32_t start = (line - 1) * 11 + (column - 1);
    return azri::Span{start, start + length};
}

constexpr azri::Span kSite = span_at(3, 5, 5);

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

// An Int64 operator (add, sub, eq).
ir::Instruction op(Op code) {
    return ir::make_num(code, ir::Num::int64, {});
}

ir::Instruction call(std::uint32_t function, azri::Span span = {}) {
    return ir::make_operand(Op::call, function, span);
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

// Prints the value on top of the stack (an Int64 or Bool through to_string).
void print_top(std::vector<ir::Instruction>& code) {
    code.push_back(ir::make_builtin(Builtin::to_string));
    code.push_back(ir::make_builtin(Builtin::print));
    code.push_back(ir::make(Op::pop));
}

// Records each destroy event as "function.local".
azri::RunHooks tracing(std::vector<std::string>& trace) {
    azri::RunHooks hooks;
    hooks.on_destroy = [&trace](const azri::DestroyEvent& event) {
        trace.push_back(std::string(event.function) + "." + std::string(event.local));
    };
    return hooks;
}

// fn countdown(n: Int64) -> Int64: 0 when n == 0, else n + countdown(n - 1), with
// two more locals than it uses. It is function 1 in every module that calls it.
ir::Function countdown() {
    return function("countdown", 1, {{"n", kInt64}, {"pad1", kInt64}, {"pad2", kInt64}},
                    {slot(Op::load_local, 0), i64(0), op(Op::eq),
                     ir::make_operand(Op::jump_if_false, 6), i64(0), ir::make(Op::ret),
                     slot(Op::load_local, 0), slot(Op::load_local, 0), i64(1), op(Op::sub),
                     call(1), op(Op::add), ir::make(Op::ret)});
}

}  // namespace

TEST_CASE("reused frames with fewer, then more locals than before give correct results") {
    // fn twice(x: Int64) -> Int64 { x + x }: one local.
    const ir::Function twice = function(
        "twice", 1, {{"x", kInt64}},
        {slot(Op::load_local, 0), slot(Op::load_local, 0), op(Op::add), ir::make(Op::ret)});
    // fn wide(a: Int64) -> Int64 with 70 locals, so its moved flags take two words:
    // binds a + 1 to local 66, moves it into local 67 and returns that.
    std::vector<ir::Local> many;
    for (int index = 0; index < 70; ++index) {
        many.push_back({"w" + std::to_string(index), kInt64});
    }
    const ir::Function wide = function(
        "wide", 1, std::move(many),
        {slot(Op::load_local, 0), i64(1), op(Op::add), slot(Op::bind_local, 66),
         slot(Op::move_local, 66), slot(Op::bind_local, 67), slot(Op::load_local, 67),
         ir::make(Op::ret)});
    // countdown (3 locals, 1001 frames deep), twice (1), wide (70), countdown, wide.
    const std::vector<std::pair<std::uint32_t, std::int64_t>> calls{
        {1, 1000}, {2, 21}, {3, 41}, {1, 10}, {3, 99}};
    std::vector<ir::Instruction> body;
    for (const auto& [callee, argument] : calls) {
        body.push_back(i64(argument));
        body.push_back(call(callee));
        print_top(body);
    }
    const Outcome outcome =
        run(module_of({main_function(std::move(body)), countdown(), twice, wide}));
    CHECK(outcome.result.exit_code == 0);
    CHECK(outcome.out == "500500\n42\n42\n55\n100\n");
    CHECK(outcome.err.empty());
}

TEST_CASE("a reused frame starts with unit locals and no moved flags") {
    // fn spend(p: String): moves p out; stores into the unbound locals q and r and
    // moves q out, so its frame returns with a moved flag on slot 1 that no destroy
    // cleared (q is not live) and the value 5 still in slot 2.
    const ir::Function spend = function(
        "spend", 1, {{"p", kString}, {"q", kString}, {"r", kInt64}},
        {slot(Op::move_local, 0), ir::make(Op::pop), text("s"), slot(Op::store_local, 1),
         slot(Op::move_local, 1), ir::make(Op::pop), i64(5), slot(Op::store_local, 2),
         ir::make(Op::push_unit), ir::make(Op::ret)});
    // fn read(p: String, b: String): prints c == unit and p; returning destroys b and
    // p. Slot 1 is now a parameter, which enter never marks moved or unmoved itself.
    std::vector<ir::Instruction> code{slot(Op::load_local, 2), ir::make(Op::push_unit),
                                      op(Op::eq)};
    print_top(code);
    for (const ir::Instruction& in : {slot(Op::load_local, 0), ir::make_builtin(Builtin::print),
                                      ir::make(Op::pop), ir::make(Op::push_unit),
                                      ir::make(Op::ret)}) {
        code.push_back(in);
    }
    const ir::Function read = function(
        "read", 2, {{"p", kString}, {"b", kString}, {"c", kInt64}}, std::move(code));
    const ir::Function entry =
        main_function({text("first"), call(1), ir::make(Op::pop), text("second"), text("other"),
                       call(2), ir::make(Op::pop)});
    std::vector<std::string> trace;
    const Outcome outcome = run(module_of({entry, spend, read}), tracing(trace));
    CHECK(outcome.result.exit_code == 0);
    // A local value left over from spend would make c == unit false.
    CHECK(outcome.out == "true\nsecond\n");
    // spend.p was moved, so it has no event; a moved flag left over from spend's q
    // would drop read.b.
    CHECK(trace == std::vector<std::string>{"read.b", "read.p"});
}

TEST_CASE("destroy events of a call sequence keep their order and content") {
    // fn outer(a: String) { let b = "b"; { let c = "c"; inner(b) } }
    const ir::Function outer = function(
        "outer", 1, {{"a", kString}, {"b", kString}, {"c", kString}},
        {text("b"), slot(Op::bind_local, 1), ir::make(Op::scope_begin), text("c"),
         slot(Op::bind_local, 2), slot(Op::load_local, 1), call(2), ir::make(Op::pop),
         ir::make(Op::scope_end), ir::make(Op::push_unit), ir::make(Op::ret)});
    // fn inner(x: String) { let y = "y" }: two locals, so a later call reuses
    // outer's frame with fewer locals.
    const ir::Function inner = function(
        "inner", 1, {{"x", kString}, {"y", kString}},
        {text("y"), slot(Op::bind_local, 1), ir::make(Op::push_unit), ir::make(Op::ret)});
    const ir::Function entry = main_function(
        {text("m"), slot(Op::bind_local, 0), text("a1"), call(1), ir::make(Op::pop), text("a2"),
         call(1), ir::make(Op::pop), text("solo"), call(2), ir::make(Op::pop)},
        {{"m", kString}});
    std::vector<std::string> trace;
    const Outcome outcome = run(module_of({entry, outer, inner}), tracing(trace));
    CHECK(outcome.result.exit_code == 0);
    const std::vector<std::string> one_outer{"inner.y", "inner.x", "outer.c", "outer.b",
                                             "outer.a"};
    std::vector<std::string> expected = one_outer;
    expected.insert(expected.end(), one_outer.begin(), one_outer.end());
    for (const char* event : {"inner.y", "inner.x", "main.m"}) {
        expected.emplace_back(event);
    }
    CHECK(trace == expected);
}

TEST_CASE("AZ-P0009 fires at 10,000 frames after the free list was filled") {
    // countdown(5000) leaves 5001 pooled frames and their locals' slots for reuse;
    // dive then recurses until the limit.
    const ir::Function dive =
        function("dive", 0, {}, {call(2, span_at(8, 1, 6)), ir::make(Op::ret)});
    const ir::Function entry = main_function(
        {i64(5000), call(1), ir::make(Op::pop), call(2, kSite), ir::make(Op::pop)});
    const Outcome outcome = run(module_of({entry, countdown(), dive}));
    REQUIRE(outcome.result.exit_code == 4);
    REQUIRE(outcome.result.panic.has_value());
    CHECK(outcome.result.panic->code == "AZ-P0009");
    CHECK(outcome.err.rfind("panic[AZ-P0009]: calc.azr:8:1-8:7: ", 0) == 0);
    std::size_t frames = 0;
    for (std::size_t at = outcome.err.find("\n  at "); at != std::string::npos;
         at = outcome.err.find("\n  at ", at + 1)) {
        ++frames;
    }
    CHECK(frames == 10000);
    const std::string bottom = "\n  at main calc.azr:3:5\n";
    REQUIRE(outcome.err.size() >= bottom.size());
    CHECK(outcome.err.compare(outcome.err.size() - bottom.size(), bottom.size(), bottom) == 0);
}

TEST_CASE("an address into a caller's locals stays valid two calls down, over reused frames") {
    // fn bump(r: Mut<Int64>) { *r = *r + 1 }
    const ir::Function bump = function(
        "bump", 1, {{"r", kInt64}},
        {slot(Op::load_local, 0), slot(Op::load_local, 0), ir::make(Op::load), i64(1),
         op(Op::add), ir::make(Op::store), ir::make(Op::push_unit), ir::make(Op::ret)});
    // fn relay(r: Mut<Int64>) -> Int64 { bump(r); let mut own = 100; bump(&mut own); own }
    const ir::Function relay = function(
        "relay", 1, {{"r", kInt64}, {"own", kInt64}},
        {slot(Op::load_local, 0), call(2), ir::make(Op::pop), i64(100), slot(Op::bind_local, 1),
         slot(Op::addr_local, 1), call(2), ir::make(Op::pop), slot(Op::load_local, 1),
         ir::make(Op::ret)});
    // main: x = 10, y = 20; relay(&mut y) runs on new frames, relay(&mut x) on reused ones.
    std::vector<ir::Instruction> body{i64(10), slot(Op::bind_local, 0), i64(20),
                                      slot(Op::bind_local, 1)};
    for (const std::uint32_t local : {1U, 0U}) {
        body.push_back(slot(Op::addr_local, local));
        body.push_back(call(1));
        print_top(body);
    }
    for (const std::uint32_t local : {0U, 1U}) {
        body.push_back(slot(Op::load_local, local));
        print_top(body);
    }
    const ir::Function entry = main_function(std::move(body), {{"x", kInt64}, {"y", kInt64}});
    const Outcome outcome = run(module_of({entry, relay, bump}));
    CHECK(outcome.result.exit_code == 0);
    CHECK(outcome.out == "101\n101\n11\n21\n");
    CHECK(outcome.err.empty());
}
