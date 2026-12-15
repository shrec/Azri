#include "azri/vm_decode.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "azri/vm.hpp"
#include "azri/vm_internal.hpp"

// The decoded code of VM-5 and the fast paths of VM-6: value comparison (shared by
// the plain and the fused instructions), the decoder with its fusions, and the
// Machine's run loop, one flat switch over the compact opcodes. The fusions are the
// sequences measured hottest with bench/vm/flow.py: load_local, push_int and an
// operator; a compare of two locals or of a local and a constant followed by
// jump_if_false (VM-2 at 35c96b4); and the store of an operator's result into a
// local, as in `i = i + 1` and `sum = sum + (i % 7)` (bench/vm/loop.azr at
// 4b98f61). The uncounted loop runs the operators, store_local and the fused
// instructions through type-guarded fast paths that fall back to the generic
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

bool is_comparison(Op op) {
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

// The fast paths of the uncounted loop (VM-6), after LuaJIT's interpreter: the
// operands' kinds are tested inline and the common case is computed in place,
// without the generic helper. A fast path never raises a panic: where settle would
// raise one, or where an operand is of another kind, it declines, and the caller
// runs the generic helper on the untouched operands, which raises the same panic
// (AZ code and the operator's span) or faults, exactly as before. An Int32 operand
// lies in the Int32 range, as signed_exact and multiply_fits assume too.
using Kind = Value::Kind;

constexpr std::int64_t kInt64Low = std::numeric_limits<std::int64_t>::min();
constexpr std::int64_t kInt32Low = std::numeric_limits<std::int32_t>::min();
constexpr std::int64_t kInt32High = std::numeric_limits<std::int32_t>::max();

// a OP b for two Int64 or two Int32 (`narrow`) values. Declines on overflow, on
// MIN / -1 and MIN % -1 (AZ-P0001) and on a zero divisor (AZ-P0002), before any
// C++ division could trap. Int32 operands cannot overflow an int64, so an Int32
// result is range-checked afterwards. Any other operator declines.
bool signed_fast(Op op, bool narrow, std::int64_t a, std::int64_t b, std::int64_t& result) {
    switch (op) {
        case Op::add:
            if (__builtin_add_overflow(a, b, &result)) {
                return false;
            }
            break;
        case Op::sub:
            if (__builtin_sub_overflow(a, b, &result)) {
                return false;
            }
            break;
        case Op::mul:
            if (__builtin_mul_overflow(a, b, &result)) {
                return false;
            }
            break;
        case Op::div:
        case Op::rem:
            if (b == 0 || (b == -1 && a == (narrow ? kInt32Low : kInt64Low))) {
                return false;
            }
            result = op == Op::div ? a / b : a % b;
            return true;  // in range: the operands are and MIN / -1 declined
        default:
            return false;
    }
    return !narrow || (result >= kInt32Low && result <= kInt32High);
}

// a OP b for two UInt64 values. Declines on overflow (AZ-P0001) and on a zero
// divisor (AZ-P0002). Any other operator declines.
bool unsigned_fast(Op op, std::uint64_t a, std::uint64_t b, std::uint64_t& result) {
    switch (op) {
        case Op::add:
            return !__builtin_add_overflow(a, b, &result);
        case Op::sub:
            return !__builtin_sub_overflow(a, b, &result);
        case Op::mul:
            return !__builtin_mul_overflow(a, b, &result);
        case Op::div:
        case Op::rem:
            if (b == 0) {
                return false;
            }
            result = op == Op::div ? a / b : a % b;
            return true;
        default:
            return false;
    }
}

// a OP b for two Float64 values, IEEE 754 as float_binary computes it (a zero
// divisor gives an infinity or NaN, no panic). Declines rem, on which float_binary
// faults, and any other operator.
bool float_fast(Op op, double a, double b, double& result) {
    switch (op) {
        case Op::add:
            result = a + b;
            return true;
        case Op::sub:
            result = a - b;
            return true;
        case Op::mul:
            result = a * b;
            return true;
        case Op::div:
            result = a / b;
            return true;
        default:
            return false;
    }
}

// The arithmetic fast path of add, sub, mul, div and rem. Guard: left and right of
// one kind among Int32, Int64, UInt64 and Float64, and a result settle would not
// turn into a panic; the result, of the operands' kind, then goes over `out`, which
// may be `left` itself (both operands are read first). Fallback: false with nothing
// written, for the caller to run apply_binary unchanged (mismatched or non-numeric
// kinds, Float64 rem, overflow, a zero divisor).
bool fast_arith(Op op, const Value& left, const Value& right, Value& out) {
    const Kind kind = left.kind();
    if (kind != right.kind()) {
        return false;
    }
    switch (kind) {
        case Kind::int32:
        case Kind::int64: {
            const bool narrow = kind == Kind::int32;
            std::int64_t result = 0;
            if (!signed_fast(op, narrow, left.integer(), right.integer(), result)) {
                return false;
            }
            out = make_signed(narrow ? Num::int32 : Num::int64, result);
            return true;
        }
        case Kind::uint64: {
            std::uint64_t result = 0;
            if (!unsigned_fast(op, left.natural(), right.natural(), result)) {
                return false;
            }
            out = make_unsigned(result);
            return true;
        }
        case Kind::float64: {
            double result = 0.0;
            if (!float_fast(op, left.real(), right.real(), result)) {
                return false;
            }
            out = make_float(result);
            return true;
        }
        default:
            return false;
    }
}

// a CMP b on two numbers of one type. On Float64 the C++ operators agree with
// values_equal and values_less: NaN is unequal and unordered, so <= is < or ==.
template <typename T>
bool ordered(Op op, T a, T b) {
    switch (op) {
        case Op::eq:
            return a == b;
        case Op::ne:
            return a != b;
        case Op::lt:
            return a < b;
        case Op::le:
            return a <= b;
        case Op::gt:
            return a > b;
        case Op::ge:
            return a >= b;
        default:
            fault("not a comparison operator");
    }
}

// The comparison fast path of eq, ne, lt, le, gt and ge. Guard: left and right of
// one kind among Int32, Int64, UInt64 and Float64, compared inline. Fallback: any
// other pair goes through compare (values_equal, values_less) unchanged, so a
// mismatch is unequal and unordered kinds fault as before.
bool fast_compare(Op op, const Value& left, const Value& right) {
    const Kind kind = left.kind();
    if (kind == right.kind()) {
        switch (kind) {
            case Kind::int32:
            case Kind::int64:
                return ordered(op, left.integer(), right.integer());
            case Kind::uint64:
                return ordered(op, left.natural(), right.natural());
            case Kind::float64:
                return ordered(op, left.real(), right.real());
            default:
                break;
        }
    }
    return compare(op, left, right);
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

// The first enter of `function` in the run decodes it; decoded() finds it after that.
const Decoded* Machine::decode_first(std::uint32_t function) {
    std::vector<Decoded>& code = decoded_[function];
    code = decode(module_.functions[function], fuse_);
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

// x OP k: the local by reference and the constant, so a local of another kind (a
// Ref, a String) does exactly what load_local; push_int; OP did. Fast path:
// fast_compare, or fast_arith writing a new stack slot. Fallback: compare (inside
// fast_compare) or apply_binary, so a panic carries the operator's span; a panic
// ends the run, so the unit slot it leaves is never read. pc then continues past
// the push_int and the operator.
void Machine::local_const_op(Frame& current, const Decoded& in) {
    const Value& left = current.locals[in.a];
    const Value right = constant(in);
    if (is_comparison(in.op)) {
        stack_.push_back(make_bool(fast_compare(in.op, left, right)));
    } else {
        stack_.emplace_back();  // the result's slot
        if (!fast_arith(in.op, left, right, stack_.back())) {
            stack_.back() = apply_binary(*in.source, left, right);
        }
    }
    current.pc += 2;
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

// [l, r] -> [l CMP r]. Fast path: fast_compare, its Bool written over l and r
// dropped. Fallback: with fewer than two operands in this frame, comparison, which
// faults as before.
void Machine::compare_in_place(const Frame& current, Op op) {
    if (!has_operands(current, 2)) {
        return comparison(op);
    }
    Value& left = stack_[stack_.size() - 2];
    const bool result = fast_compare(op, left, stack_.back());
    stack_.pop_back();
    left = make_bool(result);
}

// store_local while on_destroy is empty (fast_store_), as in every production run.
// §6.1 step 3 then destroys the old value without an event and the assignment
// releases it all the same, so the Frame::live search and destroy are skipped; the
// moved flag is cleared as store_local clears it. Fallback: with no operand in this
// frame, store_local, which faults.
void Machine::assign_local(Frame& current, std::uint32_t slot) {
    if (!has_operands(current, 1)) {
        return store_local(current, slot);
    }
    current.locals[slot] = std::move(stack_.back());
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
// untouched stack. pc then continues past the store_local.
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
    ++current.pc;
}

// One flat switch over the compact opcodes; the cold ones run their ir instruction
// through step. pc moves past an instruction before it runs (a call returns to the
// next one). Only ret and expect can end the run, so only they test for its end.
// The counted loop runs the operators and store_local through the generic helpers;
// the uncounted one through the fast paths above.
template <bool kCounted>
void Machine::run() {
    for (;;) {
        Frame& current = frame();
        const Decoded& in = current.code[current.pc];
        if constexpr (kCounted) {
            count(current);
        }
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
                if (!kCounted && fast_store_) {
                    assign_local(current, in.a);
                } else {
                    store_local(current, in.a);
                }
                break;
            case code_of(Op::pop):
                pop();
                break;
            case code_of(Op::add):
            case code_of(Op::sub):
            case code_of(Op::mul):
            case code_of(Op::div):
            case code_of(Op::rem):
                if constexpr (kCounted) {
                    binary(*in.source);
                } else {
                    arith_in_place(current, in);
                }
                break;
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
                if constexpr (kCounted) {
                    comparison(in.op);
                } else {
                    compare_in_place(current, in.op);
                }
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
            case kLocalConstOp:
                local_const_op(current, in);
                break;
            case kLocalsBranch:
                current.pc = fast_compare(in.op, current.locals[in.a], current.locals[in.b])
                                 ? current.pc + 3
                                 : in.target;
                break;
            case kLocalConstBranch:
                current.pc = fast_compare(in.op, current.locals[in.a], constant(in))
                                 ? current.pc + 3
                                 : in.target;
                break;
            case kLocalConstStore:
                op_into_local(current, in, current.locals[in.a], constant(in));
                current.pc += 3;
                break;
            case kLocalsStore:
                op_into_local(current, in, current.locals[in.a], current.locals[in.b]);
                current.pc += 3;
                break;
            case kOpStore:
                op_store(current, in);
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

}  // namespace azri::vm_detail
