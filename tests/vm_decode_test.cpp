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

// VM-5: the decoded code and its fused instructions behave exactly as the ir
// instructions they stand for. A run with a step limit decodes without fusion, so
// running one module plainly and with a step limit far above its length compares
// the fused and the unfused execution of the same code.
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
constexpr std::int64_t kAllBits = -1;  // as a UInt64: its maximum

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

const std::vector<Num> kIntegers = {Num::int32, Num::int64, Num::uint64};

// push_int of `value` as `num`; a UInt64 takes the bits of `value`.
ir::Instruction constant(Num num, std::int64_t value) {
    return num == Num::uint64 ? ir::push_uint(static_cast<std::uint64_t>(value))
                              : ir::push_int(num, value);
}

ir::Instruction op(Op code, Num num = Num::int64, azri::Span span = {}) {
    return ir::make_num(code, num, span);
}

// An instruction with operand a: a local slot or a jump target.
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

// Hooks that make the VM decode without fusion and change nothing else: no test
// here runs anywhere near this many instructions.
azri::RunHooks unfused(azri::RunHooks hooks = {}) {
    hooks.step_limit = 1000000;
    return hooks;
}

// Runs `module` fused and unfused; both give the same exit code, output and report.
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

// The §6.3 report: header with code and span, then the stack innermost first.
void check_panic(const Outcome& outcome, std::string_view code, std::string_view span_text,
                 std::string_view stack) {
    REQUIRE(outcome.result.exit_code == 4);
    REQUIRE(outcome.result.panic.has_value());
    CHECK(outcome.result.panic->code == code);
    CHECK(outcome.result.panic->severity == azri::Severity::panic);
    const std::string head = "panic[" + std::string(code) + "]: " + std::string(span_text) + ": ";
    CHECK(outcome.err.rfind(head, 0) == 0);
    REQUIRE(outcome.err.size() >= stack.size());
    CHECK(outcome.err.compare(outcome.err.size() - stack.size(), stack.size(), stack) == 0);
}

void check_main_panic(const Outcome& outcome, std::string_view code) {
    check_panic(outcome, code, kSiteText, "\n  at main calc.azr:3:5\n");
}

// let x = value; print(x OP k), OP at kSite. The fusion candidate starts at pc 2.
ir::Function local_const_main(Num num, Op code, std::int64_t value, std::int64_t k) {
    std::vector<ir::Instruction> body = {constant(num, value), with(Op::bind_local, 0),
                                         with(Op::load_local, 0), constant(num, k),
                                         op(code, num, kSite)};
    print_top(body);
    return main_function(std::move(body), int_locals({"x"}));
}

// x OP k on small values, as to_string prints it.
std::string expected(Op code, std::int64_t x, std::int64_t k) {
    const auto flag = [](bool value) { return std::string(value ? "true" : "false"); };
    switch (code) {
        case Op::add:
            return std::to_string(x + k);
        case Op::sub:
            return std::to_string(x - k);
        case Op::mul:
            return std::to_string(x * k);
        case Op::rem:
            return std::to_string(x % k);
        case Op::lt:
            return flag(x < k);
        case Op::le:
            return flag(x <= k);
        case Op::gt:
            return flag(x > k);
        case Op::ge:
            return flag(x >= k);
        case Op::eq:
            return flag(x == k);
        case Op::ne:
            return flag(x != k);
        default:
            return "";
    }
}

// let i = 0; [let n = limit;] while i CMP n (or limit) { i = i + 1 }; print(i).
// With two_locals the loop test is load_local, load_local, CMP, jump_if_false at
// pc 4 and the increment at pc 8; else load_local, push_int, CMP, jump_if_false
// at pc 2 and the increment at pc 6.
ir::Function loop_main(Num num, Op compare, std::int64_t limit, bool two_locals) {
    std::vector<ir::Instruction> body = {constant(num, 0), with(Op::bind_local, 0)};
    if (two_locals) {
        body.push_back(constant(num, limit));
        body.push_back(with(Op::bind_local, 1));
    }
    const auto test = static_cast<std::uint32_t>(body.size());
    body.push_back(with(Op::load_local, 0));
    body.push_back(two_locals ? with(Op::load_local, 1) : constant(num, limit));
    body.push_back(op(compare, num));
    body.push_back(with(Op::jump_if_false, test + 9));
    body.push_back(with(Op::load_local, 0));
    body.push_back(constant(num, 1));
    body.push_back(op(Op::add, num, kSite));
    body.push_back(with(Op::store_local, 0));
    body.push_back(with(Op::jump, test));
    body.push_back(with(Op::load_local, 0));
    print_top(body);
    return main_function(std::move(body), int_locals({"i", "n"}));
}

