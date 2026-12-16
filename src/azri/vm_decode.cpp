#include "azri/vm_decode.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "azri/vm.hpp"
#include "azri/vm_internal.hpp"

// The run loops over the decoded code of VM-5 (the decoder, its fusions and the
// verifier are in vm_verify.cpp): value comparison (shared by the plain and the fused
// instructions) and the Machine's two run loops, each one flat switch over the compact
// opcodes. The uncounted loop keeps its dispatch state in registers and runs the
// operators, store_local and the fused instructions through the kernels of
// vm_decode.hpp, Int64 inline per operator (VM-8), which fall back to the generic
// helpers; a verified function's codes run without the checks the verifier proved
// (VM-10). The counted loop runs the generic helpers only.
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
        case Value::Kind::int256:
        case Value::Kind::uint256:
            return wide_equal(left, right);  // vm_wide.cpp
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
        case Value::Kind::int256:
        case Value::Kind::uint256:
            return wide_less(left, right);  // vm_wide.cpp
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

// The constant of a push_int or a fused instruction, as push_int makes it.
Value constant(const Decoded& in) {
    return in.num == Num::uint64 ? make_unsigned(static_cast<std::uint64_t>(in.imm))
                                 : make_signed(in.num, in.imm);
}

// Cold and never inlined (VM-15): the kTrap case keeps one call it never takes.
[[noreturn, gnu::noinline, gnu::cold]] void ran_past(const Frame& current) {
    fault("function '" + current.function().name + "' ran past its last instruction");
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
// operand (i = i + 1); it goes in by the raw store. Only a Machine without on_destroy
// runs it, so no moved flag is kept (VM-10). Always inlined: at 5b5dec9 the call cost
// about 15 of its 41 Ir per store (callgrind, bench/vm/loop.azr).
template <Op kOp>
[[gnu::always_inline]] inline bool store_int64(Value* locals, std::uint32_t slot,
                                               std::int64_t a, std::int64_t b) {
    std::int64_t result = 0;
    if (!int64_arith<kOp>(a, b, result)) {
        return false;
    }
    overwrite(locals[slot], make_signed(Num::int64, result));
    return true;
}

}  // namespace

Value Machine::execute(std::uint32_t function) {
    enter(function, nullptr);  // the entry frame has no call site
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
    const Decoded& in = current.code()[current.pc];
    if (in.code == kTrap) {
        ran_past(current);
    }
    if (hooks_.step_limit != 0 && steps_ == hooks_.step_limit) {
        panic_at("AZ-P0010", in.source->span);  // the next one would pass the limit
    }
    ++steps_;
    if (hooks_.flow != nullptr) {
        hooks_.flow->record(current.function(), depth_, *in.source);
    }
}

// x OP k (kLocalConstOp) where the Int64 kernel did not run it: the local by
// reference and the constant, so a local of another kind (a Ref, a String) does
// exactly what load_local; push_int; OP did. Fast path: fast_compare, or fast_arith
// writing a new stack slot. Fallback: compare (inside fast_compare) or apply_binary,
// so a panic carries the operator's span; a panic ends the run, so the unit slot it
// leaves is never read. `left` is a local's slot, never an operand, so a push that
// grows the operand stack leaves it valid.
void Machine::local_const_op(const Value& left, const Decoded& in) {
    const Value right = constant(in);
    if (is_comparison(in.op)) {
        stack_.push(make_bool(fast_compare(in.op, left, right)));
    } else {
        stack_.push(Value{});  // the result's slot
        if (!fast_arith(in.op, left, right, stack_.back())) {
            stack_.back() = apply_binary(*in.source, left, right);
        }
    }
}

// [l, r] -> [l OP r] for add, sub, mul, div and rem. Fast path: fast_arith writes
// the result over l and r is dropped. Fallback (fewer than two operands in this
// frame, counted only when `checked`, or fast_arith declines): binary on the
// untouched stack, which faults or panics as before. A verified function's codes pass
// checked false: the verifier counted the operands (VM-10).
void Machine::arith_in_place(const Frame& current, const Decoded& in, bool checked) {
    if (!checked || has_operands(current, 2)) {
        Value& left = stack_.below(1);
        if (fast_arith(in.op, left, stack_.back(), left)) {
            stack_.drop_scalar();  // r is a number of l's kind: no cell
            return;
        }
    }
    binary(*in.source);
}

