#include "azri/vm_decode.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "azri/vm.hpp"
#include "azri/vm_internal.hpp"

// The decoded code of VM-5 and the run loops: value comparison (shared by the plain
// and the fused instructions), the decoder with its fusions and per-operator codes,
// and the Machine's two run loops, each one flat switch over the compact opcodes.
// The fusions are the sequences measured hottest with bench/vm/flow.py: load_local,
// push_int and an operator; a compare of two locals or of a local and a constant
// followed by jump_if_false (VM-2 at 35c96b4); and the store of an operator's result
// into a local, as in `i = i + 1` and `sum = sum + (i % 7)` (bench/vm/loop.azr at
// 4b98f61). The uncounted loop keeps its dispatch state in registers and runs the
// operators, store_local and the fused instructions through the kernels of
// vm_internal.hpp, Int64 inline per operator (VM-8), which fall back to the generic
// helpers; the counted loop runs the generic helpers only.
namespace azri::vm_detail {

bool values_equal(const Value& left, const Value& right) {
    if (left.kind() != right.kind()) {
        return false;
    }
    switch (left.kind()) {
        case Value::Kind::unit:
            return true;
        case Value::Kind::boolean:
            return left.flag() == right.flag();
        case Value::Kind::int32:
        case Value::Kind::int64:
            return left.integer() == right.integer();
        case Value::Kind::uint64:
            return left.natural() == right.natural();
        case Value::Kind::float64:
            return left.real() == right.real();  // NaN is unequal (§6.2)
        case Value::Kind::string:
            return left.text() == right.text();
        case Value::Kind::aggregate:
        case Value::Kind::vector: {
            const std::vector<Value>& a = left.items();
            const std::vector<Value>& b = right.items();
            return left.tag() == right.tag() &&
                   std::equal(a.begin(), a.end(), b.begin(), b.end(), values_equal);
        }
        case Value::Kind::address:  // Ref/Mut compare the places' values (§4.2)
            if (left.target() == nullptr || right.target() == nullptr) {
                return left.target() == right.target();
            }
            return values_equal(*left.target(), *right.target());
        case Value::Kind::box:  // Own/Shared compare the boxed values (§4.2)
            return values_equal(left.boxed(), right.boxed());
        case Value::Kind::dictionary:
            return dictionaries_equal(left, right);
    }
    return false;
}

bool values_less(const Value& left, const Value& right) {
    if (left.kind() != right.kind()) {
        fault("ordering between different types");
    }
    switch (left.kind()) {
        case Value::Kind::int32:
        case Value::Kind::int64:
            return left.integer() < right.integer();
        case Value::Kind::uint64:
            return left.natural() < right.natural();
        case Value::Kind::float64:
            return left.real() < right.real();
        case Value::Kind::string:
            return left.text() < right.text();  // char_traits<char> compares bytes as unsigned
        default:
            fault("ordering on a type without it");
    }
}

bool compare(ir::Op op, const Value& left, const Value& right) {
    switch (op) {
        case ir::Op::eq:
            return values_equal(left, right);
        case ir::Op::ne:
            return !values_equal(left, right);
        case ir::Op::lt:
            return values_less(left, right);
        case ir::Op::le:
            return values_less(left, right) || values_equal(left, right);
        case ir::Op::gt:
            return values_less(right, left);
        case ir::Op::ge:
            return values_less(right, left) || values_equal(left, right);
        default:
            fault("not a comparison operator");
    }
}

namespace {

using ir::Num;
using ir::Op;

constexpr bool is_comparison(Op op) {
    switch (op) {
        case Op::eq:
        case Op::ne:
        case Op::lt:
        case Op::le:
        case Op::gt:
        case Op::ge:
            return true;
        default:
            return false;
    }
}

// The operators kLocalConstOp fuses.
bool is_local_const_operator(Op op) {
    return op == Op::add || op == Op::sub || op == Op::mul || op == Op::rem ||
           is_comparison(op);
}

// The operators fast_arith covers, which kLocalConstStore, kLocalsStore and kOpStore
// fuse.
bool is_arithmetic(Op op) {
    return op == Op::add || op == Op::sub || op == Op::mul || op == Op::div || op == Op::rem;
}

// Every pc a jump, jump_if_false, and_then, or_else or branch_tag continues at. A
// target past the code (ir::verify rejects one) is ignored: it blocks no fusion.
std::vector<bool> jump_targets(const ir::Function& function) {
    std::vector<bool> targets(function.code.size(), false);
    const auto mark = [&targets](std::uint32_t target) {
        if (target < targets.size()) {
            targets[target] = true;
        }
    };
    for (const ir::Instruction& in : function.code) {
        switch (in.op) {
            case Op::jump:
            case Op::jump_if_false:
            case Op::and_then:
            case Op::or_else:
                mark(in.a);
                break;
            case Op::branch_tag:
                std::for_each(in.targets.begin(), in.targets.end(), mark);
                break;
            default:
                break;
        }
    }
    return targets;
}

// A push_int of a signed or unsigned integer num that the operator `op` shares.
bool integer_constant(const ir::Instruction& push, const ir::Instruction& op) {
    return push.op == Op::push_int && push.num != Num::float64 && op.num == push.num;
}

// push_int's constant as Decoded::imm: the integer, or a UInt64's bits.
std::int64_t constant_bits(const ir::Instruction& push) {
    return push.num == Num::uint64 ? static_cast<std::int64_t>(push.natural) : push.integer;
}

Decoded plain(const ir::Instruction& in) {
    Decoded out;
    out.code = code_of(in.op);
    out.op = in.op;
    out.num = in.num;
    out.a = in.a;
    out.b = in.b;
    out.source = &in;
    if (in.op == Op::push_int) {
        out.imm = constant_bits(in);
    } else if (in.op == Op::push_bool) {
        out.imm = in.integer != 0 ? 1 : 0;
    }
    return out;
}

// The fused instruction for the sequence starting at `pc`, if one matches there:
// at an arithmetic operator kOpStore (two instructions); at a load_local the four
// instruction kLocalConstBranch, kLocalsBranch, kLocalConstStore and kLocalsStore,
// told apart by their fourth (jump_if_false or store_local), before kLocalConstOp
// (three). None spans a jump target after its first instruction.
std::optional<Decoded> fuse_at(const ir::Function& function, const std::vector<bool>& targets,
                               std::size_t pc) {
    const std::vector<ir::Instruction>& code = function.code;
    const auto unbroken = [&](std::size_t length) {
        if (pc + length > code.size()) {
            return false;
        }
        for (std::size_t inner = pc + 1; inner < pc + length; ++inner) {
            if (targets[inner]) {
                return false;
            }
        }
        return true;
    };
    Decoded out;
    if (is_arithmetic(code[pc].op) && unbroken(2) && code[pc + 1].op == Op::store_local) {
        out.code = kOpStore;
        out.op = code[pc].op;
        out.num = code[pc].num;
        out.target = code[pc + 1].a;
        out.source = &code[pc];
        return out;
    }
    if (code[pc].op != Op::load_local || !unbroken(3)) {
        return std::nullopt;
    }
    const ir::Instruction& second = code[pc + 1];
    const ir::Instruction& third = code[pc + 2];
    const ir::Instruction* fourth = unbroken(4) ? &code[pc + 3] : nullptr;
    const bool branch =
        fourth != nullptr && is_comparison(third.op) && fourth->op == Op::jump_if_false;
    const bool store =
        fourth != nullptr && is_arithmetic(third.op) && fourth->op == Op::store_local;
    const bool with_constant = integer_constant(second, third);
    out.op = third.op;
    out.num = second.num;
    out.a = code[pc].a;
    out.source = &third;  // the operator: its op and span, as the plain sequence
    if ((branch || store) && (with_constant || second.op == Op::load_local)) {
        out.target = fourth->a;  // the jump_if_false target or the stored local
        if (with_constant) {
            out.code = branch ? kLocalConstBranch : kLocalConstStore;
            out.imm = constant_bits(second);
        } else {
            out.code = branch ? kLocalsBranch : kLocalsStore;
            out.b = second.a;
        }
        return out;
    }
    if (with_constant && is_local_const_operator(third.op)) {
        out.code = kLocalConstOp;
        out.imm = constant_bits(second);
        return out;
    }
    return std::nullopt;
}

// The constant of a push_int or a fused instruction, as push_int makes it.
Value constant(const Decoded& in) {
    return in.num == Num::uint64 ? make_unsigned(static_cast<std::uint64_t>(in.imm))
                                 : make_signed(in.num, in.imm);
}

[[noreturn]] void ran_past(const Frame& current) {
    fault("function '" + current.function->name + "' ran past its last instruction");
}

// x CMP y for a fused branch (VM-8): two Int64 inline; anything else through
// fast_compare (VM-6).
template <Op kOp>
bool holds(const Value& left, const Value& right) {
    if (is_int64(left) && is_int64(right)) {
        return int64_compare<kOp>(left.integer(), right.integer());
    }
    return fast_compare(kOp, left, right);
}

// local `slot` = a OP b on two Int64 values (VM-8): false, nothing written, where
// int64_arith declines. The result is computed before the store, which may replace an
// operand (i = i + 1); it goes in by the raw store and the moved flag is cleared as
// store_local clears it.
template <Op kOp>
bool store_int64(Frame& current, Value* locals, std::uint32_t slot, std::int64_t a,
                 std::int64_t b) {
    std::int64_t result = 0;
    if (!int64_arith<kOp>(a, b, result)) {
        return false;
    }
    overwrite(locals[slot], make_signed(Num::int64, result));
    current.moved.set(slot, false);
    return true;
}

}  // namespace

std::vector<Decoded> decode(const ir::Function& function, bool fuse) {
    std::vector<Decoded> out;
    out.reserve(function.code.size() + 1);
    const std::vector<bool> targets = fuse ? jump_targets(function) : std::vector<bool>{};
    for (std::size_t pc = 0; pc < function.code.size(); ++pc) {
        std::optional<Decoded> fused;
        if (fuse) {
            fused = fuse_at(function, targets, pc);
        }
        out.push_back(fused ? *fused : plain(function.code[pc]));
    }
    out.push_back(Decoded{});  // the trap
    return out;
}

void specialize(std::vector<Decoded>& code) {
    for (Decoded& in : code) {
        if (in.code >= kLocalConstOp && in.code < kTrap) {
            in.code = specialized(in.code, in.op);
        }
    }
}

// The first enter of `function` in the run decodes it, with fusion each fused
// instruction under its operator's code (specialize, VM-8); decoded() finds it after
// that.
const Decoded* Machine::decode_first(std::uint32_t function) {
    std::vector<Decoded>& code = decoded_[function];
    code = decode(module_.functions[function], fuse_);
    classify_addresses(module_.functions[function], code);  // VM-9, both loops
    if (fuse_) {
        specialize(code);
    }
    code_[function] = code.data();
    return code_[function];
}

Value Machine::execute(std::uint32_t function) {
    enter(function, Span{0, 0});
    if (fuse_) {
        run<false>();
    } else {
        run<true>();
    }
    if (finished_) {
        return std::move(*finished_);
    }
    return Value{};
}

// Before each instruction of the counted loop, in the order the checks always
// ran: running past the code faults first, then the step limit (AZ-P0010 at the
// instruction that would pass it), then the step and its flow record. The code is
// decoded without fusion here, so a step is one ir instruction.
void Machine::count(const Frame& current) {
    const Decoded& in = current.code[current.pc];
    if (in.code == kTrap) {
        ran_past(current);
    }
    if (hooks_.step_limit != 0 && steps_ == hooks_.step_limit) {
        raise_panic("AZ-P0010", in.source->span);  // the next one would pass the limit
    }
    ++steps_;
    if (hooks_.flow != nullptr) {
        hooks_.flow->record(*current.function, frames_.size(), *in.source);
    }
}

// x OP k (kLocalConstOp) where the Int64 kernel did not run it: the local by
// reference and the constant, so a local of another kind (a Ref, a String) does
// exactly what load_local; push_int; OP did. Fast path: fast_compare, or fast_arith
// writing a new stack slot. Fallback: compare (inside fast_compare) or apply_binary,
// so a panic carries the operator's span; a panic ends the run, so the unit slot it
// leaves is never read.
void Machine::local_const_op(const Value& left, const Decoded& in) {
    const Value right = constant(in);
    if (is_comparison(in.op)) {
        stack_.push_back(make_bool(fast_compare(in.op, left, right)));
    } else {
        stack_.emplace_back();  // the result's slot
        if (!fast_arith(in.op, left, right, stack_.back())) {
            stack_.back() = apply_binary(*in.source, left, right);
        }
    }
}

// [l, r] -> [l OP r] for add, sub, mul, div and rem. Fast path: fast_arith writes
// the result over l and r is dropped. Fallback (fewer than two operands in this
// frame, or fast_arith declines): binary on the untouched stack, which faults or
// panics as before.
void Machine::arith_in_place(const Frame& current, const Decoded& in) {
    if (has_operands(current, 2)) {
        Value& left = stack_[stack_.size() - 2];
        if (fast_arith(in.op, left, stack_.back(), left)) {
            stack_.pop_back();
            return;
        }
    }
    binary(*in.source);
}

// [l, r] -> [l CMP r]. Fast path: fast_compare, its Bool written over l by the raw
// store and r dropped. Fallback: with fewer than two operands in this frame,
// comparison, which faults as before.
void Machine::compare_in_place(const Frame& current, Op op) {
    if (!has_operands(current, 2)) {
        return comparison(op);
    }
    Value& left = stack_[stack_.size() - 2];
    const bool result = fast_compare(op, left, stack_.back());
    stack_.pop_back();
    overwrite(left, make_bool(result));
}

// store_local while on_destroy is empty (fast_store_), as in every production run.
// §6.1 step 3 then destroys the old value without an event and the assignment
// releases it all the same, so the Frame::live search and destroy are skipped; the
// value goes in by the raw store and the moved flag is cleared as store_local clears
// it. Fallback: with no operand in this frame, store_local, which faults.
void Machine::assign_local(Frame& current, std::uint32_t slot) {
    if (!has_operands(current, 1)) {
        return store_local(current, slot);
    }
    overwrite(current.locals[slot], std::move(stack_.back()));
    stack_.pop_back();
    current.moved.set(slot, false);
}

// local = left OP right for kLocalConstStore and kLocalsStore, the local in
// in.target. Fast path, only while on_destroy is empty: fast_arith writes the local
// and its moved flag is cleared, as assign_local would. Fallback (on_destroy set,
// or fast_arith declines): apply_binary pushes the result and store_local assigns
// it, with the plain sequence's panics, faults and destroy events.
void Machine::op_into_local(Frame& current, const Decoded& in, const Value& left,
                            const Value& right) {
    if (fast_store_ && fast_arith(in.op, left, right, current.locals[in.target])) {
        current.moved.set(in.target, false);
        return;
    }
    push(apply_binary(*in.source, left, right));
    store_local(current, in.target);
}

// [l, r] OP; store_local y (kOpStore, y in in.target): op_into_local on the two
// operands, which the fast path then drops. Fallback: binary and store_local on the
// untouched stack.
void Machine::op_store(Frame& current, const Decoded& in) {
    const std::size_t size = stack_.size();
    if (fast_store_ && has_operands(current, 2) &&
        fast_arith(in.op, stack_[size - 2], stack_[size - 1], current.locals[in.target])) {
        stack_.pop_back();
        stack_.pop_back();
        current.moved.set(in.target, false);
    } else {
        binary(*in.source);
        store_local(current, in.target);
    }
}

// [l, r] -> [l OP r] or [l CMP r] for a plain operator (VM-8). Two Int64 inline: the
// result goes over l by the raw store (l is an Int64, so it owns no cell) and r is
// dropped. Anything else, or a declined kernel: arith_in_place or compare_in_place.
template <Op kOp>
inline void Machine::hot_stack(const Frame& current, [[maybe_unused]] const Decoded& in) {
    const std::size_t size = stack_.size();
    if (has_operands(current, 2) && is_int64(stack_[size - 2]) && is_int64(stack_[size - 1])) {
        Value& left = stack_[size - 2];
        const std::int64_t right = stack_[size - 1].integer();
        if constexpr (is_comparison(kOp)) {
            overwrite(left, make_bool(int64_compare<kOp>(left.integer(), right)));
            stack_.pop_back();
            return;
        } else {
            std::int64_t result = 0;
            if (int64_arith<kOp>(left.integer(), right, result)) {
                overwrite(left, make_signed(Num::int64, result));
                stack_.pop_back();
                return;
            }
        }
    }
    if constexpr (is_comparison(kOp)) {
        compare_in_place(current, kOp);
    } else {
        arith_in_place(current, in);
    }
}

// x OP k (kLocalConstOp, VM-8): an Int64 local and an Int64 constant inline, the
// result pushed. Anything else, or a declined kernel: local_const_op.
template <Op kOp>
inline void Machine::hot_const_op(const Value& left, const Decoded& in) {
    if (is_int64(left) && in.num == Num::int64) {
        if constexpr (is_comparison(kOp)) {
            stack_.push_back(make_bool(int64_compare<kOp>(left.integer(), in.imm)));
            return;
        } else {
            std::int64_t result = 0;
            if (int64_arith<kOp>(left.integer(), in.imm, result)) {
                stack_.push_back(make_signed(Num::int64, result));
                return;
            }
        }
    }
    local_const_op(left, in);
}

// local in.target = left OP right (kLocalConstStore, kLocalsStore; VM-8): two Int64
// inline by store_int64 while on_destroy is empty (fast_store). Anything else, or a
// declined kernel: op_into_local, with its panics, faults and destroy events.
template <Op kOp>
inline void Machine::hot_store(Frame& current, Value* locals, const Decoded& in,
                               const Value& left, const Value& right, bool fast_store) {
    if (!fast_store || !is_int64(left) || !is_int64(right) ||
        !store_int64<kOp>(current, locals, in.target, left.integer(), right.integer())) {
        op_into_local(current, in, left, right);
    }
}

// [l, r] OP; store_local y (kOpStore, VM-8): two Int64 operands inline by store_int64
// while on_destroy is empty, then dropped. Anything else, or a declined kernel:
// op_store on the untouched stack.
template <Op kOp>
inline void Machine::hot_op_store(Frame& current, Value* locals, const Decoded& in,
                                  bool fast_store) {
    const std::size_t size = stack_.size();
    if (fast_store && has_operands(current, 2) && is_int64(stack_[size - 2]) &&
        is_int64(stack_[size - 1]) &&
        store_int64<kOp>(current, locals, in.target, stack_[size - 2].integer(),
                         stack_[size - 1].integer())) {
        stack_.pop_back();
        stack_.pop_back();
        return;
    }
    op_store(current, in);
}

// The counted loop (RunHooks::step_limit or RunHooks::flow set), as before VM-8: the
// code is decoded without fusion, count runs before each instruction, pc lives in the
// Frame and every operator and store_local runs its generic helper. One flat switch
// over the compact opcodes; the cold ones run their ir instruction through step. pc
// moves past an instruction before it runs (a call returns to the next one). Only ret
// and expect can end the run, so only they test for its end.
template <>
void Machine::run<true>() {
    for (;;) {
        Frame& current = frame();
        const Decoded& in = current.code[current.pc];
        count(current);
        ++current.pc;
        switch (in.code) {
            case code_of(Op::push_unit):
                push(make_unit());
                break;
            case code_of(Op::push_bool):
                push(make_bool(in.imm != 0));
                break;
            case code_of(Op::push_int):
                push(constant(in));
                break;
            case code_of(Op::load_local):
                stack_.push_back(current.locals[in.a]);  // one copy, no temporary
                break;
            case code_of(Op::store_local):
                store_local(current, in.a);
                break;
            case code_of(Op::pop):
                pop();
                break;
            case code_of(Op::add):
            case code_of(Op::sub):
            case code_of(Op::mul):
            case code_of(Op::div):
            case code_of(Op::rem):
            case code_of(Op::bit_and):
            case code_of(Op::bit_or):
            case code_of(Op::bit_xor):
            case code_of(Op::shl):
            case code_of(Op::shr):
                binary(*in.source);
                break;
            case code_of(Op::eq):
            case code_of(Op::ne):
            case code_of(Op::lt):
            case code_of(Op::le):
            case code_of(Op::gt):
            case code_of(Op::ge):
                comparison(in.op);
                break;
            case code_of(Op::jump):
                current.pc = in.a;
                break;
            case code_of(Op::jump_if_false):
                if (!truth(pop())) {
                    current.pc = in.a;
                }
                break;
            case code_of(Op::call):
                call(*in.source);
                break;
            case code_of(Op::ret):
                ret();
                if (frames_.empty()) {
                    return;
                }
                break;
            case code_of(Op::expect):
                step(*in.source);
                if (failed_expect_) {
                    return;
                }
                break;
            case kTrap:
                ran_past(current);
                break;
            default:
                step(*in.source);
                break;
        }
    }
}

// The operator cases of run<false>, one per per-operator code (VM-8). A list macro
// expands CASE once per operator; each CASE is one case of the switch, over the
// loop's own variables (current, code, ip, locals, in and fast_store).
#define AZRI_ARITHMETIC(CASE) CASE(add) CASE(sub) CASE(mul) CASE(div) CASE(rem)
#define AZRI_COMPARISONS(CASE) CASE(eq) CASE(ne) CASE(lt) CASE(le) CASE(gt) CASE(ge)
#define AZRI_STACK(OP)                   \
    case code_of(Op::OP):                \
        hot_stack<Op::OP>(*current, in); \
        break;
#define AZRI_CONST_OP(OP)                       \
    case specialized(kLocalConstOp, Op::OP):    \
        hot_const_op<Op::OP>(locals[in.a], in); \
        ip += 2;                                \
        break;
#define AZRI_LOCALS_BRANCH(OP)                                                      \
    case specialized(kLocalsBranch, Op::OP):                                        \
        ip = holds<Op::OP>(locals[in.a], locals[in.b]) ? ip + 3 : code + in.target; \
        break;
#define AZRI_CONST_BRANCH(OP)                                                       \
    case specialized(kLocalConstBranch, Op::OP):                                    \
        ip = holds<Op::OP>(locals[in.a], constant(in)) ? ip + 3 : code + in.target; \
        break;
#define AZRI_CONST_STORE(OP)                                                             \
    case specialized(kLocalConstStore, Op::OP):                                          \
        hot_store<Op::OP>(*current, locals, in, locals[in.a], constant(in), fast_store); \
        ip += 3;                                                                         \
        break;
#define AZRI_LOCALS_STORE(OP)                                                            \
    case specialized(kLocalsStore, Op::OP):                                              \
        hot_store<Op::OP>(*current, locals, in, locals[in.a], locals[in.b], fast_store); \
        ip += 3;                                                                         \
        break;
#define AZRI_OP_STORE(OP)                                       \
    case specialized(kOpStore, Op::OP):                         \
        hot_op_store<Op::OP>(*current, locals, in, fast_store); \
        ++ip;                                                   \
        break;

// The uncounted loop (VM-8), after LuaJIT's interpreter. Its dispatch state lives in
// variables the compiler can keep in registers instead of in the Frame: `current`
// (the live frame), `code` (its decoded code), `ip` (the next instruction: the loop
// moves past an instruction before running it, as Frame::pc does) and `locals` (the
// frame's locals, which never move while it is live, see LocalStack). The plain and
// fused operators run under a code per operator (specialize), the Int64 case inline.
//
// Where that state meets the Frame, every place:
// - save (Frame::pc = ip - code): before call (ret resumes the caller there), before
//   step (expect and every cold instruction; and_then, or_else and branch_tag set
//   pc), and in the catch below on every panic, fault or exit that leaves the loop,
//   so the Frame is current before report() runs.
// - reload (all four from frame()): after call (the callee, at pc 0), after a ret
//   that leaves a frame (the caller, at the pc saved at its call) and after step.
// Nothing else reads Frame::pc or pushes a frame: report() reads each frame's
// function and call_span; the fallbacks (fast_arith, fast_compare, apply_binary,
// binary, comparison, store_local, destroy) and run_builtin work on values and the
// operand stack; only enter, from call, pushes a frame.
template <>
void Machine::run<false>() {
    Frame* current = nullptr;
    const Decoded* code = nullptr;
    const Decoded* ip = nullptr;
    Value* locals = nullptr;
    const bool fast_store = fast_store_;
    const auto reload = [&] {
        current = &frame();
        code = current->code;
        ip = code + current->pc;
        locals = current->locals;
    };
    const auto save = [&] { current->pc = static_cast<std::size_t>(ip - code); };
    reload();
    try {
        for (;;) {
            const Decoded& in = *ip++;
            switch (in.code) {
                case code_of(Op::push_unit):
                    push(make_unit());
                    break;
                case code_of(Op::push_bool):
                    push(make_bool(in.imm != 0));
                    break;
                case code_of(Op::push_int):
                    push(constant(in));
                    break;
                case code_of(Op::load_local):
                    stack_.push_back(locals[in.a]);  // one copy, no temporary
                    break;
                case code_of(Op::store_local):
                    if (fast_store) {
                        assign_local(*current, in.a);
                    } else {
                        store_local(*current, in.a);
                    }
                    break;
                case code_of(Op::pop):
                    pop();
                    break;
                case code_of(Op::bit_and):
                case code_of(Op::bit_or):
                case code_of(Op::bit_xor):
                case code_of(Op::shl):
                case code_of(Op::shr):
                    binary(*in.source);
                    break;
                case code_of(Op::jump):
                    ip = code + in.a;
                    break;
                case code_of(Op::jump_if_false):
                    if (!truth(pop())) {
                        ip = code + in.a;
                    }
                    break;
                case code_of(Op::call):
                    save();
                    call(*in.source);
                    reload();
                    break;
                case code_of(Op::ret):
                    ret();
                    if (frames_.empty()) {
                        return;
                    }
                    reload();
                    break;
                case code_of(Op::expect):
                    save();
                    step(*in.source);
                    if (failed_expect_) {
                        return;
                    }
                    reload();
                    break;
                AZRI_ARITHMETIC(AZRI_STACK)
                AZRI_COMPARISONS(AZRI_STACK)
                AZRI_CONST_OP(add)
                AZRI_CONST_OP(sub)
                AZRI_CONST_OP(mul)
                AZRI_CONST_OP(rem)
                AZRI_COMPARISONS(AZRI_CONST_OP)
                AZRI_COMPARISONS(AZRI_LOCALS_BRANCH)
                AZRI_COMPARISONS(AZRI_CONST_BRANCH)
                AZRI_ARITHMETIC(AZRI_CONST_STORE)
                AZRI_ARITHMETIC(AZRI_LOCALS_STORE)
                AZRI_ARITHMETIC(AZRI_OP_STORE)
                case kTrap:
                    ran_past(*current);
                    break;
                default:
                    save();
                    step(*in.source);
                    reload();
                    break;
            }
        }
    } catch (...) {
        save();
        throw;
    }
}

#undef AZRI_ARITHMETIC
#undef AZRI_COMPARISONS
#undef AZRI_STACK
#undef AZRI_CONST_OP
#undef AZRI_LOCALS_BRANCH
#undef AZRI_CONST_BRANCH
#undef AZRI_CONST_STORE
#undef AZRI_LOCALS_STORE
#undef AZRI_OP_STORE

}  // namespace azri::vm_detail