// What loop_main prints for limit 5.
std::string loop_count(Op compare) {
    switch (compare) {
        case Op::lt:
        case Op::ne:
            return "5";
        case Op::le:
            return "6";
        default:
            return "0";
    }
}

const std::vector<Op> kComparisons = {Op::lt, Op::le, Op::gt, Op::ge, Op::eq, Op::ne};

}  // namespace

TEST_CASE("load_local, push_int and an operator fuse and give the plain result") {
    const std::vector<Op> operators = {Op::add, Op::sub, Op::mul, Op::rem, Op::lt,
                                       Op::le,  Op::gt,  Op::ge,  Op::eq,  Op::ne};
    const std::vector<std::pair<std::int64_t, std::int64_t>> operands = {{7, 3}, {5, 5}, {2, 6}};
    for (const Num num : kIntegers) {
        for (const Op code : operators) {
            for (const auto& [x, k] : operands) {
                const int num_index = static_cast<int>(num);
                const int op_index = static_cast<int>(code);
                const std::int64_t left = x;
                CAPTURE(num_index);
                CAPTURE(op_index);
                CAPTURE(left);
                const ir::Function main = local_const_main(num, code, x, k);
                REQUIRE(vm::decode(main, true)[2].code == vm::kLocalConstOp);
                const Outcome outcome = run_both(module_of({main}));
                if (num == Num::uint64 && code == Op::sub && x < k) {
                    check_main_panic(outcome, "AZ-P0001");  // 2 - 6 underflows UInt64
                } else {
                    CHECK(outcome.result.exit_code == 0);
                    CHECK(outcome.out == expected(code, x, k) + "\n");
                }
            }
        }
    }
}

TEST_CASE("a fused operator panics like the plain one, at the operator's span") {
    struct Failure {
        Num num;
        Op code;
        std::int64_t x;
        std::int64_t k;
        std::string_view panic;
    };
    const std::vector<Failure> failures = {
        {Num::int32, Op::add, kMax32, 1, "AZ-P0001"},
        {Num::int32, Op::sub, kMin32, 1, "AZ-P0001"},
        {Num::int32, Op::mul, kMax32, 2, "AZ-P0001"},
        {Num::int32, Op::rem, kMin32, -1, "AZ-P0001"},
        {Num::int32, Op::rem, 5, 0, "AZ-P0002"},
        {Num::int64, Op::add, kMax64, 1, "AZ-P0001"},
        {Num::int64, Op::sub, kMin64, 1, "AZ-P0001"},
        {Num::int64, Op::mul, kMax64, 2, "AZ-P0001"},
        {Num::int64, Op::rem, kMin64, -1, "AZ-P0001"},
        {Num::int64, Op::rem, 5, 0, "AZ-P0002"},
        {Num::uint64, Op::add, kAllBits, 1, "AZ-P0001"},
        {Num::uint64, Op::sub, 0, 1, "AZ-P0001"},
        {Num::uint64, Op::mul, kAllBits, 2, "AZ-P0001"},
        {Num::uint64, Op::rem, 5, 0, "AZ-P0002"},
    };
    for (const Failure& failure : failures) {
        const int num_index = static_cast<int>(failure.num);
        const int op_index = static_cast<int>(failure.code);
        CAPTURE(num_index);
        CAPTURE(op_index);
        const ir::Function main = local_const_main(failure.num, failure.code, failure.x, failure.k);
        REQUIRE(vm::decode(main, true)[2].code == vm::kLocalConstOp);
        check_main_panic(run_both(module_of({main})), failure.panic);
    }
}