// [l, r] -> [l CMP r]. Fast path: fast_compare, its Bool written over l by the raw
// store and r dropped. Fallback: with fewer than two operands in this frame (counted
// only when `checked`), comparison, which faults as before.
void Machine::compare_in_place(const Frame& current, Op op, bool checked) {
    if (checked && !has_operands(current, 2)) {
        return comparison(op);
    }
    Value& left = stack_.below(1);
    const bool result = fast_compare(op, left, stack_.back());
    stack_.drop(1);
    overwrite(left, make_bool(result));
}

// store_local while on_destroy is empty (fast_store_), as in every production run.
// §6.1 step 3 then destroys the old value without an event and the assignment
// releases it all the same, so the Frame::live search and destroy are skipped; the
// value goes in by the raw store. No moved flag: only on_destroy reads them, and with
// it this path never runs (VM-10). Fallback: with no operand in this frame,
// store_local, which faults.
void Machine::assign_local(Frame& current, std::uint32_t slot) {
    if (!has_operands(current, 1)) {
        return store_local(current, slot);
    }
    overwrite(current.locals[slot], stack_.pop());
}

// local = left OP right for kLocalConstStore and kLocalsStore, the local in
// in.target. Fast path, only while on_destroy is empty (fast_store): fast_arith
// writes the local, as assign_local would; for an Int256 or UInt256 (INT-2), which
// fast_arith declines, wide_into does, into the local's own cell when it is unshared,
// so `x = x + y` writes x in place. Fallback (on_destroy set, or both decline):
// apply_binary pushes the result and store_local assigns it, with the plain
// sequence's panics, faults and destroy events.
void Machine::op_into_local(Frame& current, const Decoded& in, const Value& left,
                            const Value& right, bool fast_store) {
    if (fast_store && (fast_arith(in.op, left, right, current.locals[in.target]) ||
                       wide_into(*in.source, current.locals[in.target], left, right))) {
        return;
    }
    push(apply_binary(*in.source, left, right));
    store_local(current, in.target);
}

// [l, r] OP; store_local y (kOpStore, y in in.target): op_into_local on the two
// operands, which the fast path then drops (numbers of one kind: no cell). Fallback:
// binary and store_local on the untouched stack. The operands are counted only when
// `checked`.
void Machine::op_store(Frame& current, const Decoded& in, bool checked) {
    if (fast_store_ && (!checked || has_operands(current, 2)) &&
        fast_arith(in.op, stack_.below(1), stack_.back(), current.locals[in.target])) {
        stack_.drop_scalar();
        stack_.drop_scalar();
    } else {
        binary(*in.source);
        store_local(current, in.target);
    }
}

// [l, r] -> [l OP r] or [l CMP r] for a plain operator (VM-8). Two Int64 inline: the
// result goes over l by the raw store (l is an Int64, so it owns no cell) and r, an
// Int64 too, is dropped without a destructor. Anything else, or a declined kernel:
// arith_in_place or compare_in_place. kChecked: an unverified function's code, which
// counts its operands first.
template <Op kOp, bool kChecked>
inline void Machine::hot_stack(const Frame& current, [[maybe_unused]] const Decoded& in) {
    if ((!kChecked || has_operands(current, 2)) && is_int64(stack_.below(1)) &&
        is_int64(stack_.back())) {
        Value& left = stack_.below(1);
        const std::int64_t right = stack_.back().integer();
        if constexpr (is_comparison(kOp)) {
            overwrite_scalar(left, make_bool(int64_compare<kOp>(left.integer(), right)));
            stack_.drop_scalar();
            return;
        } else {
            std::int64_t result = 0;
            if (int64_arith<kOp>(left.integer(), right, result)) {
                overwrite_scalar(left, make_signed(Num::int64, result));
                stack_.drop_scalar();
                return;
            }
        }
    }
    if constexpr (is_comparison(kOp)) {
        compare_in_place(current, kOp, kChecked);
    } else {
        arith_in_place(current, in, kChecked);
    }
}

// x OP k (kLocalConstOp, VM-8): an Int64 local and an Int64 constant inline, the
// result pushed. Anything else, or a declined kernel: local_const_op.
template <Op kOp>
inline void Machine::hot_const_op(const Value& left, const Decoded& in) {
    if (is_int64(left) && in.num == Num::int64) {
        if constexpr (is_comparison(kOp)) {
            stack_.push(make_bool(int64_compare<kOp>(left.integer(), in.imm)));
            return;
        } else {
            std::int64_t result = 0;
            if (int64_arith<kOp>(left.integer(), in.imm, result)) {
                stack_.push(make_signed(Num::int64, result));
                return;
            }
        }
    }
    local_const_op(left, in);
}

