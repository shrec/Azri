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

// The decoded code of VM-5: value comparison (shared by the plain and the fused
// instructions), the decoder with its three fusions, and the Machine's run loop,
// one flat switch over the compact opcodes. The fusions are the sequences VM-2
// measured hottest (bench/vm/flow.py at 35c96b4): load_local, push_int and an
// operator; a compare of two locals or of a local and a constant followed by
// jump_if_false.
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
// kLocalConstBranch and kLocalsBranch (four instructions) before kLocalConstOp
// (three), none across a jump target after the first instruction.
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
    if (code[pc].op != Op::load_local || !unbroken(3)) {
        return std::nullopt;
    }
    const ir::Instruction& second = code[pc + 1];
    const ir::Instruction& third = code[pc + 2];
    const bool branch =
        is_comparison(third.op) && unbroken(4) && code[pc + 3].op == Op::jump_if_false;
    Decoded out;
    out.op = third.op;
    out.num = second.num;
    out.a = code[pc].a;
    out.source = &third;  // the operator: its op and span, as the plain sequence
    if (branch && integer_constant(second, third)) {
        out.code = kLocalConstBranch;
        out.imm = constant_bits(second);
        out.target = code[pc + 3].a;
        return out;
    }
    if (branch && second.op == Op::load_local) {
        out.code = kLocalsBranch;
        out.b = second.a;
        out.target = code[pc + 3].a;
        return out;
    }
    if (integer_constant(second, third) && is_local_const_operator(third.op)) {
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

// x OP k: the local by reference and the constant through the helpers the plain
// operator uses, so a panic carries the operator's span and a local of another
// kind (a Ref, a String) does exactly what load_local; push_int; OP did. pc then
// continues past the push_int and the operator.
void Machine::local_const_op(Frame& current, const Decoded& in) {
    const Value& left = current.locals[in.a];
    const Value right = constant(in);
    if (in.op == Op::add || in.op == Op::sub || in.op == Op::mul || in.op == Op::rem) {
        push(apply_binary(*in.source, left, right));
    } else {
        push(make_bool(compare(in.op, left, right)));
    }
    current.pc += 2;
}

// One flat switch over the compact opcodes; the cold ones run their ir instruction
// through step. pc moves past an instruction before it runs (a call returns to the
// next one). Only ret and expect can end the run, so only they test for its end.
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
                push(current.locals[in.a]);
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
            case kLocalConstOp:
                local_const_op(current, in);
                break;
            case kLocalsBranch:
                current.pc = compare(in.op, current.locals[in.a], current.locals[in.b])
                                 ? current.pc + 3
                                 : in.target;
                break;
            case kLocalConstBranch:
                current.pc = compare(in.op, current.locals[in.a], constant(in))
                                 ? current.pc + 3
                                 : in.target;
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