TEST_CASE("a compare of two locals fused with jump_if_false loops as the plain code") {
    for (const Num num : kIntegers) {
        for (const Op compare : kComparisons) {
            const int num_index = static_cast<int>(num);
            const int op_index = static_cast<int>(compare);
            CAPTURE(num_index);
            CAPTURE(op_index);
            const ir::Function main = loop_main(num, compare, 5, true);
            const std::vector<vm::Decoded> decoded = vm::decode(main, true);
            REQUIRE(decoded[4].code == vm::kLocalsBranch);
            CHECK(decoded[4].b == 1);
            CHECK(decoded[4].target == 13);
            CHECK(decoded[8].code == vm::kLocalConstStore);
            const Outcome outcome = run_both(module_of({main}));
            CHECK(outcome.result.exit_code == 0);
            CHECK(outcome.out == loop_count(compare) + "\n");
        }
        // eq taken once: 0 == 0, then 1 == 0 leaves the loop.
        CHECK(run_both(module_of({loop_main(num, Op::eq, 0, true)})).out == "1\n");
    }
}

TEST_CASE("a compare of a local and a constant fused with jump_if_false loops as the plain code") {
    for (const Num num : kIntegers) {
        for (const Op compare : kComparisons) {
            const int num_index = static_cast<int>(num);
            const int op_index = static_cast<int>(compare);
            CAPTURE(num_index);
            CAPTURE(op_index);
            const ir::Function main = loop_main(num, compare, 5, false);
            const std::vector<vm::Decoded> decoded = vm::decode(main, true);
            REQUIRE(decoded[2].code == vm::kLocalConstBranch);
            CHECK(decoded[2].target == 11);
            CHECK(decoded[6].code == vm::kLocalConstStore);
            const Outcome outcome = run_both(module_of({main}));
            CHECK(outcome.result.exit_code == 0);
            CHECK(outcome.out == loop_count(compare) + "\n");
        }
        CHECK(run_both(module_of({loop_main(num, Op::eq, 0, false)})).out == "1\n");
    }
}

TEST_CASE("the decoder fuses only where no jump lands inside the sequence") {
    // pc 0-2: load_local, push_int, add; pc 3-6: load_local, push_int, lt, jump_if_false.
    const auto candidates = [](ir::Instruction extra) {
        std::vector<ir::Instruction> code = {
            with(Op::load_local, 0), constant(Num::int64, 1), op(Op::add),
            with(Op::load_local, 0), constant(Num::int64, 1), op(Op::lt),
            with(Op::jump_if_false, 0), std::move(extra), ir::make(Op::ret)};
        return function("f", 0, int_locals({"x"}), std::move(code));
    };
    const ir::Function unblocked = candidates(ir::make(Op::push_unit));
    const std::vector<vm::Decoded> fused = vm::decode(unblocked, true);
    REQUIRE(fused.size() == unblocked.code.size() + 1);
    CHECK(fused[0].code == vm::kLocalConstOp);
    CHECK(fused[0].op == Op::add);
    CHECK(fused[0].imm == 1);
    CHECK(fused[0].source == &unblocked.code[2]);
    CHECK(fused[1].code == vm::code_of(Op::push_int));  // covered slots stay plain
    CHECK(fused[3].code == vm::kLocalConstBranch);
    CHECK(fused[3].op == Op::lt);
    CHECK(fused[3].target == 0);
    CHECK(fused[3].source == &unblocked.code[5]);
    CHECK(fused.back().code == vm::kTrap);

    struct Blocked {
        ir::Instruction extra;
        vm::Code first;   // decoded pc 0
        vm::Code second;  // decoded pc 3
    };
    const std::vector<Blocked> cases = {
        {with(Op::jump, 1), vm::code_of(Op::load_local), vm::kLocalConstBranch},
        {with(Op::jump_if_false, 2), vm::code_of(Op::load_local), vm::kLocalConstBranch},
        {with(Op::and_then, 4), vm::kLocalConstOp, vm::code_of(Op::load_local)},
        {with(Op::or_else, 5), vm::kLocalConstOp, vm::code_of(Op::load_local)},
        // A target on the jump_if_false still lets the three-instruction fusion form.
        {ir::make_branch({7, 6}), vm::kLocalConstOp, vm::kLocalConstOp},
        // A target on the first instruction blocks nothing.
        {with(Op::jump, 3), vm::kLocalConstOp, vm::kLocalConstBranch},
    };
    for (const Blocked& blocked : cases) {
        const int extra_op = static_cast<int>(blocked.extra.op);
        CAPTURE(extra_op);
        const std::vector<vm::Decoded> decoded = vm::decode(candidates(blocked.extra), true);
        CHECK(decoded[0].code == blocked.first);
        CHECK(decoded[3].code == blocked.second);
    }

    // An operator whose num differs from the push_int's is not fused.
    const ir::Function mixed =
        function("g", 0, int_locals({"x"}),
                 {with(Op::load_local, 0), constant(Num::int32, 1), op(Op::add, Num::int64),
                  ir::make(Op::ret)});
    CHECK(vm::decode(mixed, true)[0].code == vm::code_of(Op::load_local));

    // Without fusion every slot is its own instruction.
    const std::vector<vm::Decoded> plain = vm::decode(unblocked, false);
    REQUIRE(plain.size() == unblocked.code.size() + 1);
    for (std::size_t pc = 0; pc < unblocked.code.size(); ++pc) {
        CHECK(plain[pc].code == vm::code_of(unblocked.code[pc].op));
        CHECK(plain[pc].source == &unblocked.code[pc]);
    }
    CHECK(plain.back().code == vm::kTrap);
}