// local in.target = left OP right (kLocalConstStore, kLocalsStore; VM-8): two Int64
// inline by store_int64 while on_destroy is empty (fast_store). Anything else, or a
// declined kernel: op_into_local, with its panics, faults and destroy events. No
// __restrict here: left, right and the target are slots of one frame's locals, and
// the target may be an operand (i = i + 1).
template <Op kOp>
inline void Machine::hot_store(Frame& current, Value* locals, const Decoded& in,
                               const Value& left, const Value& right, bool fast_store) {
    if (!fast_store || !is_int64(left) || !is_int64(right) ||
        !store_int64<kOp>(locals, in.target, left.integer(), right.integer())) {
        op_into_local(current, in, left, right, fast_store);
    }
}

// [l, r] OP; store_local y (kOpStore, VM-8): two Int64 operands inline by store_int64
// while on_destroy is empty, then dropped. Anything else, or a declined kernel:
// op_store on the untouched stack. kChecked as in hot_stack.
template <Op kOp, bool kChecked>
inline void Machine::hot_op_store(Frame& current, Value* locals, const Decoded& in,
                                  bool fast_store) {
    if (fast_store && (!kChecked || has_operands(current, 2)) && is_int64(stack_.below(1)) &&
        is_int64(stack_.back()) &&
        store_int64<kOp>(locals, in.target, stack_.below(1).integer(),
                         stack_.back().integer())) {
        stack_.drop_scalar();
        stack_.drop_scalar();
        return;
    }
    op_store(current, in, kChecked);
}

// The Int64 codes of a verified function (VM-10): every operand they read was proven
// Int64 at this pc (vm_verify.hpp), so proven_int64 reads it without a kind test and
// a popped one goes without a destructor (OperandStack::drop_scalar). Only the
// kernel's overflow and division checks stay; where they decline, the generic helper
// on the untouched operands raises the panic at the operator's span, as the checked
// codes do.

// [l, r] -> [l OP r] or [l CMP r], l and r proven Int64.
template <Op kOp>
inline void Machine::int64_stack([[maybe_unused]] const Frame& current,
                                 [[maybe_unused]] const Decoded& in) {
    Value& left = stack_.below(1);
    const std::int64_t a = proven_int64(left);
    const std::int64_t b = proven_int64(stack_.back());
    if constexpr (is_comparison(kOp)) {
        overwrite_scalar(left, make_bool(int64_compare<kOp>(a, b)));
    } else {
        std::int64_t result = 0;
        if (!int64_arith<kOp>(a, b, result)) [[unlikely]] {
            return arith_in_place(current, in, false);  // panics
        }
        overwrite_scalar(left, make_signed(Num::int64, result));
    }
    stack_.drop_scalar();
}

// x OP k, x proven Int64 and k an Int64 constant: the result pushed into the room
// enter_frame reserved, without a capacity test.
template <Op kOp>
inline void Machine::int64_const_op(const Value& left, const Decoded& in) {
    const std::int64_t a = proven_int64(left);
    if constexpr (is_comparison(kOp)) {
        stack_.push_unchecked(make_bool(int64_compare<kOp>(a, in.imm)));
    } else {
        std::int64_t result = 0;
        if (!int64_arith<kOp>(a, in.imm, result)) [[unlikely]] {
            return local_const_op(left, in);  // panics
        }
        stack_.push_unchecked(make_signed(Num::int64, result));
    }
}

// local in.target = x OP k (kConstant) or x OP y, x and y proven Int64.
template <Op kOp, bool kConstant>
inline void Machine::int64_store(Frame& current, Value* locals, const Decoded& in) {
    const Value& left = locals[in.a];
    const std::int64_t a = proven_int64(left);
    const std::int64_t b = kConstant ? in.imm : proven_int64(locals[in.b]);
    if (!store_int64<kOp>(locals, in.target, a, b)) [[unlikely]] {
        op_into_local(current, in, left, kConstant ? constant(in) : locals[in.b], true);
    }
}

