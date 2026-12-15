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

// VM-6: the fast paths of the uncounted loop and the store superinstructions give
// exactly what the generic helpers give. A run without hooks decodes with fusion
// and takes the fast paths; a run with a step limit far above its length decodes
// without fusion and runs the generic helpers. Every case runs one module both ways
// and compares the fault, or the exit code, output and panic report (AZ code, span
// and call stack).
namespace {

namespace ir = azri::ir;
namespace vm = azri::vm_detail;
using ir::Builtin;
using ir::Num;
using ir::Op;

constexpr std::int64_t kMax64 = std::numeric_limits<std::int64_t>::max();
constexpr std::int64_t kMin64 = std::numeric_limits<std::int64_t>::min();
constexpr std::int64_t kMax32 = std::numeric_limits<std::int32_t>::max();
constexpr std::int64_t kMin32 = std::numeric_limits<std::int32_t>::min();
constexpr std::uint64_t kMaxU64 = std::numeric_limits<std::uint64_t>::max();
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr double kMaxF64 = std::numeric_limits<double>::max();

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

// The operator (or call) site in main, and the operator site in a callee.
constexpr azri::Span kSite = span_at(3, 5, 5);
constexpr std::string_view kSiteText = "calc.azr:3:5-3:10";
constexpr azri::Span kCallee = span_at(5, 1, 3);
constexpr std::string_view kCalleeText = "calc.azr:5:1-5:4";

const ir::Type kInt64 = ir::make_type(ir::TypeKind::int64);

// The locals of the operator programs: the operands x and y, the store target z
// (bound to 0 first, so a store replaces a live local) and h (bound to 5, the
// target of an address operand). Their operand code starts at pc kStart.
constexpr std::uint32_t kX = 0;
constexpr std::uint32_t kY = 1;
constexpr std::uint32_t kZ = 2;
constexpr std::uint32_t kH = 3;
constexpr std::size_t kStart = 4;

// An instruction with operand a: a local slot, a jump target or a count.
ir::Instruction with(Op code, std::uint32_t a) {
    return ir::make_operand(code, a);
}

std::vector<ir::Local> int_locals(const std::vector<std::string>& names) {
    std::vector<ir::Local> out;
    for (const std::string& name : names) {
        out.push_back(ir::Local{name, kInt64});
    }
    return out;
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

// `entry main`: runs `body`, then returns ExitCode.Success.
ir::Function main_function(std::vector<ir::Instruction> body, std::vector<ir::Local> locals) {
    body.push_back(ir::make_variant(ir::kExitSuccessTag, false));
    body.push_back(ir::make(Op::ret));
    ir::Function out = function("main", 0, std::move(locals), std::move(body));
    out.result = ir::make_type(ir::TypeKind::exit_code);
    return out;
}

// Prints the value on top of the stack and drops print's unit.
void print_top(std::vector<ir::Instruction>& code) {
    code.push_back(ir::make_builtin(Builtin::to_string));
    code.push_back(ir::make_builtin(Builtin::print));
    code.push_back(ir::make(Op::pop));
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

// Hooks that make the VM decode without fusion and run the generic helpers, and
// change nothing else: no test here runs anywhere near this many instructions.
azri::RunHooks unfused(azri::RunHooks hooks = {}) {
    hooks.step_limit = 1000000;
    return hooks;
}

// A run's outcome, or the fault (std::logic_error) it threw instead.
struct Attempt {
    Outcome outcome;
    std::string fault;
};

Attempt attempt(const ir::Module& module, const azri::RunHooks& hooks) {
    Attempt out{};
    try {
        out.outcome = run(module, hooks);
    } catch (const std::logic_error& error) {
        out.fault = error.what();
    }
    return out;
}

// Runs `module` fused and fast, then unfused and generic: the same fault, or the
// same exit code, output, error text (the whole panic report) and panic. Returns
// the fast run.
Attempt run_both(const ir::Module& module) {
    const Attempt fast = attempt(module, {});
    const Attempt generic = attempt(module, unfused());
    CHECK(fast.fault.find("invalid IR") == std::string::npos);  // the module itself is valid
    CHECK(fast.fault == generic.fault);
    CHECK(fast.outcome.result.exit_code == generic.outcome.result.exit_code);
    CHECK(fast.outcome.out == generic.outcome.out);
    CHECK(fast.outcome.err == generic.outcome.err);
    REQUIRE(fast.outcome.result.panic.has_value() == generic.outcome.result.panic.has_value());
    if (fast.outcome.result.panic) {
        CHECK(fast.outcome.result.panic->code == generic.outcome.result.panic->code);
        CHECK(fast.outcome.result.panic->span.start == generic.outcome.result.panic->span.start);
        CHECK(fast.outcome.result.panic->span.end == generic.outcome.result.panic->span.end);
    }
    return fast;
}

// The §6.3 report: header with code and span, then the stack innermost first.
void check_panic(const Outcome& outcome, std::string_view code, std::string_view span_text,
                 std::string_view stack) {
    REQUIRE(outcome.result.exit_code == 4);
    REQUIRE(outcome.result.panic.has_value());
    CHECK(outcome.result.panic->code == code);
    const std::string head = "panic[" + std::string(code) + "]: " + std::string(span_text) + ": ";
    CHECK(outcome.err.rfind(head, 0) == 0);
    REQUIRE(outcome.err.size() >= stack.size());
    CHECK(outcome.err.compare(outcome.err.size() - stack.size(), stack.size(), stack) == 0);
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

// Runs `module` with on_destroy set, fused and unfused: the same output and the
// events `expected`, in that order, both ways.
void check_events(const ir::Module& module, const std::vector<std::string>& expected) {
    Outcome fast;
    Outcome generic;
    CHECK(events_of(module, {}, fast) == expected);
    CHECK(events_of(module, unfused(), generic) == expected);
    CHECK(fast.out == generic.out);
    CHECK(fast.result.exit_code == generic.result.exit_code);
}

// An operand: the one instruction that pushes it, and its name for the report.
struct Operand {
    std::string name;
    ir::Instruction push;
};

Operand i32(std::int64_t value) {
    return Operand{"Int32 " + std::to_string(value), ir::push_int(Num::int32, value)};
}

Operand i64(std::int64_t value) {
    return Operand{"Int64 " + std::to_string(value), ir::push_int(Num::int64, value)};
}

Operand u64(std::uint64_t value) {
    return Operand{"UInt64 " + std::to_string(value), ir::push_uint(value)};
}

Operand f64(double value) {
    return Operand{"Float64 " + std::to_string(value), ir::push_float(value)};
}

Operand text(const std::string& value) {
    return Operand{"String " + value, ir::push_string(value)};
}

Operand boolean(bool value) {
    return Operand{value ? "Bool true" : "Bool false", ir::push_bool(value)};
}

// A payload-less variant (an aggregate): ExitCode.Success or ExitCode.Failure.
Operand variant(bool success) {
    return Operand{success ? "Success" : "Failure",
                   ir::make_variant(success ? ir::kExitSuccessTag : ir::kExitFailureTag, false)};
}

// The address of h.
Operand address() {
    return Operand{"address of h", with(Op::addr_local, kH)};
}

struct Pair {
    Operand left;
    Operand right;
};

// Where `left OP right` runs: on the operand stack (plain operator), or as the
// fused instruction of the same name.
enum class Form { stack, op_store, locals_store, const_store, const_op, locals_branch, const_branch };

// The operator's num: the push_int's, so the constant forms fuse; else Int64, as
// the lowering leaves it.
Num num_of(const Operand& right) {
    return right.push.op == Op::push_int ? right.push.num : Num::int64;
}

// The operand code of `form`, from pc kStart: the operator at kSite, a store into z.
std::vector<ir::Instruction> operand_code(Form form, Op code, const Operand& left,
                                          const Operand& right) {
    const ir::Instruction oper = ir::make_num(code, num_of(right), kSite);
    const ir::Instruction bind_x = with(Op::bind_local, kX);
    const ir::Instruction bind_y = with(Op::bind_local, kY);
    const ir::Instruction load_x = with(Op::load_local, kX);
    const ir::Instruction load_y = with(Op::load_local, kY);
    const ir::Instruction store_z = with(Op::store_local, kZ);
    const ir::Instruction load_z = with(Op::load_local, kZ);
    switch (form) {
        case Form::stack:
            return {left.push, right.push, oper};
        case Form::op_store:
            return {left.push, right.push, oper, store_z, load_z};
        case Form::locals_store:
            return {left.push, bind_x, right.push, bind_y, load_x, load_y, oper, store_z, load_z};
        case Form::const_store:
            return {left.push, bind_x, load_x, right.push, oper, store_z, load_z};
        case Form::const_op:
        case Form::const_branch:
            return {left.push, bind_x, load_x, right.push, oper};
        case Form::locals_branch:
            return {left.push, bind_x, right.push, bind_y, load_x, load_y, oper};
    }
    return {};
}

// The module running `left CODE right` in `form` and printing the result; a branch
// form prints "yes" when the comparison holds, then "end".
ir::Module program(Form form, Op code, const Operand& left, const Operand& right) {
    std::vector<ir::Instruction> body = {ir::push_int(Num::int64, 5), with(Op::bind_local, kH),
                                         ir::push_int(Num::int64, 0), with(Op::bind_local, kZ)};
    const std::vector<ir::Instruction> part = operand_code(form, code, left, right);
    body.insert(body.end(), part.begin(), part.end());
    if (form == Form::locals_branch || form == Form::const_branch) {
        const auto end = static_cast<std::uint32_t>(body.size() + 4);
        body.push_back(with(Op::jump_if_false, end));
        body.push_back(ir::push_string("yes"));
        body.push_back(ir::make_builtin(Builtin::print));
        body.push_back(ir::make(Op::pop));
        body.push_back(ir::push_string("end"));
        body.push_back(ir::make_builtin(Builtin::print));
        body.push_back(ir::make(Op::pop));
    } else {
        print_top(body);
    }
    return module_of({main_function(std::move(body), int_locals({"x", "y", "z", "h"}))});
}

// The pc and compact opcode of the instruction under test in the fused decoding.
std::pair<std::size_t, vm::Code> fused_code(Form form, Op code) {
    switch (form) {
        case Form::stack:
            return {kStart + 2, vm::code_of(code)};
        case Form::op_store:
            return {kStart + 2, vm::kOpStore};
        case Form::locals_store:
            return {kStart + 4, vm::kLocalsStore};
        case Form::const_store:
            return {kStart + 2, vm::kLocalConstStore};
        case Form::const_op:  // kLocalConstOp does not fuse div
            return {kStart + 2, code == Op::div ? vm::code_of(Op::load_local) : vm::kLocalConstOp};
        case Form::locals_branch:
            return {kStart + 4, vm::kLocalsBranch};
        case Form::const_branch:
            return {kStart + 2, vm::kLocalConstBranch};
    }
    return {0, vm::kTrap};
}

// Runs `left CODE right` in `form` both ways, after checking that the fused
// decoding holds the instruction under test.
Attempt check_case(Form form, Op code, const Operand& left, const Operand& right) {
    const int form_index = static_cast<int>(form);
    const int op_index = static_cast<int>(code);
    CAPTURE(form_index);
    CAPTURE(op_index);
    CAPTURE(left.name);
    CAPTURE(right.name);
    const ir::Module module = program(form, code, left, right);
    const std::pair<std::size_t, vm::Code> fused = fused_code(form, code);
    std::vector<vm::Decoded> decoded = vm::decode(module.functions[0], true);
    REQUIRE(decoded[fused.first].code == fused.second);
    // The Machine runs a fused instruction under its operator's own code (VM-8).
    vm::specialize(decoded);
    const bool family = fused.second >= vm::kLocalConstOp && fused.second < vm::kTrap;
    CHECK(decoded[fused.first].code ==
          (family ? vm::specialized(fused.second, code) : fused.second));
    return run_both(module);
}

// The forms `left OP right` takes: the constant ones only with an integer constant
// on the right.
std::vector<Form> forms_for(bool comparison, const Operand& right) {
    std::vector<Form> out = comparison
                                ? std::vector<Form>{Form::stack, Form::locals_branch}
                                : std::vector<Form>{Form::stack, Form::op_store, Form::locals_store};
    if (right.push.op == Op::push_int) {
        out.push_back(Form::const_op);
        out.push_back(comparison ? Form::const_branch : Form::const_store);
    }
    return out;
}

const std::vector<Op> kArithmetic = {Op::add, Op::sub, Op::mul, Op::div, Op::rem};
const std::vector<Op> kComparisons = {Op::eq, Op::ne, Op::lt, Op::le, Op::gt, Op::ge};

void check_all(const std::vector<Pair>& pairs, const std::vector<Op>& operators,
               bool comparison) {
    for (const Pair& pair : pairs) {
        for (const Op code : operators) {
            for (const Form form : forms_for(comparison, pair.right)) {
                check_case(form, code, pair.left, pair.right);
            }
        }
    }
}

// Edge pairs of a signed kind in [low, high]: overflow of add, sub and mul at both
// ends, MIN / -1 and MIN % -1, a zero divisor, and signs mixed.
std::vector<Pair> signed_pairs(Operand (*make)(std::int64_t), std::int64_t low,
                               std::int64_t high) {
    const std::vector<std::pair<std::int64_t, std::int64_t>> values = {
        {7, 3},     {-7, 2},  {7, -2},    {high, 1},   {low, 1},  {low, -1}, {high, -1},
        {5, 0},     {0, 0},   {high, 2},  {low, 2},    {high, high}, {low, low}, {-1, low},
        {0, low},   {high, low}};
    std::vector<Pair> out;
    for (const auto& [a, b] : values) {
        out.push_back(Pair{make(a), make(b)});
    }
    return out;
}

std::vector<Pair> unsigned_pairs() {
    const std::uint64_t half = std::uint64_t{1} << 32;
    const std::vector<std::pair<std::uint64_t, std::uint64_t>> values = {
        {7, 3}, {3, 7}, {kMaxU64, 1}, {0, 1}, {kMaxU64, 2}, {5, 0}, {0, 0}, {half, half},
        {kMaxU64, kMaxU64}};
    std::vector<Pair> out;
    for (const auto& [a, b] : values) {
        out.push_back(Pair{u64(a), u64(b)});
    }
    return out;
}

std::vector<Pair> float_pairs() {
    const std::vector<std::pair<double, double>> values = {
        {7.5, 2.0}, {1.0, 0.0},   {-1.0, 0.0},  {0.0, 0.0},       {kNaN, 1.0},  {1.0, kNaN},
        {kNaN, kNaN}, {kInf, kInf}, {kInf, -kInf}, {kMaxF64, 2.0}, {-0.0, 0.0}, {2.0, 1.0}};
    std::vector<Pair> out;
    for (const auto& [a, b] : values) {
        out.push_back(Pair{f64(a), f64(b)});
    }
    return out;
}

// Operands of mismatched or non-numeric kinds: the generic helpers decide them.
std::vector<Pair> other_pairs() {
    return {Pair{i32(1), i64(1)},          Pair{i64(1), i32(1)},
            Pair{i64(1), u64(1)},          Pair{u64(1), i64(1)},
            Pair{i64(1), f64(1.0)},        Pair{f64(1.0), i64(1)},
            Pair{text("a"), text("b")},    Pair{text("b"), text("a")},
            Pair{text("a"), text("a")},    Pair{text("a"), i64(1)},
            Pair{boolean(true), boolean(true)}, Pair{boolean(true), boolean(false)},
            Pair{variant(true), variant(true)}, Pair{variant(true), variant(false)},
            Pair{address(), address()},    Pair{address(), i64(5)}};
}

// let i = 0; let sum = 0; let n = limit; while i < n { sum = sum + (i % 7);
// sum = sum + i; i = i + 1 }; print(sum). The loop test is kLocalsBranch at pc 6;
// the body holds kLocalConstOp at 11, kOpStore at 14, kLocalsStore at 16 and
// kLocalConstStore at 20.
ir::Function loop_main(std::int64_t limit) {
    const ir::Instruction add = ir::make_num(Op::add, Num::int64, kSite);
    std::vector<ir::Instruction> body = {
        ir::push_int(Num::int64, 0), with(Op::bind_local, 0),
        ir::push_int(Num::int64, 0), with(Op::bind_local, 1),
        ir::push_int(Num::int64, limit), with(Op::bind_local, 2),
        with(Op::load_local, 0), with(Op::load_local, 2),
        ir::make_num(Op::lt, Num::int64, kSite), with(Op::jump_if_false, 25),
        with(Op::load_local, 1), with(Op::load_local, 0),
        ir::push_int(Num::int64, 7), ir::make_num(Op::rem, Num::int64, kSite),
        add, with(Op::store_local, 1),
        with(Op::load_local, 1), with(Op::load_local, 0),
        add, with(Op::store_local, 1),
        with(Op::load_local, 0), ir::push_int(Num::int64, 1),
        add, with(Op::store_local, 0),
        with(Op::jump, 6), with(Op::load_local, 1)};
    print_top(body);
    return main_function(std::move(body), int_locals({"i", "sum", "n"}));
}

}  // namespace

TEST_CASE("arithmetic fast paths give the generic result, panic and fault on every edge") {
    check_all(signed_pairs(i32, kMin32, kMax32), kArithmetic, false);
    check_all(signed_pairs(i64, kMin64, kMax64), kArithmetic, false);
    check_all(unsigned_pairs(), kArithmetic, false);
    check_all(float_pairs(), kArithmetic, false);  // Float64 rem faults both ways

    // The cases above really reach the results, panics and faults compared.
    CHECK(check_case(Form::const_store, Op::add, i64(7), i64(3)).outcome.out == "10\n");
    CHECK(check_case(Form::op_store, Op::div, f64(1.0), f64(0.0)).outcome.out == "inf\n");
    CHECK(check_case(Form::locals_store, Op::rem, i32(-7), i32(2)).outcome.out == "-1\n");
    CHECK(check_case(Form::stack, Op::sub, u64(7), u64(3)).outcome.out == "4\n");
    CHECK_FALSE(check_case(Form::stack, Op::rem, f64(7.5), f64(2.0)).fault.empty());
}

TEST_CASE("arithmetic on mismatched or non-numeric kinds faults as the generic helpers") {
    for (const Pair& pair : other_pairs()) {
        for (const Op code : kArithmetic) {
            for (const Form form : forms_for(false, pair.right)) {
                CHECK_FALSE(check_case(form, code, pair.left, pair.right).fault.empty());
            }
        }
    }
}

TEST_CASE("comparison fast paths give the generic result for every kind, NaN and mismatch") {
    const std::vector<Pair> numbers = {
        Pair{i32(1), i32(2)},           Pair{i32(2), i32(1)},
        Pair{i32(2), i32(2)},           Pair{i32(kMin32), i32(kMax32)},
        Pair{i64(kMin64), i64(kMax64)}, Pair{i64(kMax64), i64(kMin64)},
        Pair{i64(-1), i64(1)},          Pair{i64(5), i64(5)},
        Pair{u64(kMaxU64), u64(1)},     Pair{u64(1), u64(kMaxU64)},
        Pair{u64(0), u64(0)}};
    check_all(numbers, kComparisons, true);
    check_all(float_pairs(), kComparisons, true);
    check_all(other_pairs(), kComparisons, true);

    CHECK(check_case(Form::stack, Op::le, f64(kNaN), f64(1.0)).outcome.out == "false\n");
    CHECK(check_case(Form::stack, Op::ne, f64(kNaN), f64(kNaN)).outcome.out == "true\n");
    CHECK(check_case(Form::locals_branch, Op::ge, f64(kNaN), f64(1.0)).outcome.out == "end\n");
    CHECK(check_case(Form::locals_branch, Op::eq, f64(-0.0), f64(0.0)).outcome.out ==
          "yes\nend\n");
    CHECK(check_case(Form::const_op, Op::lt, u64(1), u64(kMaxU64)).outcome.out == "true\n");
    CHECK(check_case(Form::const_branch, Op::gt, i32(kMin32), i32(0)).outcome.out == "end\n");
    // A mismatch is unequal but has no order.
    CHECK(check_case(Form::const_op, Op::eq, i32(1), i64(1)).outcome.out == "false\n");
    CHECK(check_case(Form::locals_branch, Op::ne, text("a"), i64(1)).outcome.out ==
          "yes\nend\n");
    CHECK_FALSE(check_case(Form::stack, Op::lt, i32(1), i64(1)).fault.empty());
}

TEST_CASE("a panic from a fast path or superinstruction has the generic code, span and stack") {
    struct Failure {
        Form form;
        Op code;
        Operand left;
        Operand right;
        std::string_view panic;
    };
    const std::vector<Failure> failures = {
        {Form::stack, Op::add, i64(kMax64), i64(1), "AZ-P0001"},
        {Form::op_store, Op::sub, i64(kMin64), i64(1), "AZ-P0001"},
        {Form::locals_store, Op::mul, i32(kMax32), i32(2), "AZ-P0001"},
        {Form::const_store, Op::div, i64(kMin64), i64(-1), "AZ-P0001"},
        {Form::const_op, Op::rem, i64(kMin64), i64(-1), "AZ-P0001"},
        {Form::stack, Op::rem, i32(kMin32), i32(-1), "AZ-P0001"},
        {Form::op_store, Op::div, i32(kMin32), i32(-1), "AZ-P0001"},
        {Form::const_op, Op::add, i32(kMax32), i32(1), "AZ-P0001"},
        {Form::const_store, Op::sub, u64(0), u64(1), "AZ-P0001"},
        {Form::locals_store, Op::rem, u64(5), u64(0), "AZ-P0002"},
        {Form::stack, Op::div, i64(5), i64(0), "AZ-P0002"},
        {Form::const_store, Op::rem, i32(5), i32(0), "AZ-P0002"},
    };
    for (const Failure& failure : failures) {
        const Attempt fast = check_case(failure.form, failure.code, failure.left, failure.right);
        check_panic(fast.outcome, failure.panic, kSiteText, "\n  at main calc.azr:3:5\n");
    }

    // bump(p) { p = p + 1; return p }, the add at kCallee fused into kLocalConstStore,
    // called from main at kSite: the callee's span, then main's call site.
    const ir::Function bump =
        function("bump", 1, int_locals({"p"}),
                 {with(Op::load_local, 0), ir::push_int(Num::int64, 1),
                  ir::make_num(Op::add, Num::int64, kCallee), with(Op::store_local, 0),
                  with(Op::load_local, 0), ir::make(Op::ret)});
    REQUIRE(vm::decode(bump, true)[0].code == vm::kLocalConstStore);
    const auto program_from = [&bump](std::int64_t start) {
        std::vector<ir::Instruction> body = {
            ir::push_int(Num::int64, start), with(Op::bind_local, 0), with(Op::load_local, 0),
            ir::make_operand(Op::call, 1, kSite), with(Op::bind_local, 1),
            with(Op::load_local, 1)};
        print_top(body);
        return module_of({main_function(std::move(body), int_locals({"a", "b"})), bump});
    };
    CHECK(run_both(program_from(40)).outcome.out == "41\n");
    check_panic(run_both(program_from(kMax64)).outcome, "AZ-P0001", kCalleeText,
                "\n  at bump calc.azr:5:1\n  at main calc.azr:3:5\n");
}

TEST_CASE("no store superinstruction spans a jump target") {
    struct Blocked {
        std::vector<ir::Instruction> code;
        vm::Code at_four;  // decoded pc 4, whose sequence a jump to pc 5 or 7 breaks
        vm::Code at_six;   // decoded pc 6, the operator
        std::string out;
    };
    const ir::Instruction add = ir::make_num(Op::add, Num::int64, kSite);
    const ir::Instruction load_x = with(Op::load_local, 0);
    const ir::Instruction store_x = with(Op::store_local, 0);
    const std::vector<Blocked> cases = {
        // x = 10; 100, then a jump onto `push_int 3; add; store_local x`: x = 103.
        {{ir::push_int(Num::int64, 10), with(Op::bind_local, 0), ir::push_int(Num::int64, 100),
          with(Op::jump, 5), load_x, ir::push_int(Num::int64, 3), add, store_x, load_x},
         vm::code_of(Op::load_local), vm::kOpStore, "103\n"},
        // A jump onto the second load_local of `x = x + x`: x = 100 + 10.
        {{ir::push_int(Num::int64, 10), with(Op::bind_local, 0), ir::push_int(Num::int64, 100),
          with(Op::jump, 5), load_x, load_x, add, store_x, load_x},
         vm::code_of(Op::load_local), vm::kOpStore, "110\n"},
        // A jump onto the store_local itself: x = 50; the three-instruction fusion
        // still forms, kOpStore does not.
        {{ir::push_int(Num::int64, 1), with(Op::bind_local, 0), ir::push_int(Num::int64, 50),
          with(Op::jump, 7), load_x, ir::push_int(Num::int64, 5), add, store_x, load_x},
         vm::kLocalConstOp, vm::code_of(Op::add), "50\n"},
    };
    for (const Blocked& blocked : cases) {
        std::vector<ir::Instruction> body = blocked.code;
        print_top(body);
        const ir::Function main = main_function(std::move(body), int_locals({"x"}));
        const std::vector<vm::Decoded> decoded = vm::decode(main, true);
        CHECK(decoded[4].code == blocked.at_four);
        CHECK(decoded[6].code == blocked.at_six);
        CHECK(run_both(module_of({main})).outcome.out == blocked.out);
    }
}

TEST_CASE("store_local of a String over a String and a struct over a struct, with on_destroy") {
    // s = "old"; s = "new"; print(s).
    const ir::Module strings = module_of({main_function(
        {ir::push_string("old"), with(Op::bind_local, 0), ir::push_string("new"),
         with(Op::store_local, 0), with(Op::load_local, 0), ir::make_builtin(Builtin::print),
         ir::make(Op::pop)},
        int_locals({"s"}))});
    CHECK(run_both(strings).outcome.out == "new\n");
    check_events(strings, {"main.s", "main.s"});  // the old value at the store, then s

    // p = {1, 2}; p = {3, 4}; print(p.1).
    const ir::Module structs = module_of({main_function(
        {ir::push_int(Num::int64, 1), ir::push_int(Num::int64, 2), with(Op::make_struct, 2),
         with(Op::bind_local, 0), ir::push_int(Num::int64, 3), ir::push_int(Num::int64, 4),
         with(Op::make_struct, 2), with(Op::store_local, 0), with(Op::load_local, 0),
         with(Op::get_field, 1), ir::make_builtin(Builtin::to_string),
         ir::make_builtin(Builtin::print), ir::make(Op::pop)},
        int_locals({"p"}))});
    CHECK(run_both(structs).outcome.out == "4\n");
    check_events(structs, {"main.p", "main.p"});

    // s = "a"; move s; s = "b": the moved value has no event at the store.
    const ir::Module moved = module_of({main_function(
        {ir::push_string("a"), with(Op::bind_local, 0), with(Op::move_local, 0),
         ir::make(Op::pop), ir::push_string("b"), with(Op::store_local, 0),
         with(Op::load_local, 0), ir::make_builtin(Builtin::print), ir::make(Op::pop)},
        int_locals({"s"}))});
    CHECK(run_both(moved).outcome.out == "b\n");
    check_events(moved, {"main.s"});
}

TEST_CASE("the loop of bench/vm/loop.azr fuses its stores and keeps its destroy events") {
    const ir::Function main = loop_main(20);
    const std::vector<vm::Decoded> decoded = vm::decode(main, true);
    CHECK(decoded[6].code == vm::kLocalsBranch);
    CHECK(decoded[10].code == vm::code_of(Op::load_local));
    CHECK(decoded[11].code == vm::kLocalConstOp);
    CHECK(decoded[14].code == vm::kOpStore);
    CHECK(decoded[14].target == 1);
    CHECK(decoded[14].source == &main.code[14]);
    CHECK(decoded[16].code == vm::kLocalsStore);
    CHECK(decoded[16].a == 1);
    CHECK(decoded[16].b == 0);
    CHECK(decoded[16].target == 1);
    CHECK(decoded[16].source == &main.code[18]);
    CHECK(decoded[20].code == vm::kLocalConstStore);
    CHECK(decoded[20].a == 0);
    CHECK(decoded[20].imm == 1);
    CHECK(decoded[20].target == 0);
    CHECK(decoded[20].source == &main.code[22]);
    // The sum of i % 7 + i for i below 20: 57 + 190.
    CHECK(run_both(module_of({main})).outcome.out == "247\n");

    // With on_destroy set every store reports the old value, fused or not; ret
    // then destroys n, sum and i, newest first.
    std::vector<std::string> expected;
    for (int round = 0; round < 3; ++round) {
        expected.insert(expected.end(), {"main.sum", "main.sum", "main.i"});
    }
    expected.insert(expected.end(), {"main.n", "main.sum", "main.i"});
    check_events(module_of({loop_main(3)}), expected);
}

TEST_CASE("a counted run of the fused loop still steps and stops at each ir instruction") {
    ir::Function main = loop_main(2);
    for (std::size_t pc = 0; pc < main.code.size(); ++pc) {
        const auto index = static_cast<std::uint32_t>(pc);
        main.code[pc].span = span_at(1 + index / 10, 1 + index % 10, 1);
    }
    const ir::Module module = module_of({main});
    // The pcs executed: the bindings, two rounds, the failing test, then the print
    // and the return.
    std::vector<std::size_t> trace = {0, 1, 2, 3, 4, 5};
    for (int round = 0; round < 2; ++round) {
        for (std::size_t pc = 6; pc <= 24; ++pc) {
            trace.push_back(pc);
        }
    }
    for (std::size_t pc = 6; pc <= 9; ++pc) {
        trace.push_back(pc);
    }
    for (std::size_t pc = 25; pc < main.code.size(); ++pc) {
        trace.push_back(pc);
    }

    azri::VmFlow flow;
    azri::RunHooks counted;
    counted.flow = &flow;
    CHECK(run(module, counted).out == "2\n");  // (0 + 0) + (1 + 1)
    CHECK(flow.steps == trace.size());
    for (std::size_t limit = 1; limit < trace.size(); ++limit) {
        CAPTURE(limit);
        azri::RunHooks hooks;
        hooks.step_limit = limit;
        const Outcome outcome = run(module, hooks);
        REQUIRE(outcome.result.panic.has_value());
        CHECK(outcome.result.panic->code == "AZ-P0010");
        CHECK(outcome.result.panic->span.start == main.code[trace[limit]].span.start);
    }
}

namespace {

// let x = MAX - 3; let one = 1; while true { body }; print(x), `body` from pc 6 adding
// 1 to x with its add at kSite: round four overflows.
ir::Module counting_loop(const std::vector<ir::Instruction>& body) {
    std::vector<ir::Instruction> code = {
        ir::push_int(Num::int64, kMax64 - 3), with(Op::bind_local, 0),
        ir::push_int(Num::int64, 1),          with(Op::bind_local, 1),
        ir::push_bool(true),                  with(Op::jump_if_false, 0)};
    code.insert(code.end(), body.begin(), body.end());
    code.push_back(with(Op::jump, 4));
    code[5].a = static_cast<std::uint32_t>(code.size());  // past the loop
    code.push_back(with(Op::load_local, 0));
    print_top(code);
    return module_of({main_function(std::move(code), int_locals({"x", "one"}))});
}

}  // namespace

TEST_CASE("a panic in an operator inside a loop reports the operator's span (VM-8)") {
    const ir::Instruction add = ir::make_num(Op::add, Num::int64, kSite);
    const ir::Instruction load_x = with(Op::load_local, 0);
    const ir::Instruction store_x = with(Op::store_local, 0);
    struct Body {
        std::vector<ir::Instruction> code;
        std::size_t pc;  // the add at kSite, as decoded
        vm::Code decoded;
    };
    const std::vector<Body> bodies = {
        {{load_x, ir::push_int(Num::int64, 1), add, store_x}, 6, vm::kLocalConstStore},
        {{load_x, with(Op::load_local, 1), add, store_x}, 6, vm::kLocalsStore},
        {{ir::push_int(Num::int64, 1), load_x, add, store_x}, 8, vm::kOpStore},
        // 1 + x on the stack, then + 0 into x: the plain add panics.
        {{ir::push_int(Num::int64, 1), load_x, add, ir::push_int(Num::int64, 0),
          ir::make_num(Op::add, Num::int64, span_at(9, 1, 1)), store_x},
         8, vm::code_of(Op::add)}};
    for (const Body& body : bodies) {
        const ir::Module module = counting_loop(body.code);
        REQUIRE(vm::decode(module.functions[0], true)[body.pc].code == body.decoded);
        check_panic(run_both(module).outcome, "AZ-P0001", kSiteText, "\n  at main calc.azr:3:5\n");
    }
}

TEST_CASE("a panic in a fused operator two calls deep reports every call site (VM-8)") {
    // inner(p) = p OP k, fused into kLocalConstOp at kCallee; outer(p) = inner(p), its
    // call at 7:1; main prints outer(start), its call at kSite.
    const auto program_with = [](Op code, std::int64_t k, std::int64_t start) {
        const ir::Function inner =
            function("inner", 1, int_locals({"p"}),
                     {with(Op::load_local, 0), ir::push_int(Num::int64, k),
                      ir::make_num(code, Num::int64, kCallee), ir::make(Op::ret)});
        const ir::Function outer =
            function("outer", 1, int_locals({"p"}),
                     {with(Op::load_local, 0), ir::make_operand(Op::call, 2, span_at(7, 1, 3)),
                      ir::make(Op::ret)});
        std::vector<ir::Instruction> body = {ir::push_int(Num::int64, start),
                                             ir::make_operand(Op::call, 1, kSite)};
        print_top(body);
        return module_of({main_function(std::move(body), {}), outer, inner});
    };
    REQUIRE(vm::decode(program_with(Op::add, 1, 0).functions[2], true)[0].code ==
            vm::kLocalConstOp);
    CHECK(run_both(program_with(Op::add, 1, 40)).outcome.out == "41\n");
    CHECK(run_both(program_with(Op::rem, 7, -40)).outcome.out == "-5\n");
    const std::string_view stack =
        "\n  at inner calc.azr:5:1\n  at outer calc.azr:7:1\n  at main calc.azr:3:5\n";
    check_panic(run_both(program_with(Op::add, 1, kMax64)).outcome, "AZ-P0001", kCalleeText,
                stack);
    check_panic(run_both(program_with(Op::mul, -1, kMin64)).outcome, "AZ-P0001", kCalleeText,
                stack);
    check_panic(run_both(program_with(Op::rem, 0, 5)).outcome, "AZ-P0002", kCalleeText, stack);
}

TEST_CASE("an Int64 result over a String local releases it, with the same events (VM-8)") {
    struct Store {
        Form form;
        std::vector<std::string> events;  // the store's, then ret's, newest first
    };
    const std::vector<Store> stores = {
        {Form::op_store, {"main.z", "main.z", "main.h"}},
        {Form::locals_store, {"main.z", "main.y", "main.x", "main.z", "main.h"}},
        {Form::const_store, {"main.z", "main.x", "main.z", "main.h"}}};
    for (const Store& store : stores) {
        // z holds the Int64 0 (the raw store), then the String "old" (owns a cell: the
        // generic assignment releases it).
        CHECK(check_case(store.form, Op::add, i64(7), i64(1)).outcome.out == "8\n");
        ir::Module module = program(store.form, Op::add, i64(7), i64(1));
        module.functions[0].code[2] = ir::push_string("old");
        CHECK(run_both(module).outcome.out == "8\n");
        check_events(module, store.events);
    }
}