TEST_CASE("a jump into a would-be fused sequence runs as the plain code") {
    // let x = 10; 100 then jump over load_local x onto `push_int 3; add`: 103.
    const ir::Function into_push = main_function(
        {constant(Num::int64, 10), with(Op::bind_local, 0), constant(Num::int64, 100),
         with(Op::jump, 5), with(Op::load_local, 0), constant(Num::int64, 3),
         op(Op::add, Num::int64, kSite), ir::make_builtin(Builtin::to_string),
         ir::make_builtin(Builtin::print), ir::make(Op::pop)},
        int_locals({"x"}));
    CHECK(vm::decode(into_push, true)[4].code == vm::code_of(Op::load_local));
    CHECK(run_both(module_of({into_push})).out == "103\n");

    // 100 and 3 then jump onto the add itself: 103.
    const ir::Function into_operator = main_function(
        {constant(Num::int64, 10), with(Op::bind_local, 0), constant(Num::int64, 100),
         constant(Num::int64, 3), with(Op::jump, 7), with(Op::load_local, 0),
         constant(Num::int64, 3), op(Op::add, Num::int64, kSite),
         ir::make_builtin(Builtin::to_string), ir::make_builtin(Builtin::print),
         ir::make(Op::pop)},
        int_locals({"x"}));
    CHECK(vm::decode(into_operator, true)[5].code == vm::code_of(Op::load_local));
    CHECK(run_both(module_of({into_operator})).out == "103\n");

    // false then jump onto the jump_if_false of `x < 5`: it jumps to "end".
    const ir::Function into_branch = main_function(
        {constant(Num::int64, 1), with(Op::bind_local, 0), ir::push_bool(false),
         with(Op::jump, 7), with(Op::load_local, 0), constant(Num::int64, 5), op(Op::lt),
         with(Op::jump_if_false, 11), ir::push_string("fell through"),
         ir::make_builtin(Builtin::print), ir::make(Op::pop), ir::push_string("end"),
         ir::make_builtin(Builtin::print), ir::make(Op::pop)},
        int_locals({"x"}));
    CHECK(vm::decode(into_branch, true)[4].code == vm::kLocalConstOp);
    CHECK(run_both(module_of({into_branch})).out == "end\n");
}

TEST_CASE("a fused operator on a local that is not an integer does what the plain one did") {
    // A String compares unequal to an integer: false, no fault.
    const ir::Function text_eq = main_function(
        {ir::push_string("a"), with(Op::bind_local, 0), with(Op::load_local, 0),
         constant(Num::int64, 1), op(Op::eq), ir::make_builtin(Builtin::to_string),
         ir::make_builtin(Builtin::print), ir::make(Op::pop)},
        int_locals({"s"}));
    CHECK(vm::decode(text_eq, true)[2].code == vm::kLocalConstOp);
    CHECK(run_both(module_of({text_eq})).out == "false\n");

    // Ordering a String against an integer, or adding to a Ref, is malformed IR.
    for (const Op code : {Op::lt, Op::add}) {
        const bool through_ref = code == Op::add;
        std::vector<ir::Instruction> body = {ir::push_string("a"), with(Op::bind_local, 0)};
        if (through_ref) {
            body.push_back(with(Op::addr_local, 0));
            body.push_back(with(Op::bind_local, 1));
        }
        body.push_back(with(Op::load_local, through_ref ? 1 : 0));
        body.push_back(constant(Num::int64, 1));
        body.push_back(op(code));
        body.push_back(ir::make(Op::pop));
        const ir::Module module = module_of({main_function(std::move(body), int_locals({"s", "r"}))});
        CHECK_THROWS_AS(run(module), std::logic_error);
        CHECK_THROWS_AS(run(module, unfused()), std::logic_error);
    }
}

