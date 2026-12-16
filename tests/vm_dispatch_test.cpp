#include <cstddef>
#include <cstdint>
#include <deque>
#include <initializer_list>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <doctest.h>

#include "azri/diag.hpp"
#include "azri/ir.hpp"
#include "azri/vm.hpp"
#include "azri/vm_decode.hpp"
#include "azri/vm_internal.hpp"

// VM-18: run<false> dispatches each next instruction from its handler through one table
// indexed by Decoded::code, and in fused code a jump onto a fused compare-and-branch head
// is decoded as that head's test inverted (its back-edge copy). Each case reads the codes
// a function really gets (decode_for_run, the pipeline of Machine::decode_first), then
// runs the module fused, and again with a step limit, which decodes every ir instruction
// as itself and runs the counted loop: the same output, panic report and fault both ways.
namespace {

namespace ir = azri::ir;
namespace vm = azri::vm_detail;
using ir::Builtin;
using ir::Num;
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

ir::Instruction with(Op code, std::uint32_t a) {
    return ir::make_operand(code, a);
}

// push_int of `value` as `num`; a UInt64 takes the bits of `value`.
ir::Instruction constant(Num num, std::int64_t value) {
    return num == Num::uint64 ? ir::push_uint(static_cast<std::uint64_t>(value))
                              : ir::push_int(num, value);
}

std::vector<ir::Local> int_locals(const std::vector<std::string>& names) {
    std::vector<ir::Local> out;
    for (const std::string& name : names) {
        out.push_back(ir::Local{name, kInt64});
    }
    return out;
}

// Prints the value on top of the stack and drops print's unit.
void print_top(std::vector<ir::Instruction>& code) {
    code.push_back(ir::make_builtin(Builtin::to_string));
    code.push_back(ir::make_builtin(Builtin::print));
    code.push_back(ir::make(Op::pop));
}

// `entry main`: runs `body`, then returns ExitCode.Success.
ir::Module module_of(std::vector<ir::Instruction> body, std::vector<ir::Local> locals) {
    body.push_back(ir::make_variant(ir::kExitSuccessTag, false));
    body.push_back(ir::make(Op::ret));
    ir::Function main;
    main.name = "main";
    main.locals = std::move(locals);
    main.result = ir::make_type(ir::TypeKind::exit_code);
    main.code = std::move(body);
    ir::Module module;
    module.path = "calc.azr";
    module.text = source_text();
    module.functions.push_back(std::move(main));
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

// Hooks that make the VM decode without fusion and run the counted loop, and change
// nothing else: no case here runs anywhere near this many instructions.
azri::RunHooks unfused(azri::RunHooks hooks = {}) {
    hooks.step_limit = 1000000;
    return hooks;
}

// Runs `module` fused and unfused: the same exit code, output and report.
Outcome run_both(const ir::Module& module) {
    const Outcome fused = run(module);
    const Outcome plain = run(module, unfused());
    CHECK(fused.result.exit_code == plain.result.exit_code);
    CHECK(fused.out == plain.out);
    CHECK(fused.err == plain.err);
    REQUIRE(fused.result.panic.has_value() == plain.result.panic.has_value());
    if (fused.result.panic) {
        CHECK(fused.result.panic->code == plain.result.panic->code);
        CHECK(fused.result.panic->span.start == plain.result.panic->span.start);
        CHECK(fused.result.panic->span.end == plain.result.panic->span.end);
    }
    return fused;
}

// The fault a run throws (std::logic_error), or "" when it throws none.
std::string fault_of(const ir::Module& module, const azri::RunHooks& hooks) {
    try {
        run(module, hooks);
    } catch (const std::logic_error& error) {
        return error.what();
    }
    return "";
}

// The destroy events of a run with on_destroy set, as "function.local".
std::vector<std::string> events_of(const ir::Module& module, azri::RunHooks hooks,
                                   Outcome& outcome) {
    std::vector<std::string> events;
    hooks.on_destroy = [&events](const azri::DestroyEvent& event) {
        events.push_back(std::string(event.function) + "." + std::string(event.local));
    };
    outcome = run(module, hooks);
    return events;
}

// The decoding the Machine runs for main (decode_for_run, as decode_first gets it): fused
// unless `fuse` is false (a step limit or a flow), with the verified codes unless
// `fast_store` is false (a Machine with on_destroy). `pool` keeps the constants its slots
// point to.
struct Decoding {
    std::deque<vm::Value> pool;
    std::vector<vm::Decoded> code;
};

Decoding decoding(const ir::Module& module, bool fuse = true, bool fast_store = true) {
    Decoding out;
    std::uint32_t depth = 0;
    out.code = vm::decode_for_run(module, module.functions[0], fuse, fast_store, out.pool, depth);
    return out;
}

// let i = 0; [let n = limit;] while i CMP n (or limit) { i = i + 1 }; print(i). The test
// (load_local i; load_local n or push_int limit; CMP; jump_if_false exit) is at `test`,
// pc 4 with two locals and pc 2 with a constant; the body `i = i + 1` follows it, then
// `jump test` at `jump`, and the exit right after.
struct Loop {
    ir::Module module;
    std::uint32_t test = 0;
    std::uint32_t jump = 0;
};

Loop counting_loop(Num num, Op compare, std::int64_t limit, bool two_locals) {
    std::vector<ir::Instruction> body = {constant(num, 0), with(Op::bind_local, 0)};
    if (two_locals) {
        body.push_back(constant(num, limit));
        body.push_back(with(Op::bind_local, 1));
    }
    Loop loop;
    loop.test = static_cast<std::uint32_t>(body.size());
    body.push_back(with(Op::load_local, 0));
    body.push_back(two_locals ? with(Op::load_local, 1) : constant(num, limit));
    body.push_back(ir::make_num(compare, num));
    body.push_back(with(Op::jump_if_false, loop.test + 9));
    body.push_back(with(Op::load_local, 0));
    body.push_back(constant(num, 1));
    body.push_back(ir::make_num(Op::add, num, kSite));
    body.push_back(with(Op::store_local, 0));
    loop.jump = static_cast<std::uint32_t>(body.size());
    body.push_back(with(Op::jump, loop.test));
    body.push_back(with(Op::load_local, 0));
    print_top(body);
    loop.module = module_of(std::move(body), int_locals({"i", "n"}));
    return loop;
}

// The back-edge block a counting_loop's jump gets: Int64 operands are proven in verified
// code; an Int32 or UInt64 loop keeps the checked form.
vm::Family back_family(Num num, bool two_locals) {
    const bool proven = num == Num::int64;
    if (two_locals) {
        return proven ? vm::Family::back_locals_branch_int64 : vm::Family::back_locals_branch;
    }
    return proven ? vm::Family::back_const_branch_int64 : vm::Family::back_const_branch;
}

}  // namespace

TEST_CASE("a jump back to a loop test of two locals is decoded as the inverted test (VM-18)") {
    const Loop loop = counting_loop(Num::int64, Op::lt, 5, true);
    REQUIRE(loop.test == 4U);
    REQUIRE(loop.jump == 12U);
    const Decoding fused = decoding(loop.module);
    const vm::Decoded& head = fused.code[loop.test];
    const vm::Decoded& edge = fused.code[loop.jump];
    CHECK(head.code == vm::family_code(vm::Family::locals_branch_int64, Op::lt));
    CHECK(edge.code == vm::family_code(vm::Family::back_locals_branch_int64, Op::lt));
    CHECK(edge.op == Op::lt);
    CHECK(edge.a == 0U);
    CHECK(edge.b == 1U);
    CHECK(edge.imm == loop.test + 4);  // the body, `i = i + 1`, past the head's four slots
    CHECK(edge.target == head.target);  // the head's exit
    CHECK(edge.target == loop.jump + 1);
    CHECK(edge.source == head.source);
    CHECK(fused.code[loop.test + 4].code ==
          vm::family_code(vm::Family::const_store_int64, Op::add));

    // A Machine with on_destroy runs no verified code: the checked head and its copy.
    const Decoding checked = decoding(loop.module, true, false);
    CHECK(checked.code[loop.test].code == vm::family_code(vm::Family::locals_branch, Op::lt));
    CHECK(checked.code[loop.jump].code ==
          vm::family_code(vm::Family::back_locals_branch, Op::lt));
    CHECK(checked.code[loop.jump].imm == loop.test + 4);
    // Int32 locals are not proven Int64: the checked copy in verified code too.
    const Decoding narrow = decoding(counting_loop(Num::int32, Op::lt, 5, true).module);
    CHECK(narrow.code[loop.jump].code == vm::family_code(vm::Family::back_locals_branch, Op::lt));
    // Without fusion (a step limit or a flow) the jump stays a jump.
    const Decoding plain = decoding(loop.module, false);
    CHECK(plain.code[loop.jump].code == vm::code_of(Op::jump));
    CHECK(plain.code[loop.jump].a == loop.test);

    CHECK(run_both(loop.module).out == "5\n");
}

TEST_CASE("a jump back to a loop test of a local and a constant is decoded inverted (VM-18)") {
    const Loop loop = counting_loop(Num::int64, Op::lt, 5, false);
    REQUIRE(loop.test == 2U);
    REQUIRE(loop.jump == 10U);
    const Decoding fused = decoding(loop.module);
    const vm::Decoded& head = fused.code[loop.test];
    const vm::Decoded& edge = fused.code[loop.jump];
    CHECK(head.code == vm::family_code(vm::Family::const_branch_int64, Op::lt));
    CHECK(edge.code == vm::family_code(vm::Family::back_const_branch_int64, Op::lt));
    CHECK(edge.op == Op::lt);
    CHECK(edge.a == 0U);
    CHECK(edge.imm == 5);  // the bound, as in the head
    CHECK(edge.num == Num::int64);
    CHECK(edge.b == loop.test + 4);  // the body
    CHECK(edge.target == head.target);
    CHECK(edge.target == loop.jump + 1);

    const Decoding checked = decoding(loop.module, true, false);
    CHECK(checked.code[loop.jump].code ==
          vm::family_code(vm::Family::back_const_branch, Op::lt));
    CHECK(checked.code[loop.jump].b == loop.test + 4);
    // A UInt64 constant is no Int64: the checked copy.
    const Decoding natural = decoding(counting_loop(Num::uint64, Op::lt, 5, false).module);
    CHECK(natural.code[loop.jump].code ==
          vm::family_code(vm::Family::back_const_branch, Op::lt));
    CHECK(decoding(loop.module, false).code[loop.jump].code == vm::code_of(Op::jump));

    CHECK(run_both(loop.module).out == "5\n");
}

TEST_CASE("a jump whose target is no compare-and-branch head stays a jump (VM-18)") {
    // let x = 0; jump onto `x = x + 5`, a fused store and no test; print(x).
    std::vector<ir::Instruction> store = {
        constant(Num::int64, 0),  with(Op::bind_local, 0),
        with(Op::jump, 3),        with(Op::load_local, 0),
        constant(Num::int64, 5),  ir::make_num(Op::add, Num::int64, kSite),
        with(Op::store_local, 0), with(Op::load_local, 0)};
    print_top(store);
    const ir::Module onto_store = module_of(std::move(store), int_locals({"x"}));
    const Decoding store_code = decoding(onto_store);
    CHECK(store_code.code[3].code == vm::family_code(vm::Family::const_store_int64, Op::add));
    CHECK(store_code.code[2].code == vm::code_of(Op::jump));
    CHECK(store_code.code[2].a == 3U);
    CHECK(run_both(onto_store).out == "5\n");

    // let x = 0; while !(x >= 3) { x = x + 1 }; print(x): the loop's test, x >= 3 then
    // logic_not, fuses into kLocalConstOp only, so the jump back onto it stays a jump.
    std::vector<ir::Instruction> negated = {
        constant(Num::int64, 0),  with(Op::bind_local, 0),
        with(Op::load_local, 0),  constant(Num::int64, 3),
        ir::make_num(Op::ge, Num::int64), ir::make(Op::logic_not),
        with(Op::jump_if_false, 12), with(Op::load_local, 0),
        constant(Num::int64, 1),  ir::make_num(Op::add, Num::int64, kSite),
        with(Op::store_local, 0), with(Op::jump, 2),
        with(Op::load_local, 0)};
    print_top(negated);
    const ir::Module not_a_head = module_of(std::move(negated), int_locals({"x"}));
    const Decoding negated_code = decoding(not_a_head);
    CHECK(negated_code.code[2].code == vm::family_code(vm::Family::const_op_int64, Op::ge));
    CHECK(negated_code.code[11].code == vm::code_of(Op::jump));
    CHECK(negated_code.code[11].a == 2U);
    CHECK(run_both(not_a_head).out == "3\n");
}

TEST_CASE("a loop test that is also a jump target from inside the body runs as before (VM-18)") {
    // let i = 0; let sum = 0; let n = limit; while i < n { i = i + 1; if i % 3 != 0
    // { continue }; sum = sum + i }; print(sum). The `continue` is a jump_if_false onto the
    // loop's test at pc 6, which stays the head; the jump at pc 24 becomes its copy.
    const auto program = [](std::int64_t limit) {
        std::vector<ir::Instruction> code = {
            constant(Num::int64, 0),     with(Op::bind_local, 0),
            constant(Num::int64, 0),     with(Op::bind_local, 1),
            constant(Num::int64, limit), with(Op::bind_local, 2),
            with(Op::load_local, 0),     with(Op::load_local, 2),  // pc 6: the test
            ir::make_num(Op::lt, Num::int64), with(Op::jump_if_false, 25),
            with(Op::load_local, 0),     constant(Num::int64, 1),  // pc 10: i = i + 1
            ir::make_num(Op::add, Num::int64, kSite), with(Op::store_local, 0),
            with(Op::load_local, 0),     constant(Num::int64, 3),  // pc 14: i % 3 == 0
            ir::make_num(Op::rem, Num::int64), constant(Num::int64, 0),
            ir::make_num(Op::eq, Num::int64), with(Op::jump_if_false, 6),  // pc 19
            with(Op::load_local, 1),     with(Op::load_local, 0),  // pc 20: sum = sum + i
            ir::make_num(Op::add, Num::int64, kSite), with(Op::store_local, 1),
            with(Op::jump, 6),           with(Op::load_local, 1)};  // pc 24, pc 25: the exit
        print_top(code);
        return module_of(std::move(code), int_locals({"i", "sum", "n"}));
    };
    const Decoding code = decoding(program(10));
    CHECK(code.code[6].code == vm::family_code(vm::Family::locals_branch_int64, Op::lt));
    CHECK(code.code[19].code == vm::kVerifiedBranchBool);
    CHECK(code.code[19].a == 6U);
    CHECK(code.code[24].code == vm::family_code(vm::Family::back_locals_branch_int64, Op::lt));
    CHECK(code.code[24].imm == 10);
    CHECK(code.code[24].target == 25U);
    // The multiples of 3 up to the limit.
    const std::vector<std::pair<std::int64_t, std::string>> sums = {
        {0, "0"}, {1, "0"}, {3, "3"}, {10, "18"}, {100, "1683"}};
    for (const auto& entry : sums) {
        const std::int64_t limit = entry.first;
        CAPTURE(limit);
        CHECK(run_both(program(limit)).out == entry.second + "\n");
    }
}

TEST_CASE("loops of zero, one and many rounds give the counted path's results (VM-18)") {
    struct Case {
        Op compare;
        std::int64_t limit;
        std::int64_t rounds;
    };
    const std::vector<Case> cases = {
        {Op::lt, 0, 0},    {Op::lt, 1, 1},     {Op::lt, 1000, 1000}, {Op::le, 0, 1},
        {Op::le, 999, 1000}, {Op::ne, 0, 0},   {Op::ne, 1, 1},       {Op::ne, 1000, 1000},
        {Op::eq, 0, 1},    {Op::eq, 5, 0},     {Op::gt, 5, 0},       {Op::ge, 5, 0}};
    for (const Num num : {Num::int32, Num::int64, Num::uint64}) {
        for (const bool two_locals : {true, false}) {
            for (const Case& one : cases) {
                const int num_index = static_cast<int>(num);
                const int op_index = static_cast<int>(one.compare);
                CAPTURE(num_index);
                CAPTURE(two_locals);
                CAPTURE(op_index);
                CAPTURE(one.limit);
                const Loop loop = counting_loop(num, one.compare, one.limit, two_locals);
                const Decoding fused = decoding(loop.module);
                CHECK(fused.code[loop.jump].code ==
                      vm::family_code(back_family(num, two_locals), one.compare));
                const std::string expected = std::to_string(one.rounds) + "\n";
                CHECK(run_both(loop.module).out == expected);
                // The counted path still runs the jump once per round and the test once more.
                azri::VmFlow flow;
                azri::RunHooks counted;
                counted.flow = &flow;
                CHECK(run(loop.module, counted).out == expected);
                const auto rounds = static_cast<std::uint64_t>(one.rounds);
                CHECK(flow.ops[static_cast<std::size_t>(Op::jump)] == rounds);
                CHECK(flow.ops[static_cast<std::size_t>(Op::jump_if_false)] == rounds + 1);
            }
        }
    }
}

TEST_CASE("a back edge whose compare faults faults as the plain code (VM-18)") {
    // let x = 0; let y = 5; while x < y { x = "a" }: the second test, run by the copy,
    // orders a String against an Int64, which faults.
    std::vector<ir::Instruction> code = {
        constant(Num::int64, 0),     with(Op::bind_local, 0),
        constant(Num::int64, 5),     with(Op::bind_local, 1),
        with(Op::load_local, 0),     with(Op::load_local, 1),  // pc 4: the test
        ir::make_num(Op::lt, Num::int64), with(Op::jump_if_false, 11),
        ir::push_string("a"),        with(Op::store_local, 0),
        with(Op::jump, 4),           with(Op::load_local, 0)};  // pc 10, pc 11: the exit
    print_top(code);
    const ir::Module module = module_of(std::move(code), int_locals({"x", "y"}));
    // x is not proven Int64 at the test: the checked head and copy.
    const Decoding decoded = decoding(module);
    CHECK(decoded.code[4].code == vm::family_code(vm::Family::locals_branch, Op::lt));
    CHECK(decoded.code[10].code == vm::family_code(vm::Family::back_locals_branch, Op::lt));
    const std::string fused = fault_of(module, {});
    CHECK_FALSE(fused.empty());
    CHECK(fused.find("invalid IR") == std::string::npos);
    CHECK(fused == fault_of(module, unfused()));
}

TEST_CASE("destroy events are unchanged around a fused back edge (VM-18)") {
    // With on_destroy each store reports the old i, fused or not; ret then destroys n and
    // i, newest first.
    const Loop loop = counting_loop(Num::int64, Op::lt, 3, true);
    Outcome fused;
    Outcome generic;
    const std::vector<std::string> expected = {"main.i", "main.i", "main.i", "main.n",
                                               "main.i"};
    CHECK(events_of(loop.module, {}, fused) == expected);
    CHECK(events_of(loop.module, unfused(), generic) == expected);
    CHECK(fused.out == "3\n");
    CHECK(generic.out == "3\n");
}

TEST_CASE("codes without a handler of their own run the cold path through the table (VM-18)") {
    // Every Code is a table index (vm_decode.hpp proves it once, at compile time).
    static_assert(vm::kCodeCount > 0xFF, "code_of of any one-byte ir::Op is a table index");
    CHECK(vm::family_code(vm::Family::back_const_branch_int64, Op::ge) < vm::kVerifiedStore);
    CHECK(vm::kVerifiedAddrIndex + 2 == vm::kCodeCount - 1);
    // neg, logic_not, the bitwise operators, dup, get_field and and_then: step's, the
    // bitwise ones through the run loop's binary.
    std::vector<ir::Instruction> code = {constant(Num::int64, 5), ir::make(Op::neg)};
    print_top(code);
    code.push_back(ir::push_bool(true));
    code.push_back(ir::make(Op::logic_not));
    print_top(code);
    code.push_back(ir::push_uint(12));
    code.push_back(ir::push_uint(10));
    code.push_back(ir::make_num(Op::bit_and, Num::uint64));
    print_top(code);
    code.push_back(ir::push_uint(1));
    code.push_back(ir::push_uint(4));
    code.push_back(ir::make_num(Op::shl, Num::uint64));
    print_top(code);
    code.push_back(constant(Num::int64, 7));
    code.push_back(ir::make(Op::dup));
    code.push_back(ir::make_num(Op::add, Num::int64));
    print_top(code);
    code.push_back(constant(Num::int64, 1));
    code.push_back(constant(Num::int64, 2));
    code.push_back(with(Op::make_struct, 2));
    code.push_back(with(Op::get_field, 1));
    print_top(code);
    code.push_back(ir::push_bool(false));
    const auto and_then = static_cast<std::uint32_t>(code.size());
    code.push_back(with(Op::and_then, 0));  // to the to_string below
    code.push_back(ir::push_bool(true));
    code[and_then].a = static_cast<std::uint32_t>(code.size());
    print_top(code);
    const ir::Module module = module_of(std::move(code), {});
    const Decoding decoded = decoding(module);
    CHECK(decoded.code[1].code == vm::code_of(Op::neg));
    CHECK(decoded.code[and_then].code == vm::code_of(Op::and_then));
    CHECK(run_both(module).out == "-5\nfalse\n8\n16\n14\n2\nfalse\n");
}
