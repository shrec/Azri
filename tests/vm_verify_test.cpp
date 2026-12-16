#include <algorithm>
#include <cstddef>
#include <cstdint>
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
#include "azri/vm_verify.hpp"

// VM-10: the decode-time verifier and the codes of a verified function. Every program
// runs once without hooks (fused: a verified function on its verified codes) and once
// with a step limit far above its length (unfused: the generic helpers, which VM-10
// left as they were); both runs must give the same fault, or exit code, output and
// panic report. main prints through to_string and print, built-ins the verifier
// models like every other, so main is verified too; the code under test is function
// 1, `calc`, which main calls at kCall.
namespace {

namespace ir = azri::ir;
namespace vm = azri::vm_detail;
using ir::Builtin;
using ir::Num;
using ir::Op;
using vm::Family;
using vm::StaticKind;
using vm::Verdict;

constexpr std::int64_t kMax64 = std::numeric_limits<std::int64_t>::max();
constexpr std::int64_t kMin64 = std::numeric_limits<std::int64_t>::min();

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

constexpr azri::Span kSite = span_at(3, 5, 5);  // the operator under test in calc
constexpr azri::Span kCall = span_at(7, 1, 3);  // main's call of calc
constexpr std::string_view kStack = "\n  at calc calc.azr:3:5\n  at main calc.azr:7:1\n";

const ir::Type kInt64 = ir::make_type(ir::TypeKind::int64);
const ir::Type kFloat64 = ir::make_type(ir::TypeKind::float64);
const ir::Type kString = ir::make_type(ir::TypeKind::string);

ir::Instruction with(Op code, std::uint32_t a) {
    return ir::make_operand(code, a);
}

ir::Instruction i64(std::int64_t value) {
    return ir::push_int(Num::int64, value);
}

ir::Function function(std::string name, std::uint32_t params, std::vector<ir::Local> locals,
                      std::vector<ir::Instruction> code) {
    ir::Function out;
    out.name = std::move(name);
    out.param_count = params;
    out.locals = std::move(locals);
    out.result = kInt64;
    out.code = std::move(code);
    return out;
}

// `entry main`: `rounds` times, pushes `arguments`, calls function 1 at kCall and
// prints its result; then returns ExitCode.Success.
ir::Function main_calling(const std::vector<ir::Instruction>& arguments, int rounds = 1) {
    std::vector<ir::Instruction> body;
    for (int round = 0; round < rounds; ++round) {
        body.insert(body.end(), arguments.begin(), arguments.end());
        body.push_back(ir::make_operand(Op::call, 1, kCall));
        body.push_back(ir::make_builtin(Builtin::to_string));
        body.push_back(ir::make_builtin(Builtin::print));
        body.push_back(ir::make(Op::pop));
    }
    body.push_back(ir::make_variant(ir::kExitSuccessTag, false));
    body.push_back(ir::make(Op::ret));
    ir::Function out = function("main", 0, {}, std::move(body));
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

// main and calc, without parameters, its locals x, y and z of type `type`.
ir::Module calc_module(std::vector<ir::Instruction> code, const ir::Type& type) {
    return module_of({main_calling({}), function("calc", 0, {{"x", type}, {"y", type}, {"z", type}},
                                                 std::move(code))});
}

struct Outcome {
    azri::RunResult result;
    std::string out;
    std::string err;
    std::string fault;  // the std::logic_error a malformed function raised
};

Outcome run(const ir::Module& module, const azri::RunHooks& hooks) {
    Outcome outcome{};
    std::ostringstream out;
    std::ostringstream err;
    try {
        outcome.result = azri::run_module(module, {}, out, err, hooks);
    } catch (const std::logic_error& error) {
        outcome.fault = error.what();
    }
    outcome.out = out.str();
    outcome.err = err.str();
    return outcome;
}

azri::RunHooks counted(azri::RunHooks hooks = {}) {
    hooks.step_limit = 1000000;
    return hooks;
}

// Runs `module` fused, then counted: the same fault, or the same exit code, output,
// error text (the whole panic report) and panic. Returns the fused run.
Outcome run_both(const ir::Module& module) {
    const Outcome fast = run(module, {});
    const Outcome generic = run(module, counted());
    CHECK(fast.fault.find("invalid IR") == std::string::npos);  // the module itself is valid
    CHECK(fast.fault == generic.fault);
    CHECK(fast.result.exit_code == generic.result.exit_code);
    CHECK(fast.out == generic.out);
    CHECK(fast.err == generic.err);
    REQUIRE(fast.result.panic.has_value() == generic.result.panic.has_value());
    return fast;
}

// The §6.3 report of a panic at kSite in calc, called from main at kCall.
void check_panic(const Outcome& outcome, std::string_view code) {
    REQUIRE(outcome.fault.empty());
    REQUIRE(outcome.result.exit_code == 4);
    REQUIRE(outcome.result.panic.has_value());
    CHECK(outcome.result.panic->code == code);
    CHECK(outcome.result.panic->span.start == kSite.start);
    CHECK(outcome.result.panic->span.end == kSite.end);
    REQUIRE(outcome.err.size() >= kStack.size());
    CHECK(outcome.err.compare(outcome.err.size() - kStack.size(), kStack.size(), kStack) == 0);
}

// Function `index`'s code as a Machine without hooks runs it: decoded with fusion,
// specialized, then rewritten when the verifier accepts it.
std::vector<vm::Decoded> machine_code(const ir::Module& module, std::uint32_t index) {
    const ir::Function& function = module.functions[index];
    std::vector<vm::Decoded> code = vm::decode(function, true);
    vm::specialize(code);
    vm::rewrite_verified(code, vm::verify_function(module, function));
    return code;
}

// calc rejected with `verdict` at `pc`, its code left exactly as specialize made it.
void check_unverified(const ir::Module& module, Verdict verdict, std::size_t pc) {
    const vm::FunctionFacts facts = vm::verify_function(module, module.functions[1]);
    CHECK(facts.verdict == verdict);
    CHECK(facts.failed_pc == pc);
    std::vector<vm::Decoded> checked = vm::decode(module.functions[1], true);
    vm::specialize(checked);
    const std::vector<vm::Decoded> code = machine_code(module, 1);
    REQUIRE(code.size() == checked.size());
    for (std::size_t at = 0; at < code.size(); ++at) {
        CHECK(code[at].code == checked[at].code);
    }
}

// A code that runs on operands it takes as proven Int64, without a kind test.
bool int64_code(vm::Code code) {
    for (const Family family : {Family::stack_int64, Family::const_op_int64,
                                Family::locals_branch_int64, Family::const_branch_int64,
                                Family::const_store_int64, Family::locals_store_int64,
                                Family::op_store_int64}) {
        for (const Op op : vm::kOperators) {
            if (code == vm::family_code(family, op)) {
                return true;
            }
        }
    }
    return false;
}

// Where `left OP right` runs in calc: on the stack, or as the fused instruction.
enum class Form { stack, op_store, locals_store, const_store, const_op, locals_branch };

// calc's code for `form` (the operator at kSite, the result returned: a comparison's
// Bool, or 1 when locals_branch's holds and 0 when not) and the pc it is decoded at.
struct Calc {
    std::vector<ir::Instruction> code;
    std::size_t pc = 0;
};

Calc calc_code(Form form, Op code, const ir::Instruction& left, const ir::Instruction& right) {
    const ir::Instruction oper = ir::make_num(code, Num::int64, kSite);
    const ir::Instruction ret = ir::make(Op::ret);
    const ir::Instruction bind_x = with(Op::bind_local, 0);
    const ir::Instruction bind_y = with(Op::bind_local, 1);
    const ir::Instruction load_x = with(Op::load_local, 0);
    const ir::Instruction load_y = with(Op::load_local, 1);
    const ir::Instruction store_z = with(Op::store_local, 2);
    const ir::Instruction load_z = with(Op::load_local, 2);
    switch (form) {
        case Form::stack:
            return Calc{{left, right, oper, ret}, 2};
        case Form::op_store:
            return Calc{{left, right, oper, store_z, load_z, ret}, 2};
        case Form::locals_store:
            return Calc{{left, bind_x, right, bind_y, load_x, load_y, oper, store_z, load_z, ret}, 4};
        case Form::const_store:
            return Calc{{left, bind_x, load_x, right, oper, store_z, load_z, ret}, 2};
        case Form::const_op:  // kLocalConstOp does not fuse div: the plain div at 4
            return Calc{{left, bind_x, load_x, right, oper, ret}, code == Op::div ? 4U : 2U};
        case Form::locals_branch:
            return Calc{{left, bind_x, right, bind_y, load_x, load_y, oper,
                         with(Op::jump_if_false, 10), i64(1), ret, i64(0), ret},
                        4};
    }
    return Calc{};
}

// The code of calc's instruction under test when both operands are proven Int64.
vm::Code proven_code(Form form, Op code) {
    switch (form) {
        case Form::stack:
            return vm::family_code(Family::stack_int64, code);
        case Form::op_store:
            return vm::family_code(Family::op_store_int64, code);
        case Form::locals_store:
            return vm::family_code(Family::locals_store_int64, code);
        case Form::const_store:
            return vm::family_code(Family::const_store_int64, code);
        case Form::const_op:
            return vm::family_code(code == Op::div ? Family::stack_int64 : Family::const_op_int64,
                                   code);
        case Form::locals_branch:
            return vm::family_code(Family::locals_branch_int64, code);
    }
    return vm::kTrap;
}

std::vector<Form> forms_for(Op code) {
    if (vm::is_comparison(code)) {
        return {Form::stack, Form::const_op, Form::locals_branch};
    }
    return {Form::stack, Form::op_store, Form::locals_store, Form::const_store, Form::const_op};
}

// fn work(n: Int64) -> Int64 of bench/vm/loop.azr as the lowering emits it: the loop
// test at 4, `sum = sum + (i % 7)` at 8 and `i = i + 1` at 14; 21 and 22 (the
// trailing return of a non-Unit body) are never reached.
ir::Function work() {
    const ir::Instruction add = ir::make_num(Op::add, Num::int64, kSite);
    return function(
        "work", 1, {{"n", kInt64}, {"sum", kInt64}, {"i", kInt64}},
        {i64(0), with(Op::bind_local, 1), i64(0), with(Op::bind_local, 2),
         with(Op::load_local, 2), with(Op::load_local, 0), ir::make_num(Op::lt, Num::int64, kSite),
         with(Op::jump_if_false, 19), with(Op::load_local, 1), with(Op::load_local, 2), i64(7),
         ir::make_num(Op::rem, Num::int64, kSite), add, with(Op::store_local, 1),
         with(Op::load_local, 2), i64(1), add, with(Op::store_local, 2), with(Op::jump, 4),
         with(Op::load_local, 1), ir::make(Op::ret), ir::make(Op::push_unit), ir::make(Op::ret)});
}

}  // namespace

TEST_CASE("the verifier proves the depths, kinds and Int64 codes of loop.azr's work (VM-10)") {
    const ir::Module module = module_of({main_calling({i64(20)}), work()});
    const vm::FunctionFacts facts = vm::verify_function(module, module.functions[1]);
    REQUIRE(facts.verified());
    CHECK(facts.max_depth == 3);  // sum, i and 7 before the rem
    CHECK(facts.pcs[4].operands.empty());
    CHECK(facts.local(4, 0) == StaticKind::unknown);  // the parameter n
    CHECK(facts.local(4, 1) == StaticKind::int64);
    CHECK(facts.local(4, 2) == StaticKind::int64);
    CHECK(facts.operand(7, 0) == StaticKind::boolean);
    REQUIRE(facts.pcs[12].operands.size() == 2);
    CHECK(facts.operand(12, 0) == StaticKind::int64);
    CHECK(facts.operand(12, 1) == StaticKind::int64);
    CHECK_FALSE(facts.pcs[21].reached);

    const std::vector<vm::Decoded> code = machine_code(module, 1);
    CHECK(code[0].code == vm::kVerifiedPushInt);
    CHECK(code[4].code == vm::specialized(vm::kLocalsBranch, Op::lt));  // n is not proven
    CHECK(code[8].code == vm::kVerifiedLoad);
    CHECK(code[9].code == vm::family_code(Family::const_op_int64, Op::rem));
    CHECK(code[12].code == vm::family_code(Family::op_store_int64, Op::add));
    CHECK(code[14].code == vm::family_code(Family::const_store_int64, Op::add));
    CHECK(code[19].code == vm::kVerifiedLoad);
    CHECK(code[20].code == vm::kVerifiedRet);
    CHECK(code[21].code == vm::code_of(Op::push_unit));  // never reached: as decoded
    // The sum of i % 7 for i below 20.
    CHECK(run_both(module).out == "57\n");
    // main is verified: to_string is modeled and runs without its operand count; print,
    // a host built-in, keeps its own frame-bounded pop.
    REQUIRE(vm::verify_function(module, module.functions[0]).verified());
    const std::vector<vm::Decoded> main_code = machine_code(module, 0);
    CHECK(main_code[1].code == vm::kVerifiedCall);
    CHECK(main_code[2].code == vm::kVerifiedBuiltin);
    CHECK(main_code[3].code == vm::code_of(Op::call_builtin));
}

TEST_CASE("every built-in is modeled by its operand count, and a push into the trap counts") {
    for (std::size_t index = 0; index < ir::kBuiltinCount; ++index) {
        const auto builtin = static_cast<Builtin>(index);
        const std::uint32_t operands = vm::builtin_operands(builtin);
        CAPTURE(index);
        CHECK(operands <= 3);
        std::vector<ir::Instruction> code(operands, i64(1));
        code.push_back(ir::make_builtin(builtin));
        code.push_back(ir::make(Op::ret));
        const ir::Module enough = module_of({main_calling({}), function("calc", 0, {}, code)});
        const vm::FunctionFacts facts = vm::verify_function(enough, enough.functions[1]);
        CHECK(facts.verified());
        CHECK(facts.max_depth == std::max<std::uint32_t>(operands, 1));
        if (operands > 0) {
            code.erase(code.begin());  // one operand short
            const ir::Module short_one = module_of({main_calling({}), function("calc", 0, {}, code)});
            const vm::FunctionFacts rejected = vm::verify_function(short_one, short_one.functions[1]);
            CHECK(rejected.verdict == Verdict::underflow);
            CHECK(rejected.failed_pc == operands - 1);
        }
    }

    // Two pushes after the last return fall into the trap with two operands: the
    // reserved depth counts them although the trap has no facts.
    const ir::Module trap = module_of(
        {main_calling({}),
         function("calc", 0, {},
                  {ir::push_bool(true), with(Op::jump_if_false, 4), i64(7), ir::make(Op::ret),
                   i64(1), i64(2)})});
    const vm::FunctionFacts trap_facts = vm::verify_function(trap, trap.functions[1]);
    REQUIRE(trap_facts.verified());
    CHECK(trap_facts.max_depth == 2);
    CHECK(machine_code(trap, 1)[1].code == vm::kVerifiedBranchBool);
    CHECK(run_both(trap).out == "7\n");
}

TEST_CASE("a built-in of an unverified callee never pops below its frame (VM-10)") {
    // calc (verified) holds 5, calls g, drops its result and adds 5 + 1 on operands it
    // proved Int64. g (unverified: its checked_add has one operand in its frame) would
    // pop calc's 5 with its own 1 and push its result back, which leaves the stack the
    // size calc expects but a non-Int64 where calc's 5 was. The checked built-in faults
    // before it runs, so calc's Int64 code never sees that value.
    const ir::Function g = function(
        "g", 0, {},
        {i64(1), ir::make_builtin(Builtin::checked_add), i64(7), ir::make(Op::ret)});
    const ir::Module module = module_of(
        {main_calling({}),
         function("calc", 0, {},
                  {i64(5), ir::make_operand(Op::call, 2, kCall), ir::make(Op::pop), i64(1),
                   ir::make_num(Op::add, Num::int64, kSite), ir::make(Op::ret)}),
         g});
    REQUIRE(vm::verify_function(module, module.functions[1]).verified());
    CHECK(machine_code(module, 1)[4].code == vm::family_code(Family::stack_int64, Op::add));
    const vm::FunctionFacts g_facts = vm::verify_function(module, module.functions[2]);
    CHECK(g_facts.verdict == Verdict::underflow);
    CHECK(g_facts.failed_pc == 1);
    CHECK(run_both(module).fault ==
          "azri vm: malformed IR: operand stack underflow in a built-in");

    // With its operands in its own frame g runs, and calc adds on its own 5.
    const ir::Function fixed = function(
        "g", 0, {},
        {i64(1), i64(2), ir::make_builtin(Builtin::checked_add), ir::make(Op::pop), i64(7),
         ir::make(Op::ret)});
    ir::Module sound = module;
    sound.functions[2] = fixed;
    CHECK(vm::verify_function(sound, sound.functions[2]).verified());
    CHECK(run_both(sound).out == "6\n");
}

TEST_CASE("malformed functions stay unverified and run their checked codes with their faults") {
    // An add with one operand in its frame.
    const ir::Module underflow = module_of(
        {main_calling({}),
         function("calc", 0, {}, {i64(1), ir::make_num(Op::add, Num::int64, kSite), ir::make(Op::ret)})});
    check_unverified(underflow, Verdict::underflow, 1);
    CHECK(run_both(underflow).fault == "azri vm: malformed IR: operand stack underflow");

    // pc 4 is reached with one operand by the jump and with two by the fallthrough.
    const ir::Module merge = module_of(
        {main_calling({}), function("calc", 0, {},
                                    {i64(1), ir::push_bool(true), with(Op::jump_if_false, 4),
                                     i64(2), ir::make(Op::ret)})});
    check_unverified(merge, Verdict::merge_depth, 4);
    const Outcome merged = run_both(merge);
    CHECK(merged.fault.empty());
    CHECK(merged.out == "2\n");

    // A call of pair(a, b) with one operand.
    const ir::Function pair =
        function("pair", 2, {{"a", kInt64}, {"b", kInt64}},
                 {with(Op::load_local, 0), with(Op::load_local, 1),
                  ir::make_num(Op::add, Num::int64, {}), ir::make(Op::ret)});
    const ir::Module short_call = module_of(
        {main_calling({}),
         function("calc", 0, {}, {i64(1), ir::make_operand(Op::call, 2, kSite), ir::make(Op::ret)}),
         pair});
    check_unverified(short_call, Verdict::short_call, 1);
    CHECK(run_both(short_call).fault == "azri vm: malformed IR: call without its arguments");
    CHECK(vm::verify_function(short_call, short_call.functions[2]).verified());

    // scope_end without scope_begin.
    const ir::Module scope = module_of(
        {main_calling({}), function("calc", 0, {}, {ir::make(Op::scope_end), i64(1), ir::make(Op::ret)})});
    check_unverified(scope, Verdict::scope, 0);
    CHECK(run_both(scope).fault == "azri vm: malformed IR: scope_end without scope_begin");
}

TEST_CASE("Int64 codes of a verified function give the generic results, panics and spans") {
    const std::vector<std::pair<std::int64_t, std::int64_t>> pairs = {
        {7, 3}, {-7, 2}, {kMax64, 1}, {kMin64, 1}, {kMin64, -1}, {5, 0}, {kMax64, kMax64}, {-1, kMin64}};
    std::vector<Op> operators = {Op::add, Op::sub, Op::mul, Op::div, Op::rem};
    for (const Op code : {Op::eq, Op::ne, Op::lt, Op::le, Op::gt, Op::ge}) {
        operators.push_back(code);
    }
    for (const Op code : operators) {
        for (const Form form : forms_for(code)) {
            for (const auto& [left, right] : pairs) {
                const int op_index = static_cast<int>(code);
                const int form_index = static_cast<int>(form);
                const std::int64_t a = left;
                const std::int64_t b = right;
                CAPTURE(op_index);
                CAPTURE(form_index);
                CAPTURE(a);
                CAPTURE(b);
                const Calc calc = calc_code(form, code, i64(a), i64(b));
                const ir::Module module = calc_module(calc.code, kInt64);
                REQUIRE(vm::verify_function(module, module.functions[1]).verified());
                CHECK(machine_code(module, 1)[calc.pc].code == proven_code(form, code));
                run_both(module);
            }
        }
    }

    // Overflow and division by zero still panic, at the operator's span.
    struct Failure {
        Form form;
        Op code;
        std::int64_t left;
        std::int64_t right;
        std::string_view panic;
    };
    const std::vector<Failure> failures = {
        {Form::const_store, Op::add, kMax64, 1, "AZ-P0001"},
        {Form::locals_store, Op::mul, kMax64, 2, "AZ-P0001"},
        {Form::op_store, Op::sub, kMin64, 1, "AZ-P0001"},
        {Form::stack, Op::add, kMax64, 1, "AZ-P0001"},
        {Form::const_op, Op::mul, kMin64, -1, "AZ-P0001"},
        {Form::op_store, Op::div, kMin64, -1, "AZ-P0001"},
        {Form::const_op, Op::rem, kMin64, -1, "AZ-P0001"},
        {Form::stack, Op::div, 5, 0, "AZ-P0002"},
        {Form::const_store, Op::div, 7, 0, "AZ-P0002"},
        {Form::locals_store, Op::rem, 5, 0, "AZ-P0002"},
        {Form::const_op, Op::div, 5, 0, "AZ-P0002"},
    };
    for (const Failure& failure : failures) {
        const Calc calc =
            calc_code(failure.form, failure.code, i64(failure.left), i64(failure.right));
        const ir::Module module = calc_module(calc.code, kInt64);
        CHECK(machine_code(module, 1)[calc.pc].code == proven_code(failure.form, failure.code));
        check_panic(run_both(module), failure.panic);
    }

    // The cases above really reach the results compared.
    const auto output = [](Form form, Op code, std::int64_t left, std::int64_t right) {
        return run_both(calc_module(calc_code(form, code, i64(left), i64(right)).code, kInt64))
            .out;
    };
    CHECK(output(Form::const_store, Op::add, 40, 2) == "42\n");
    CHECK(output(Form::op_store, Op::rem, -7, 2) == "-1\n");
    CHECK(output(Form::locals_store, Op::sub, 3, 10) == "-7\n");
    CHECK(output(Form::stack, Op::mul, -6, 7) == "-42\n");
    CHECK(output(Form::const_op, Op::lt, 3, 5) == "true\n");
    CHECK(output(Form::locals_branch, Op::ge, 3, 5) == "0\n");
    CHECK(output(Form::locals_branch, Op::ne, 3, 5) == "1\n");
}

TEST_CASE("a local whose declared type is not Int64 never takes an Int64-unchecked code") {
    // Int64 values in locals declared String: every form that reads x or y.
    for (const Form form : {Form::locals_store, Form::const_store, Form::const_op, Form::locals_branch}) {
        const Op code = form == Form::locals_branch || form == Form::const_op ? Op::lt : Op::add;
        const int form_index = static_cast<int>(form);
        CAPTURE(form_index);
        const Calc calc = calc_code(form, code, i64(7), i64(3));
        const ir::Module module = calc_module(calc.code, kString);
        const vm::FunctionFacts facts = vm::verify_function(module, module.functions[1]);
        REQUIRE(facts.verified());
        CHECK(facts.local(calc.pc, 0) == StaticKind::unknown);
        CHECK_FALSE(int64_code(machine_code(module, 1)[calc.pc].code));
        CHECK(run_both(module).fault.empty());
    }

    // Declared Int64 but holding Float64 values: the stored kind is not the declared one.
    const Calc floats = calc_code(Form::locals_store, Op::add, ir::push_float(1.5), ir::push_float(2.0));
    const ir::Module mistyped = calc_module(floats.code, kInt64);
    CHECK_FALSE(int64_code(machine_code(mistyped, 1)[floats.pc].code));
    CHECK(run_both(mistyped).out == "3.5\n");

    // Declared Float64 and holding Float64: proven, but not Int64.
    const ir::Module real = calc_module(floats.code, kFloat64);
    const vm::FunctionFacts real_facts = vm::verify_function(real, real.functions[1]);
    CHECK(real_facts.local(floats.pc, 0) == StaticKind::float64);
    CHECK(machine_code(real, 1)[floats.pc].code ==
          vm::family_code(Family::locals_store_fast, Op::add));
    CHECK(run_both(real).out == "3.5\n");

    // Declared Int64 but addressed (addr_local x): never tracked.
    Calc addressed = calc_code(Form::const_store, Op::add, i64(40), i64(2));
    addressed.code.insert(addressed.code.begin(), {with(Op::addr_local, 0), ir::make(Op::pop)});
    const ir::Module address = calc_module(addressed.code, kInt64);
    CHECK(vm::verify_function(address, address.functions[1]).tracked[0] == -1);
    CHECK(machine_code(address, 1)[addressed.pc + 2].code ==
          vm::family_code(Family::const_store_fast, Op::add));
    CHECK(run_both(address).out == "42\n");

    // A local bound inside a scope is unit after its scope_end, and a moved one after
    // move_local: neither stays proven, so the add faults as the generic one does.
    for (const std::vector<ir::Instruction>& lost :
         {std::vector<ir::Instruction>{ir::make(Op::scope_begin), i64(5), with(Op::bind_local, 0),
                                       ir::make(Op::scope_end)},
          std::vector<ir::Instruction>{i64(5), with(Op::bind_local, 0), with(Op::move_local, 0),
                                       ir::make(Op::pop)}}) {
        std::vector<ir::Instruction> body = lost;
        const std::size_t at = body.size();  // the load_local x
        for (const ir::Instruction& in :
             {with(Op::load_local, 0), i64(1), ir::make_num(Op::add, Num::int64, kSite),
              ir::make(Op::ret)}) {
            body.push_back(in);
        }
        const ir::Module module = calc_module(body, kInt64);
        const vm::FunctionFacts facts = vm::verify_function(module, module.functions[1]);
        REQUIRE(facts.verified());
        CHECK(facts.local(at, 0) == StaticKind::unknown);
        const std::vector<vm::Decoded> code = machine_code(module, 1);
        CHECK(code[at].code == vm::specialized(vm::kLocalConstOp, Op::add));  // x + 1, checked
        CHECK_FALSE(int64_code(code[at + 2].code));
        CHECK(run_both(module).fault == "azri vm: malformed IR: operands of different types");
    }
}

TEST_CASE("moved flags are kept only with on_destroy, and its events are unchanged (VM-10)") {
    // calc(s: String) { let t = "t"; move t; let k: Int64 = 1; k = k + 1; k }, called
    // twice, so the second call reuses the frame and must start with clear flags.
    const ir::Function calc = function(
        "calc", 1, {{"s", kString}, {"t", kString}, {"k", kInt64}},
        {ir::push_string("t"), with(Op::bind_local, 1), with(Op::move_local, 1), ir::make(Op::pop),
         i64(1), with(Op::bind_local, 2), with(Op::load_local, 2), i64(1),
         ir::make_num(Op::add, Num::int64, kSite), with(Op::store_local, 2),
         with(Op::load_local, 2), ir::make(Op::ret)});
    const ir::Module module = module_of({main_calling({ir::push_string("a")}, 2), calc});
    REQUIRE(vm::verify_function(module, module.functions[1]).verified());
    CHECK(machine_code(module, 1)[6].code == vm::family_code(Family::const_store_int64, Op::add));
    CHECK(run_both(module).out == "2\n2\n");

    // The store reports k's old value; ret then destroys k and s, newest first, and
    // nothing for the moved t.
    const std::vector<std::string> one_call = {"calc.k", "calc.k", "calc.s"};
    std::vector<std::string> expected = one_call;
    expected.insert(expected.end(), one_call.begin(), one_call.end());
    for (const azri::RunHooks& base : {azri::RunHooks{}, counted()}) {
        std::vector<std::string> events;
        azri::RunHooks hooks = base;
        hooks.on_destroy = [&events](const azri::DestroyEvent& event) {
            events.push_back(std::string(event.function) + "." + std::string(event.local));
        };
        CHECK(run(module, hooks).out == "2\n2\n");
        CHECK(events == expected);
    }
}

TEST_CASE("an Int64 bit operator's result is never assumed: `m = x & 255`, then `m + 1`") {
    // LANG-2: calc binds x = -3, then m = x & 255, and returns m + 1. The verifier proves
    // both operands of the & Int64 but leaves its result Unknown (a bit operator's result
    // has its operands' type, any integer type), so m is Unknown and the fused add after
    // it keeps its checked kernel; calc stays verified and gives 254 in both runs.
    const ir::Module module = calc_module(
        {i64(-3), with(Op::bind_local, 0), with(Op::load_local, 0), i64(255),
         ir::make(Op::bit_and, kSite), with(Op::bind_local, 1), with(Op::load_local, 1), i64(1),
         ir::make_num(Op::add, Num::int64, kSite), ir::make(Op::ret)},
        kInt64);
    const vm::FunctionFacts facts = vm::verify_function(module, module.functions[1]);
    REQUIRE(facts.verified());
    CHECK(facts.operand(4, 0) == StaticKind::int64);
    CHECK(facts.operand(4, 1) == StaticKind::int64);
    CHECK(facts.operand(5, 0) == StaticKind::unknown);
    CHECK(facts.local(6, 1) == StaticKind::unknown);
    const std::vector<vm::Decoded> code = machine_code(module, 1);
    CHECK(code[4].code == vm::code_of(Op::bit_and));
    CHECK(code[6].code == vm::specialized(vm::kLocalConstOp, Op::add));
    CHECK_FALSE(int64_code(code[6].code));
    CHECK(run_both(module).out == "254\n");
}