TEST_CASE("step_limit counts ir instructions and stops at the same one with fusion candidates") {
    ir::Function main = loop_main(Num::int64, Op::lt, 3, true);
    for (std::size_t pc = 0; pc < main.code.size(); ++pc) {
        const auto index = static_cast<std::uint32_t>(pc);
        main.code[pc].span = span_at(1 + index / 10, 1 + index % 10, 1);
    }
    const std::vector<vm::Decoded> decoded = vm::decode(main, true);
    REQUIRE(decoded[4].code == vm::kLocalsBranch);
    REQUIRE(decoded[8].code == vm::kLocalConstStore);
    const ir::Module module = module_of({main});

    // The pcs executed: the four bindings, three rounds of test and increment, the
    // failing test, then print and return.
    std::vector<std::size_t> trace = {0, 1, 2, 3};
    for (int round = 0; round < 3; ++round) {
        for (std::size_t pc = 4; pc <= 12; ++pc) {
            trace.push_back(pc);
        }
    }
    for (std::size_t pc : {4, 5, 6, 7, 13, 14, 15, 16, 17, 18}) {
        trace.push_back(pc);
    }
    REQUIRE(trace.size() == 41);

    azri::VmFlow flow;
    azri::RunHooks counted;
    counted.flow = &flow;
    const Outcome flowed = run(module, counted);
    CHECK(flowed.out == "3\n");
    CHECK(flow.steps == trace.size());
    CHECK(flow.ops[static_cast<std::size_t>(Op::load_local)] == 12);
    CHECK(flow.ops[static_cast<std::size_t>(Op::push_int)] == 5);
    CHECK(flow.ops[static_cast<std::size_t>(Op::lt)] == 4);
    CHECK(flow.ops[static_cast<std::size_t>(Op::jump_if_false)] == 4);
    CHECK(flow.ops[static_cast<std::size_t>(Op::add)] == 3);

    for (std::size_t limit = 1; limit <= trace.size(); ++limit) {
        CAPTURE(limit);
        azri::RunHooks hooks;
        hooks.step_limit = limit;
        const Outcome outcome = run(module, hooks);
        if (limit == trace.size()) {
            CHECK(outcome.result.exit_code == 0);
            CHECK(outcome.out == "3\n");
            continue;
        }
        REQUIRE(outcome.result.panic.has_value());
        CHECK(outcome.result.panic->code == "AZ-P0010");
        CHECK(outcome.result.panic->span.start == main.code[trace[limit]].span.start);
        CHECK(outcome.result.panic->span.end == main.code[trace[limit]].span.end);
    }
}

TEST_CASE("running past the last instruction faults before the step limit, as before") {
    ir::Function main = function("main", 0, {}, {ir::make(Op::push_unit), ir::make(Op::pop)});
    main.result = ir::make_type(ir::TypeKind::exit_code);
    const ir::Module module = module_of({main});
    CHECK_THROWS_AS(run(module), std::logic_error);
    azri::RunHooks exact;
    exact.step_limit = 2;
    CHECK_THROWS_AS(run(module, exact), std::logic_error);
    azri::RunHooks short_limit;
    short_limit.step_limit = 1;
    const Outcome outcome = run(module, short_limit);
    REQUIRE(outcome.result.panic.has_value());
    CHECK(outcome.result.panic->code == "AZ-P0010");
}