// [l, r] OP; store_local y, l and r proven Int64: both dropped after the store.
template <Op kOp>
inline void Machine::int64_op_store(Frame& current, Value* locals, const Decoded& in) {
    if (!store_int64<kOp>(locals, in.target, proven_int64(stack_.below(1)),
                          proven_int64(stack_.back()))) [[unlikely]] {
        return op_store(current, in, false);  // panics
    }
    stack_.drop_scalar();
    stack_.drop_scalar();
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
        const Decoded& in = current.code()[current.pc];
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
            case kPushWide:  // an Int256 or UInt256 constant: one more reference
                push(wide_constant(in));
                break;
            case code_of(Op::load_local):
                stack_.push(current.locals[in.a]);  // one copy, no temporary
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
                if (depth_ == 0) {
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

// The operator cases of run<false>, one per per-operator code (VM-8, VM-10). A list
// macro expands CASE once per operator; each CASE is one case of the switch, over the
// loop's own variables (current, code, ip, locals, in and fast_store). The checked
// codes (an unverified function's) count their operands and test fast_store; the
// verified ones (rewrite_verified) run what the verifier proved without re-checking
// it, and a Machine with on_destroy never runs them.
#define AZRI_ARITHMETIC(CASE) CASE(add) CASE(sub) CASE(mul) CASE(div) CASE(rem)
#define AZRI_COMPARISONS(CASE) CASE(eq) CASE(ne) CASE(lt) CASE(le) CASE(gt) CASE(ge)
#define AZRI_CONST_OPERATORS(CASE) CASE(add) CASE(sub) CASE(mul) CASE(rem) AZRI_COMPARISONS(CASE)
#define AZRI_STACK(OP)                                                    \
    case code_of(Op::OP):                                                 \
        hot_stack<Op::OP, true>(*current, in);                            \
        break;                                                            \
    case family_code(Family::stack, Op::OP):                              \
        hot_stack<Op::OP, false>(*current, in);                           \
        break;                                                            \
    case family_code(Family::stack_int64, Op::OP):                        \
        int64_stack<Op::OP>(*current, in);                                \
        break;
#define AZRI_CONST_OP(OP)                                                 \
    case specialized(kLocalConstOp, Op::OP):                              \
        hot_const_op<Op::OP>(locals[in.a], in);                           \
        ip += 2;                                                          \
        break;                                                            \
    case family_code(Family::const_op_int64, Op::OP):                     \
        int64_const_op<Op::OP>(locals[in.a], in);                         \
        ip += 2;                                                          \
        break;
#define AZRI_BRANCHES(OP)                                                                  \
    case specialized(kLocalsBranch, Op::OP):                                               \
        ip = holds<Op::OP>(locals[in.a], locals[in.b]) ? ip + 3 : code + in.target;        \
        break;                                                                             \
    case specialized(kLocalConstBranch, Op::OP):                                           \
        ip = holds<Op::OP>(locals[in.a], constant(in)) ? ip + 3 : code + in.target;        \
        break;                                                                             \
    case family_code(Family::locals_branch_int64, Op::OP):                                 \
        ip = int64_compare<Op::OP>(proven_int64(locals[in.a]), proven_int64(locals[in.b])) \
                 ? ip + 3                                                                  \
                 : code + in.target;                                                       \
        break;                                                                             \
    case family_code(Family::const_branch_int64, Op::OP):                                  \
        ip = int64_compare<Op::OP>(proven_int64(locals[in.a]), in.imm) ? ip + 3            \
                                                                        : code + in.target; \
        break;
#define AZRI_STORES(OP)                                                                  \
    case specialized(kLocalConstStore, Op::OP):                                          \
        hot_store<Op::OP>(*current, locals, in, locals[in.a], constant(in), fast_store); \
        ip += 3;                                                                         \
        break;                                                                           \
    case family_code(Family::const_store_fast, Op::OP):                                  \
        hot_store<Op::OP>(*current, locals, in, locals[in.a], constant(in), true);       \
        ip += 3;                                                                         \
        break;                                                                           \
    case family_code(Family::const_store_int64, Op::OP):                                 \
        int64_store<Op::OP, true>(*current, locals, in);                                 \
        ip += 3;                                                                         \
        break;                                                                           \
    case specialized(kLocalsStore, Op::OP):                                              \
        hot_store<Op::OP>(*current, locals, in, locals[in.a], locals[in.b], fast_store); \
        ip += 3;                                                                         \
        break;                                                                           \
    case family_code(Family::locals_store_fast, Op::OP):                                 \
        hot_store<Op::OP>(*current, locals, in, locals[in.a], locals[in.b], true);       \
        ip += 3;                                                                         \
        break;                                                                           \
    case family_code(Family::locals_store_int64, Op::OP):                                \
        int64_store<Op::OP, false>(*current, locals, in);                                \
        ip += 3;                                                                         \
        break;                                                                           \
    case specialized(kOpStore, Op::OP):                                                  \
        hot_op_store<Op::OP, true>(*current, locals, in, fast_store);                    \
        ++ip;                                                                            \
        break;                                                                           \
    case family_code(Family::op_store_fast, Op::OP):                                     \
        hot_op_store<Op::OP, false>(*current, locals, in, true);                         \
        ++ip;                                                                            \
        break;                                                                           \
    case family_code(Family::op_store_int64, Op::OP):                                    \
        int64_op_store<Op::OP>(*current, locals, in);                                    \
        ++ip;                                                                            \
        break;

// The uncounted loop (VM-8), after LuaJIT's interpreter. Its dispatch state lives in
// variables the compiler can keep in registers instead of in the Frame: `current`
// (the live frame), `code` (its decoded code), `ip` (the next instruction: the loop
// moves past an instruction before running it, as Frame::pc does) and `locals` (the
// frame's locals, which never move while it is live, see LocalStack). The plain and
// fused operators run under a code per operator (specialize), the Int64 case inline.
// A verified function's code (VM-10) also has the single verified codes of
// vm_decode.hpp: kVerifiedLoad and kVerifiedPushInt push into the room enter_frame
// reserved, the others run store_local, jump_if_false, call, ret and a value-level
// call_builtin without the operand count the verifier proved.
//
// What it calls is explicit (VM-15): the operand stack's members, Value's copy, move
// and destructor, call_verified, enter_frame, leave_verified and value_builtin are
// forced inline; its other calls go to the cold paths (fault, panic_at, growth,
// decode_first, the on_destroy path), the cell work (copy_cell, release_cell), the
// generic fallbacks (all [[gnu::noinline]]), step, builtin_in_place and the checked call
// and ret. No handler calls a std::vector member.
//
// Where that state meets the Frame, every place:
// - save (Frame::pc = ip - code): before call (ret resumes the caller there), before
//   step (expect and every cold instruction; and_then, or_else and branch_tag set
//   pc), and in the catch below on every panic, fault or exit that leaves the loop,
//   so the Frame is current before report() runs.
// - reload (all four from top_): after call (the callee, at pc 0), after a ret that
//   leaves a frame (the caller, at the pc saved at its call) and after step.
// Nothing else reads Frame::pc or pushes a frame: report() reads each frame's
// function and call site; the fallbacks (fast_arith, fast_compare, apply_binary,
// binary, comparison, store_local, destroy) and the built-ins work on values and the
// operand stack; only enter_frame, from call and call_verified, pushes a frame.
template <>
void Machine::run<false>() {
    Frame* current = nullptr;
    const Decoded* code = nullptr;
    const Decoded* ip = nullptr;
    Value* locals = nullptr;
    const bool fast_store = fast_store_;
    const auto reload = [&] {
        current = top_;
        code = current->code();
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
                    stack_.push(make_unit());
                    break;
                case code_of(Op::push_bool):
                    stack_.push(make_bool(in.imm != 0));
                    break;
                case code_of(Op::push_int):
                    stack_.push(constant(in));
                    break;
                case kVerifiedPushInt:
                    stack_.push_unchecked(constant(in));
                    break;
                case kPushWide:  // an Int256 or UInt256 constant: one more reference
                    stack_.push(wide_constant(in));
                    break;
                case code_of(Op::load_local):
                    stack_.push(locals[in.a]);  // one copy, no temporary
                    break;
                case kVerifiedLoad:
                    stack_.push_unchecked(locals[in.a]);  // one copy, no temporary
                    break;
                case code_of(Op::store_local):
                    if (fast_store) {
                        assign_local(*current, in.a);
                    } else {
                        store_local(*current, in.a);
                    }
                    break;
                case kVerifiedStore:  // assign_local without the operand count
                    overwrite(locals[in.a], stack_.pop());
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
                case kVerifiedBranch:
                    if (!truth(take())) {
                        ip = code + in.a;
                    }
                    break;
                case kVerifiedBranchBool:
                    if (!take_flag()) {
                        ip = code + in.a;
                    }
                    break;
                case code_of(Op::call):
                    save();
                    call(*in.source);
                    reload();
                    break;
                case kVerifiedCall:
                    save();
                    call_verified(in);
                    reload();
                    break;
                case code_of(Op::ret):
                    ret();
                    if (depth_ == 0) {
                        return;
                    }
                    reload();
                    break;
                case kVerifiedRet:  // the result is the only operand: it stays in place
                    leave_verified();
                    if (depth_ == 0) {
                        return;
                    }
                    reload();
                    break;
                case kVerifiedBuiltin:  // a value-level built-in: no frame changes
                    value_builtin(*in.source);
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
                AZRI_CONST_OPERATORS(AZRI_CONST_OP)
                AZRI_COMPARISONS(AZRI_BRANCHES)
                AZRI_ARITHMETIC(AZRI_STORES)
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
#undef AZRI_CONST_OPERATORS
#undef AZRI_STACK
#undef AZRI_CONST_OP
#undef AZRI_BRANCHES
#undef AZRI_STORES

}  // namespace azri::vm_detail
