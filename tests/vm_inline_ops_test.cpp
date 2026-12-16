#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <initializer_list>
#include <limits>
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

// VM-17: the instructions that went through step and the hot value-level built-ins run
// inline in the uncounted loop under codes of their own. Each case reads the codes a
// function really gets (decode_for_run, the pipeline of Machine::decode_first), then runs
// the module fused and verified, and again with a step limit, which decodes every ir
// instruction as itself and runs the generic helpers: the same output, panic report and
// fault both ways.

// Every allocation of this test binary (tests/vm_cow_test.cpp replaces operator new).
extern std::atomic<std::uint64_t> azri_test_allocations;

namespace {

namespace ir = azri::ir;
namespace vm = azri::vm_detail;
using ir::Builtin;
using ir::Num;
using ir::Op;

constexpr std::int64_t kMax64 = std::numeric_limits<std::int64_t>::max();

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

// The site of the instruction that panics, in main.
constexpr azri::Span kSite = span_at(3, 5, 5);
constexpr std::string_view kSiteText = "calc.azr:3:5-3:10";

const ir::Type kInt64 = ir::make_type(ir::TypeKind::int64);

ir::Instruction with(Op code, std::uint32_t a) {
    return ir::make_operand(code, a);
}

ir::Instruction builtin(Builtin which) {
    return ir::make_builtin(which);
}

std::vector<ir::Local> int_locals(const std::vector<std::string>& names) {
    std::vector<ir::Local> out;
    for (const std::string& name : names) {
        out.push_back(ir::Local{name, kInt64});
    }
    return out;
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

// Prints the value on top of the stack and drops print's unit.
void print_top(std::vector<ir::Instruction>& code) {
    code.push_back(builtin(Builtin::to_string));
    code.push_back(builtin(Builtin::print));
    code.push_back(ir::make(Op::pop));
}

void print_text(std::vector<ir::Instruction>& code) {
    code.push_back(builtin(Builtin::print));
    code.push_back(ir::make(Op::pop));
}

std::uint32_t here(const std::vector<ir::Instruction>& code) {
    return static_cast<std::uint32_t>(code.size());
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

// Hooks that make the VM decode without fusion and run the generic helpers, and change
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

// The same fault fused and unfused, and a fault of the VM, not of ir::verify.
void check_fault(const ir::Module& module) {
    const std::string fused = fault_of(module, {});
    CHECK_FALSE(fused.empty());
    CHECK(fused.find("invalid IR") == std::string::npos);
    CHECK(fused == fault_of(module, unfused()));
}

// The §6.3 report of a panic at kSite in main.
void check_panic(const Outcome& outcome, std::string_view code) {
    REQUIRE(outcome.result.exit_code == 4);
    REQUIRE(outcome.result.panic.has_value());
    CHECK(outcome.result.panic->code == code);
    const std::string head = "panic[" + std::string(code) + "]: " + std::string(kSiteText) + ": ";
    CHECK(outcome.err.rfind(head, 0) == 0);
    const std::string_view stack = "\n  at main calc.azr:3:5\n";
    REQUIRE(outcome.err.size() >= stack.size());
    CHECK(outcome.err.compare(outcome.err.size() - stack.size(), stack.size(), stack) == 0);
}

// The codes the Machine runs for main without on_destroy and without a step limit or a
// flow (decode_for_run, as decode_first gets them), the trap last.
std::vector<vm::Code> codes_of(const ir::Module& module) {
    std::deque<vm::Value> pool;
    std::uint32_t depth = 0;
    const std::vector<vm::Decoded> code =
        vm::decode_for_run(module, module.functions[0], true, true, pool, depth);
    std::vector<vm::Code> out;
    for (const vm::Decoded& in : code) {
        out.push_back(in.code);
    }
    return out;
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

// main with every VM-17 instruction once, its pcs named. p = {3, 4} and v = Some(7) in a
// scope; match v (an owned copy) prints its payload; the payload through the address of v
// (unwrap_payload, load); the moved p's field 1; s = "a literal"; the scope ends, and p,
// unbound by it, is bound again to 5.
struct Ops {
    ir::Module module;
    std::size_t scope_begin = 0;
    std::size_t make_struct = 0;
    std::size_t bind_p = 0;
    std::size_t make_variant = 0;
    std::size_t bind_v = 0;
    std::size_t branch = 0;
    std::size_t unwrap_owned = 0;
    std::size_t to_string = 0;
    std::size_t unwrap_address = 0;
    std::size_t load = 0;
    std::size_t move = 0;
    std::size_t push_string = 0;
    std::size_t bind_s = 0;
    std::size_t scope_end = 0;
    std::size_t rebind = 0;
};

Ops ops_program() {
    Ops ops;
    std::vector<ir::Instruction> code;
    ops.scope_begin = here(code);
    code.push_back(ir::make(Op::scope_begin));
    code.push_back(ir::push_int(Num::int64, 3));
    code.push_back(ir::push_int(Num::int64, 4));
    ops.make_struct = here(code);
    code.push_back(with(Op::make_struct, 2));
    ops.bind_p = here(code);
    code.push_back(with(Op::bind_local, 0));
    code.push_back(ir::push_int(Num::int64, 7));
    ops.make_variant = here(code);
    code.push_back(ir::make_variant(ir::kSomeTag, true));
    ops.bind_v = here(code);
    code.push_back(with(Op::bind_local, 1));
    code.push_back(with(Op::load_local, 1));
    ops.branch = here(code);
    code.push_back(ir::make_branch({0, 0}));  // the targets are set below
    const std::uint32_t none = here(code);    // tag 0: never taken here
    code.push_back(ir::make(Op::pop));
    code.push_back(ir::push_int(Num::int64, 0));
    const std::size_t jump = here(code);
    code.push_back(with(Op::jump, 0));  // to `join`, set below
    ops.unwrap_owned = here(code);      // tag 1, Some
    code.push_back(ir::make(Op::unwrap_payload));
    const std::uint32_t join = here(code);
    code[ops.branch].targets = {none, static_cast<std::uint32_t>(ops.unwrap_owned)};
    code[jump].a = join;
    ops.to_string = join;
    print_top(code);
    code.push_back(with(Op::addr_local, 1));
    ops.unwrap_address = here(code);
    code.push_back(ir::make(Op::unwrap_payload));
    ops.load = here(code);
    code.push_back(ir::make(Op::load));
    print_top(code);
    ops.move = here(code);
    code.push_back(with(Op::move_local, 0));
    code.push_back(with(Op::get_field, 1));
    print_top(code);
    ops.push_string = here(code);
    code.push_back(ir::push_string("a literal"));
    ops.bind_s = here(code);
    code.push_back(with(Op::bind_local, 2));
    code.push_back(with(Op::load_local, 2));
    print_text(code);
    ops.scope_end = here(code);
    code.push_back(ir::make(Op::scope_end));
    code.push_back(ir::push_int(Num::int64, 5));
    ops.rebind = here(code);
    code.push_back(with(Op::bind_local, 0));
    code.push_back(with(Op::load_local, 0));
    print_top(code);
    ops.module = module_of(std::move(code), int_locals({"p", "v", "s"}));
    return ops;
}

// let i = 0; while i < 3 { [scope] let t = i; print(t) [end scope]; i = i + 1 }. Without
// the scope t is still live when the next round binds it again: the plain bind_local
// faults, as it always did. `bind_t` is the pc of t's bind_local.
ir::Module rebinding_loop(bool scoped, std::size_t& bind_t) {
    std::vector<ir::Instruction> code = {ir::push_int(Num::int64, 0), with(Op::bind_local, 0)};
    const std::uint32_t test = here(code);
    code.push_back(with(Op::load_local, 0));
    code.push_back(ir::push_int(Num::int64, 3));
    code.push_back(ir::make_num(Op::lt, Num::int64));
    const std::size_t exit = here(code);
    code.push_back(with(Op::jump_if_false, 0));  // set below
    if (scoped) {
        code.push_back(ir::make(Op::scope_begin));
    }
    code.push_back(with(Op::load_local, 0));
    bind_t = here(code);
    code.push_back(with(Op::bind_local, 1));
    code.push_back(with(Op::load_local, 1));
    print_top(code);
    if (scoped) {
        code.push_back(ir::make(Op::scope_end));
    }
    code.push_back(with(Op::load_local, 0));
    code.push_back(ir::push_int(Num::int64, 1));
    code.push_back(ir::make_num(Op::add, Num::int64));
    code.push_back(with(Op::store_local, 0));
    code.push_back(with(Op::jump, test));
    code[exit].a = here(code);
    return module_of(std::move(code), int_locals({"i", "t"}));
}

}  // namespace

TEST_CASE("bind, scopes, moves, literals, structs, variants and match run inline (VM-17)") {
    const Ops ops = ops_program();
    const std::vector<vm::Code> codes = codes_of(ops.module);
    CHECK(codes[ops.scope_begin] == vm::code_of(Op::scope_begin));  // inline in any code
    CHECK(codes[ops.make_struct] == vm::kVerifiedStruct);
    CHECK(codes[ops.bind_p] == vm::kVerifiedBind);
    CHECK(codes[ops.make_variant] == vm::kVerifiedVariant);
    CHECK(codes[ops.bind_v] == vm::kVerifiedBind);
    CHECK(codes[ops.branch] == vm::kVerifiedBranchTag);
    CHECK(codes[ops.unwrap_owned] == vm::kVerifiedUnwrap);
    CHECK(codes[ops.to_string] == vm::kIntegerText);
    CHECK(codes[ops.unwrap_address] == vm::kVerifiedUnwrap);
    CHECK(codes[ops.load] == vm::kVerifiedPlaceLoad);
    CHECK(codes[ops.move] == vm::kVerifiedMove);
    CHECK(codes[ops.push_string] == vm::kPushString);
    CHECK(codes[ops.bind_s] == vm::kVerifiedBind);
    CHECK(codes[ops.scope_end] == vm::kVerifiedScopeEnd);
    CHECK(codes[ops.rebind] == vm::kVerifiedBind);  // the scope's end unbound p
    REQUIRE(codes.size() >= 3);
    CHECK(codes[codes.size() - 3] == vm::kVerifiedTag);  // ExitCode.Success, no payload
    CHECK(run_both(ops.module).out == "7\n7\n4\na literal\n5\n");
}

TEST_CASE("the counted path and on_destroy keep every ir instruction and event (VM-17)") {
    const Ops ops = ops_program();
    const ir::Function& main = ops.module.functions[0];
    // Without fusion (a step limit or a flow) every slot is its own plain instruction.
    std::deque<vm::Value> pool;
    std::uint32_t depth = 0;
    const std::vector<vm::Decoded> plain =
        vm::decode_for_run(ops.module, main, false, true, pool, depth);
    for (std::size_t pc = 0; pc < main.code.size(); ++pc) {
        CHECK(plain[pc].code == vm::code_of(main.code[pc].op));
    }
    CHECK(depth == 0U);
    CHECK(pool.empty());
    // The counted run steps every instruction but the three of the untaken tag 0 path.
    azri::VmFlow flow;
    azri::RunHooks counted;
    counted.flow = &flow;
    CHECK(run(ops.module, counted).out == "7\n7\n4\na literal\n5\n");
    CHECK(flow.steps == main.code.size() - 3);
    CHECK(flow.ops[static_cast<std::size_t>(Op::bind_local)] == 4U);
    CHECK(flow.ops[static_cast<std::size_t>(Op::push_string)] == 1U);
    // With on_destroy no verified code runs: the scope's end destroys s, then v (p was
    // moved, so no event), and the return the rebound p, fused or not.
    Outcome fused;
    Outcome generic;
    const std::vector<std::string> expected = {"main.s", "main.v", "main.p"};
    CHECK(events_of(ops.module, {}, fused) == expected);
    CHECK(events_of(ops.module, unfused(), generic) == expected);
    CHECK(fused.out == generic.out);
}

TEST_CASE("a bind_local is verified only where its local is never live (VM-17)") {
    // Bound again in each round of a loop, inside a scope that ends before the next.
    std::size_t bind_t = 0;
    const ir::Module scoped = rebinding_loop(true, bind_t);
    CHECK(codes_of(scoped)[bind_t] == vm::kVerifiedBind);
    CHECK(run_both(scoped).out == "0\n1\n2\n");
    // Without the scope the next round finds t live: the plain bind_local, which faults.
    const ir::Module unscoped = rebinding_loop(false, bind_t);
    CHECK(codes_of(unscoped)[bind_t] == vm::code_of(Op::bind_local));
    check_fault(unscoped);
    // Bound twice in one scope: the first verified, the second plain, which faults.
    const ir::Module twice = module_of({ir::push_int(Num::int64, 1), with(Op::bind_local, 0),
                                        ir::push_int(Num::int64, 2), with(Op::bind_local, 0)},
                                       int_locals({"x"}));
    const std::vector<vm::Code> codes = codes_of(twice);
    CHECK(codes[1] == vm::kVerifiedBind);
    CHECK(codes[3] == vm::code_of(Op::bind_local));
    check_fault(twice);
}

namespace {

// main with the hot built-ins: list = [5, 6]; print(list.length()); print(list[1]);
// s = "ab".concat("cd"); print(s.length()); print(s); d = {}; d["k"] = 9;
// print(d.contains_key("k")); print(d["k"]); d.remove("k"); print(d.contains_key("k")).
struct Builtins {
    ir::Module module;
    std::vector<std::pair<std::size_t, vm::Code>> expected;  // pc, code
};

Builtins builtins_program() {
    Builtins b;
    std::vector<ir::Instruction> code;
    const auto expect = [&b, &code](vm::Code which) { b.expected.emplace_back(here(code), which); };
    code.push_back(builtin(Builtin::vector_empty));
    code.push_back(with(Op::bind_local, 0));
    for (const std::int64_t item : {5, 6}) {
        code.push_back(with(Op::addr_local, 0));
        code.push_back(ir::push_int(Num::int64, item));
        expect(vm::kVectorPush);
        code.push_back(builtin(Builtin::vector_push));
        code.push_back(ir::make(Op::pop));
    }
    code.push_back(with(Op::addr_local, 0));
    expect(vm::kVectorLength);
    code.push_back(builtin(Builtin::vector_length));
    expect(vm::kIntegerText);
    print_top(code);
    code.push_back(with(Op::addr_local, 0));
    code.push_back(ir::push_int(Num::int64, 1));
    expect(vm::kIndexLoad);  // addr_index, then the load it covers
    code.push_back(ir::make(Op::addr_index, kSite));
    code.push_back(ir::make(Op::load));
    print_top(code);
    expect(vm::kPushString);
    code.push_back(ir::push_string("ab"));
    code.push_back(ir::push_string("cd"));
    expect(vm::kStringConcat);
    code.push_back(builtin(Builtin::string_concat));
    code.push_back(with(Op::bind_local, 2));
    code.push_back(with(Op::addr_local, 2));
    expect(vm::kStringLength);
    code.push_back(builtin(Builtin::string_length));
    print_top(code);
    code.push_back(with(Op::load_local, 2));
    print_text(code);
    code.push_back(builtin(Builtin::dictionary_empty));
    code.push_back(with(Op::bind_local, 1));
    code.push_back(with(Op::addr_local, 1));
    code.push_back(ir::push_string("k"));
    code.push_back(ir::push_int(Num::int64, 9));
    expect(vm::kDictionarySet);
    code.push_back(builtin(Builtin::dictionary_set));
    code.push_back(ir::make(Op::pop));
    for (const bool remove : {false, true}) {
        if (remove) {
            code.push_back(with(Op::addr_local, 1));
            code.push_back(ir::push_string("k"));
            expect(vm::kDictionaryRemove);
            code.push_back(builtin(Builtin::dictionary_remove));
            code.push_back(ir::make(Op::pop));
        }
        code.push_back(with(Op::addr_local, 1));
        code.push_back(ir::push_string("k"));
        expect(vm::kDictionaryHas);
        code.push_back(builtin(Builtin::dictionary_contains_key));
        print_top(code);  // a Bool: kIntegerText declines to the generic to_string
        if (!remove) {
            code.push_back(with(Op::addr_local, 1));
            code.push_back(ir::push_string("k"));
            expect(vm::kIndexLoad);  // d["k"], read
            code.push_back(ir::make(Op::addr_index, kSite));
            code.push_back(ir::make(Op::load));
            print_top(code);
        }
    }
    b.module = module_of(std::move(code), int_locals({"list", "d", "s"}));
    return b;
}

// list = [5]; d = {"k": 9}; then `tail`, whose addr_index or add is at kSite.
ir::Module failing(const std::vector<ir::Instruction>& tail) {
    std::vector<ir::Instruction> code = {
        builtin(Builtin::vector_empty), with(Op::bind_local, 0),
        with(Op::addr_local, 0), ir::push_int(Num::int64, 5), builtin(Builtin::vector_push),
        ir::make(Op::pop), builtin(Builtin::dictionary_empty), with(Op::bind_local, 1),
        with(Op::addr_local, 1), ir::push_string("k"), ir::push_int(Num::int64, 9),
        builtin(Builtin::dictionary_set), ir::make(Op::pop)};
    code.insert(code.end(), tail.begin(), tail.end());
    print_top(code);
    return module_of(std::move(code), int_locals({"list", "d"}));
}

}  // namespace

TEST_CASE("the hot built-ins run their own kernels in the fast loop (VM-17)") {
    const Builtins b = builtins_program();
    const std::vector<vm::Code> codes = codes_of(b.module);
    for (const std::pair<std::size_t, vm::Code>& entry : b.expected) {
        const std::size_t pc = entry.first;
        CAPTURE(pc);
        CHECK(codes[pc] == entry.second);
    }
    CHECK(run_both(b.module).out == "2\n6\n4\nabcd\ntrue\n9\nfalse\n");
}

TEST_CASE("the hot built-ins and d[key] panic and fault as the generic path (VM-17)") {
    const ir::Instruction index = ir::make(Op::addr_index, kSite);
    // list[1] of a one-item list: AZ-P0003 at the addr_index (kIndexLoad declines).
    const ir::Module past = failing({with(Op::addr_local, 0), ir::push_int(Num::int64, 1),
                                     index, ir::make(Op::load)});
    CHECK(codes_of(past)[15] == vm::kIndexLoad);
    check_panic(run_both(past), "AZ-P0003");
    // d["absent"]: AZ-P0013 at the addr_index, raised by kIndexLoad itself.
    const ir::Module absent = failing({with(Op::addr_local, 1), ir::push_string("absent"),
                                       index, ir::make(Op::load)});
    CHECK(codes_of(absent)[15] == vm::kIndexLoad);
    check_panic(run_both(absent), "AZ-P0013");
    // list.length() + (Int64 max): AZ-P0001 at the add, after kVectorLength.
    const ir::Module overflow = failing({with(Op::addr_local, 0),
                                         builtin(Builtin::vector_length),
                                         ir::push_int(Num::int64, kMax64),
                                         ir::make_num(Op::add, Num::int64, kSite)});
    CHECK(codes_of(overflow)[14] == vm::kVectorLength);
    check_panic(run_both(overflow), "AZ-P0001");
    // Declines: to_string of a Float64 (the generic one), and push onto a value that is no
    // vector's address, branch_tag on an Int64 and unwrap_payload of an Int64 (faults).
    const ir::Module real = module_of({ir::push_float(1.5), builtin(Builtin::to_string),
                                       builtin(Builtin::print), ir::make(Op::pop)},
                                      {});
    CHECK(codes_of(real)[1] == vm::kIntegerText);
    CHECK(run_both(real).out == "1.5\n");
    const ir::Module push = module_of({ir::push_int(Num::int64, 1), ir::push_int(Num::int64, 2),
                                       builtin(Builtin::vector_push), ir::make(Op::pop)},
                                      {});
    CHECK(codes_of(push)[2] == vm::kVectorPush);
    check_fault(push);
    const ir::Module tag = module_of({ir::push_int(Num::int64, 1), ir::make_branch({2, 2}),
                                      ir::make(Op::pop)},
                                     {});
    CHECK(codes_of(tag)[1] == vm::kVerifiedBranchTag);
    check_fault(tag);
    const ir::Module payload = module_of({ir::push_int(Num::int64, 1),
                                          ir::make(Op::unwrap_payload), ir::make(Op::pop)},
                                         {});
    CHECK(codes_of(payload)[1] == vm::kVerifiedUnwrap);
    check_fault(payload);
}

namespace {

// let list = []; let i = 0; while i < rounds { list.add("a String literal, ..."); i += 1 };
// print(list.length()).
ir::Module literal_loop(std::int64_t rounds) {
    std::vector<ir::Instruction> code = {builtin(Builtin::vector_empty), with(Op::bind_local, 0),
                                         ir::push_int(Num::int64, 0), with(Op::bind_local, 1)};
    const std::uint32_t test = here(code);
    code.push_back(with(Op::load_local, 1));
    code.push_back(ir::push_int(Num::int64, rounds));
    code.push_back(ir::make_num(Op::lt, Num::int64));
    const std::size_t exit = here(code);
    code.push_back(with(Op::jump_if_false, 0));  // set below
    code.push_back(with(Op::addr_local, 0));
    code.push_back(ir::push_string("a String literal, long enough for the heap"));
    code.push_back(builtin(Builtin::vector_push));
    code.push_back(ir::make(Op::pop));
    code.push_back(with(Op::load_local, 1));
    code.push_back(ir::push_int(Num::int64, 1));
    code.push_back(ir::make_num(Op::add, Num::int64));
    code.push_back(with(Op::store_local, 1));
    code.push_back(with(Op::jump, test));
    code[exit].a = here(code);
    code.push_back(with(Op::addr_local, 0));
    code.push_back(builtin(Builtin::vector_length));
    print_top(code);
    return module_of(std::move(code), int_locals({"list", "i"}));
}

// The allocations of one run of `module`.
std::int64_t allocations_of(const ir::Module& module, const azri::RunHooks& hooks) {
    const std::uint64_t before = azri_test_allocations.load();
    const Outcome outcome = run(module, hooks);
    const std::uint64_t after = azri_test_allocations.load();
    CHECK(outcome.result.exit_code == 0);
    return static_cast<std::int64_t>(after - before);
}

}  // namespace

TEST_CASE("a String literal is one cell made at decode, shared by every push (VM-17)") {
    const ir::Module module = module_of({ir::push_string("a literal, long enough for the heap"),
                                         ir::make(Op::pop)},
                                        {});
    std::deque<vm::Value> pool;
    std::uint32_t depth = 0;
    const std::vector<vm::Decoded> code =
        vm::decode_for_run(module, module.functions[0], true, true, pool, depth);
    REQUIRE(code[0].code == vm::kPushString);
    REQUIRE(pool.size() == 1U);
    const vm::Value& literal = vm::wide_constant(code[0]);
    CHECK(&literal == &pool.back());
    CHECK(literal.text() == "a literal, long enough for the heap");
    // What kPushString pushes is a copy: the literal's cell, one more reference.
    {
        std::vector<vm::Value> pushed;
        for (int round = 0; round < 100; ++round) {
            pushed.push_back(vm::wide_constant(code[0]));
        }
        for (const vm::Value& value : pushed) {
            CHECK(value.cell() == literal.cell());
        }
        CHECK(literal.cell_refs() == 101U);
    }
    CHECK(literal.cell_refs() == 1U);

    // A thousand more rounds of list.add(literal): fused, only the list's growth
    // allocates; counted, each push_string still makes its cell (and its text buffer).
    const std::int64_t fast =
        allocations_of(literal_loop(2000), {}) - allocations_of(literal_loop(1000), {});
    const std::int64_t counted = allocations_of(literal_loop(2000), unfused()) -
                                 allocations_of(literal_loop(1000), unfused());
    CAPTURE(fast);
    CAPTURE(counted);
    CHECK(fast < 100);
    CHECK(counted >= 1000);
    CHECK(run_both(literal_loop(3)).out == "3\n");
}

TEST_CASE("a string made from a literal never changes the literal (VM-17)") {
    // Three rounds of: s = "ab" (moved out of s, so the concat owns its receiver);
    // print("ab".concat("c") through s); print("ab").
    std::vector<ir::Instruction> code = {ir::push_int(Num::int64, 0), with(Op::bind_local, 0)};
    const std::uint32_t test = here(code);
    code.push_back(with(Op::load_local, 0));
    code.push_back(ir::push_int(Num::int64, 3));
    code.push_back(ir::make_num(Op::lt, Num::int64));
    const std::size_t exit = here(code);
    code.push_back(with(Op::jump_if_false, 0));  // set below
    code.push_back(ir::make(Op::scope_begin));
    const std::size_t literal = here(code);
    code.push_back(ir::push_string("ab"));
    code.push_back(with(Op::bind_local, 1));
    const std::size_t move = here(code);
    code.push_back(with(Op::move_local, 1));
    code.push_back(ir::push_string("c"));
    const std::size_t concat = here(code);
    code.push_back(builtin(Builtin::string_concat));
    print_text(code);
    code.push_back(ir::push_string("ab"));
    print_text(code);
    code.push_back(ir::make(Op::scope_end));
    code.push_back(with(Op::load_local, 0));
    code.push_back(ir::push_int(Num::int64, 1));
    code.push_back(ir::make_num(Op::add, Num::int64));
    code.push_back(with(Op::store_local, 0));
    code.push_back(with(Op::jump, test));
    code[exit].a = here(code);
    const ir::Module module = module_of(std::move(code), int_locals({"i", "s"}));
    const std::vector<vm::Code> codes = codes_of(module);
    CHECK(codes[literal] == vm::kPushString);
    CHECK(codes[move] == vm::kVerifiedMove);
    CHECK(codes[concat] == vm::kStringConcat);
    CHECK(run_both(module).out == "abc\nab\nabc\nab\nabc\nab\n");
}