TEST_CASE("destroy events and the panic call stack are unchanged across calls") {
    // bump(p) { let q = p + 1; return q }, the add at kCallee, fused.
    const ir::Function bump = function(
        "bump", 1, int_locals({"p", "q"}),
        {with(Op::load_local, 0), constant(Num::int64, 1), op(Op::add, Num::int64, kCallee),
         with(Op::bind_local, 1), with(Op::load_local, 1), ir::make(Op::ret)});
    REQUIRE(vm::decode(bump, true)[0].code == vm::kLocalConstOp);
    // main: let a = start; let b = bump(a) (the call at kSite); print(b).
    const auto program = [&bump](std::int64_t start) {
        std::vector<ir::Instruction> body = {
            constant(Num::int64, start), with(Op::bind_local, 0), with(Op::load_local, 0),
            ir::make_operand(Op::call, 1, kSite), with(Op::bind_local, 1),
            with(Op::load_local, 1)};
        print_top(body);
        return module_of({main_function(std::move(body), int_locals({"a", "b"})), bump});
    };
    const auto events_of = [](const ir::Module& module, azri::RunHooks hooks, Outcome& outcome) {
        std::vector<std::string> events;
        hooks.on_destroy = [&events](const azri::DestroyEvent& event) {
            events.push_back(std::string(event.function) + "." + std::string(event.local));
        };
        outcome = run(module, hooks);
        return events;
    };

    const ir::Module returns = program(40);
    Outcome fused;
    Outcome plain;
    const std::vector<std::string> fused_events = events_of(returns, {}, fused);
    const std::vector<std::string> plain_events = events_of(returns, unfused(), plain);
    const std::vector<std::string> expected_events = {"bump.q", "bump.p", "main.b", "main.a"};
    CHECK(fused_events == expected_events);
    CHECK(plain_events == expected_events);
    CHECK(fused.out == "41\n");
    CHECK(plain.out == "41\n");

    // bump(Int64 max) overflows in the fused add: the callee's span, then main's call.
    const ir::Module overflows = program(kMax64);
    const std::vector<std::string> panic_events = events_of(overflows, {}, fused);
    CHECK(events_of(overflows, unfused(), plain).empty());
    CHECK(panic_events.empty());  // a panic runs no destructor
    const std::string_view stack = "\n  at bump calc.azr:5:1\n  at main calc.azr:3:5\n";
    check_panic(fused, "AZ-P0001", kCalleeText, stack);
    check_panic(plain, "AZ-P0001", kCalleeText, stack);
    CHECK(fused.err == plain.err);
}

namespace {

// VM-16: the place chains decode fuses. Appends `more` to `code`.
void add(std::vector<ir::Instruction>& code, std::initializer_list<ir::Instruction> more) {
    code.insert(code.end(), more);
}

// A struct of two Int64 fields, a and b, bound to local 0.
std::vector<ir::Instruction> pair_in_s(std::int64_t a, std::int64_t b) {
    return {constant(Num::int64, a), constant(Num::int64, b), with(Op::make_struct, 2),
            with(Op::bind_local, 0)};
}

// Prints field `field` of local `local`: addr_local; addr_field; load (kLocalFieldLoad).
void print_field(std::vector<ir::Instruction>& code, std::uint32_t local, std::uint32_t field) {
    add(code, {with(Op::addr_local, local), with(Op::addr_field, field), ir::make(Op::load)});
    print_top(code);
}

// addr_local x; deref; addr_field f: a chain through the Ref, Mut or box in local x.
void through(std::vector<ir::Instruction>& code, std::uint32_t local, std::uint32_t field) {
    add(code, {with(Op::addr_local, local), ir::make(Op::deref), with(Op::addr_field, field)});
}

// The decoding the uncounted loop runs, before specialize: fused, then classified.
std::vector<vm::Decoded> classified(const ir::Function& function) {
    std::vector<vm::Decoded> code = vm::decode(function, true);
    vm::classify_addresses(function, code);
    return code;
}

vm::Code addr_code(vm::AddressUse use) {
    return static_cast<vm::Code>(vm::kRefFieldAddr + static_cast<vm::Code>(use));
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

// bench/vm/fields.azr's step(counter: Mut<Counter>, i) as lowered: counter.count =
// counter.count + 1 (pc 0-9) and counter.last = i (pc 10-14), then it returns 0.
ir::Function fields_step() {
    std::vector<ir::Instruction> code;
    through(code, 0, 0);  // pc 0: the store's target
    through(code, 0, 0);  // pc 3: with the load, a read
    add(code, {ir::make(Op::load), constant(Num::int64, 1), op(Op::add, Num::int64, kSite),
               ir::make(Op::store)});
    through(code, 0, 1);  // pc 10: the store's target
    add(code, {with(Op::load_local, 1), ir::make(Op::store), constant(Num::int64, 0),
               ir::make(Op::ret)});
    return function("step", 2, int_locals({"counter", "i"}), std::move(code));
}

}  // namespace

TEST_CASE("a field chain through a Mut reads and writes as the plain code (VM-16)") {
    const ir::Function step = fields_step();
    const std::vector<vm::Decoded> decoded = classified(step);
    // Each chain keeps the AddressUse of the addr_field it covers (pc 2, 5, 12):
    // counter.count's target escapes (an addr_local follows it), counter.last's is a
    // write (a local, then the store), the one before the load a read.
    const auto use = [](vm::AddressUse of) { return static_cast<std::uint32_t>(of); };
    CHECK(decoded[0].code == addr_code(vm::AddressUse::escape));
    CHECK(decoded[0].target == decoded[2].target);
    CHECK(decoded[2].target == use(vm::AddressUse::escape));
    CHECK(decoded[3].code == vm::kRefFieldLoad);
    CHECK(decoded[3].target == decoded[5].target);
    CHECK(decoded[5].target == use(vm::AddressUse::read));
    CHECK(decoded[10].code == addr_code(vm::AddressUse::write));
    CHECK(decoded[10].target == decoded[12].target);
    CHECK(decoded[12].target == use(vm::AddressUse::write));
    CHECK((decoded[3].a == 0 && decoded[10].b == 1 && decoded[3].source == &step.code[5]));
    // Without fusion (the counted loop, flow.py) every slot stays plain.
    const std::vector<vm::Decoded> plain = vm::decode(step, false);
    for (std::size_t pc = 0; pc < step.code.size(); ++pc) {
        CHECK(plain[pc].code == vm::code_of(step.code[pc].op));
    }

    // main: s = {0, 0}; step(mut s, i) for i in 5, 6, 7; print(s.a); print(s.b).
    std::vector<ir::Instruction> body = pair_in_s(0, 0);
    for (std::int64_t i = 5; i <= 7; ++i) {
        add(body, {with(Op::addr_local, 0), constant(Num::int64, i),
                   ir::make_operand(Op::call, 1, kSite), ir::make(Op::pop)});
    }
    print_field(body, 0, 0);  // pc 16
    print_field(body, 0, 1);
    const ir::Function main = main_function(std::move(body), int_locals({"s"}));
    REQUIRE(classified(main)[16].code == vm::kLocalFieldLoad);
    const ir::Module module = module_of({main, step});
    CHECK(run_both(module).out == "3\n7\n");

    // The counted loop runs every ir instruction: main's 30, and step's 17 three times.
    azri::VmFlow flow;
    azri::RunHooks counted;
    counted.flow = &flow;
    CHECK(run(module, counted).out == "3\n7\n");
    CHECK(flow.steps == 30 + 3 * 17);
}

TEST_CASE("a fused field write unshares a copied struct and an escaping address pins it (VM-16)") {
    // s = {1, 2}; t = s (one shared cell); r = mut s; r.a = 9 (a write: s is unshared
    // first); print(t.a), print(s.a), print(r.b) (a read through the Mut).
    std::vector<ir::Instruction> shared = pair_in_s(1, 2);
    add(shared, {with(Op::load_local, 0), with(Op::bind_local, 1), with(Op::addr_local, 0),
                 with(Op::bind_local, 2)});
    through(shared, 2, 0);  // pc 8
    add(shared, {constant(Num::int64, 9), ir::make(Op::store)});
    print_field(shared, 1, 0);  // pc 13
    print_field(shared, 0, 0);
    through(shared, 2, 1);  // pc 25
    shared.push_back(ir::make(Op::load));
    print_top(shared);
    const ir::Function cow = main_function(std::move(shared), int_locals({"s", "t", "r"}));
    const std::vector<vm::Decoded> cow_code = classified(cow);
    CHECK(cow_code[8].code == addr_code(vm::AddressUse::write));
    CHECK(cow_code[13].code == vm::kLocalFieldLoad);
    CHECK(cow_code[25].code == vm::kRefFieldLoad);
    CHECK(run_both(module_of({cow})).out == "1\n9\n2\n");

    // s = {1, 2}; r = mut s; p = mut r.a (the address escapes: s's cell is pinned);
    // t = s (a pinned cell is cloned); *p = 9: s.a is 9 and t.a still 1, which holds
    // only because the chain pinned the cell.
    std::vector<ir::Instruction> pinned = pair_in_s(1, 2);
    add(pinned, {with(Op::addr_local, 0), with(Op::bind_local, 1)});
    through(pinned, 1, 0);  // pc 6
    add(pinned, {with(Op::bind_local, 2), with(Op::load_local, 0), with(Op::bind_local, 3),
                 with(Op::addr_local, 2), ir::make(Op::deref), constant(Num::int64, 9),
                 ir::make(Op::store)});
    print_field(pinned, 0, 0);
    print_field(pinned, 3, 0);
    const ir::Function escape =
        main_function(std::move(pinned), int_locals({"s", "r", "p", "t"}));
    const std::vector<vm::Decoded> escape_code = classified(escape);
    CHECK(escape_code[6].code == addr_code(vm::AddressUse::escape));
    CHECK(escape_code[12].code == vm::code_of(Op::addr_local));  // no addr_field: plain
    CHECK(run_both(module_of({escape})).out == "9\n1\n");
}

TEST_CASE("a declined field chain runs the plain code: a box, a fault, a jump target (VM-16)") {
    // o = Own {1, 2}: a box is no address, so the chains decline and the plain deref
    // reaches the referent. print(o.b); o.a = 7; print(o.a).
    std::vector<ir::Instruction> boxed = {constant(Num::int64, 1), constant(Num::int64, 2),
                                          with(Op::make_struct, 2), ir::make(Op::make_box),
                                          with(Op::bind_local, 0)};
    through(boxed, 0, 1);  // pc 5
    boxed.push_back(ir::make(Op::load));
    print_top(boxed);
    through(boxed, 0, 0);  // pc 12
    add(boxed, {constant(Num::int64, 7), ir::make(Op::store)});
    through(boxed, 0, 0);
    boxed.push_back(ir::make(Op::load));
    print_top(boxed);
    const ir::Function box_main = main_function(std::move(boxed), int_locals({"o"}));
    const std::vector<vm::Decoded> box_code = classified(box_main);
    CHECK(box_code[5].code == vm::kRefFieldLoad);
    CHECK(box_code[12].code == addr_code(vm::AddressUse::write));
    CHECK(run_both(module_of({box_main})).out == "2\n7\n");

    // A chain through an Int64 (x = 5: deref faults) or to a field the struct lacks
    // (x = {1, 2}, through r = mut x: field access faults) faults as the plain code.
    for (const bool through_int : {true, false}) {
        std::vector<ir::Instruction> code = pair_in_s(1, 2);
        if (through_int) {
            code = {constant(Num::int64, 5), with(Op::bind_local, 0)};
        }
        add(code, {with(Op::addr_local, 0), with(Op::bind_local, 1)});
        through(code, through_int ? 0 : 1, 5);
        add(code, {ir::make(Op::load), ir::make(Op::pop)});
        const ir::Module module =
            module_of({main_function(std::move(code), int_locals({"x", "r"}))});
        CAPTURE(through_int);
        REQUIRE(classified(module.functions[0])[through_int ? 4 : 6].code == vm::kRefFieldLoad);
        const std::string fused = fault_of(module, {});
        CHECK((!fused.empty() && fused.find("invalid IR") == std::string::npos));
        CHECK(fused == fault_of(module, unfused()));
    }

    // s = {1, 2}; r = mut s. A jump onto a chain's load (from pc 10, never taken) leaves
    // the three-instruction chain, its addr_field then a read (pc 12); a jump onto a
    // chain's deref leaves it plain (pc 21). Prints s.b, then s.a.
    std::vector<ir::Instruction> jumps = pair_in_s(1, 2);
    add(jumps, {with(Op::addr_local, 0), with(Op::bind_local, 1)});
    through(jumps, 1, 0);  // pc 6: escapes (push_bool follows)
    add(jumps, {ir::push_bool(true), with(Op::jump_if_false, 15), ir::make(Op::pop)});
    through(jumps, 1, 1);  // pc 12
    jumps.push_back(ir::make(Op::load));  // pc 15: a target
    print_top(jumps);
    add(jumps, {with(Op::addr_local, 1), with(Op::jump, 22)});  // pc 19, 20
    through(jumps, 1, 0);  // pc 21: never runs; its deref at 22 is a target
    jumps.push_back(ir::make(Op::load));
    print_top(jumps);
    const ir::Function jump_main = main_function(std::move(jumps), int_locals({"s", "r"}));
    const std::vector<vm::Decoded> jump_code = classified(jump_main);
    CHECK(jump_code[6].code == addr_code(vm::AddressUse::escape));
    CHECK(jump_code[12].code == addr_code(vm::AddressUse::read));
    CHECK(jump_code[19].code == vm::code_of(Op::addr_local));
    CHECK(jump_code[21].code == vm::code_of(Op::addr_local));
    CHECK(run_both(module_of({jump_main})).out == "2\n1\n");
}
