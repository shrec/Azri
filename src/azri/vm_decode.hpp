#pragma once

#include <cstdint>
#include <vector>

#include "azri/ir.hpp"
#include "azri/vm_value.hpp"

// The VM's private decoded form of an ir::Function (VM-5). Shared by vm.cpp,
// vm_decode.cpp (the run loops) and vm_verify.cpp (the decoder, the verifier and the
// rewrite of a verified function, VM-10); not part of the public contract.
// ir::Instruction, ir::verify and everything outside the VM are unchanged.
//
// The Machine decodes a function the first time it enters it and keeps the result
// for the rest of the run. The decoded code has one slot per ir pc plus a trap slot
// after the last instruction, so every jump, and_then, or_else and branch_tag
// target, every return pc and Frame::pc mean the same pc in both forms: the jump
// target remapping is the identity. A fused instruction sits in the slot of the
// first instruction of its sequence and continues past the whole sequence. The
// slots it covers hold their own decoding, plain or fused (the operator slot of
// kLocalConstStore or kLocalsStore holds a kOpStore), but never run: only a jump
// could reach them, which the decoder rules out (see decode).
namespace azri::vm_detail {

// A compact opcode: 0 .. ir::kOpCount - 1 are the ir::Op of the same number, the
// fused ones and the trap follow.
using Code = std::uint16_t;

constexpr Code code_of(ir::Op op) noexcept {
    return static_cast<Code>(op);
}

constexpr bool is_comparison(ir::Op op) noexcept {
    return op == ir::Op::eq || op == ir::Op::ne || op == ir::Op::lt || op == ir::Op::le ||
           op == ir::Op::gt || op == ir::Op::ge;
}

// load_local x; push_int k; OP with OP in add, sub, mul, rem, lt, le, gt, ge, eq,
// ne on an integer num shared by push_int and OP: pushes x OP k.
inline constexpr Code kLocalConstOp = static_cast<Code>(ir::kOpCount);
// load_local x; load_local y; CMP; jump_if_false t with CMP in lt, le, gt, ge, eq,
// ne: continues at t unless x CMP y, pushes nothing.
inline constexpr Code kLocalsBranch = kLocalConstOp + 1;
// load_local x; push_int k; CMP; jump_if_false t, k as in kLocalConstOp: continues
// at t unless x CMP k, pushes nothing.
inline constexpr Code kLocalConstBranch = kLocalConstOp + 2;
// load_local x; push_int k; OP; store_local y with OP in add, sub, mul, div, rem, k
// as in kLocalConstOp: y = x OP k, pushes nothing (VM-6).
inline constexpr Code kLocalConstStore = kLocalConstOp + 3;
// load_local x; load_local y; OP; store_local z, OP as in kLocalConstStore:
// z = x OP y, pushes nothing (VM-6).
inline constexpr Code kLocalsStore = kLocalConstOp + 4;
// OP; store_local y, OP as in kLocalConstStore: pops r and l, y = l OP r (VM-6).
inline constexpr Code kOpStore = kLocalConstOp + 5;
// The slot after the last instruction: running into it faults as running past the
// end of the code always did.
inline constexpr Code kTrap = kLocalConstOp + 6;

// The per-operator codes of the uncounted loop (VM-8), after the trap: one block of
// kOperatorCount codes per Family, each operator's code at its index in kOperators.
// decode never emits them: specialize turns each fused code into its operator's, and
// the Machine applies it to the code it decodes with fusion, so the run loop knows
// the operator from the opcode and never switches on it again. Measured only
// together with the rest of VM-8 (callgrind total Ir against acb89f1: loop 0.550,
// calls 0.739, vectors 0.834); this design alone was not measured against a second
// switch on Decoded::op.
inline constexpr Code kOperatorCount = 11;
inline constexpr ir::Op kOperators[kOperatorCount] = {
    ir::Op::add, ir::Op::sub, ir::Op::mul, ir::Op::div, ir::Op::rem, ir::Op::eq,
    ir::Op::ne,  ir::Op::lt,  ir::Op::le,  ir::Op::gt,  ir::Op::ge};
inline constexpr Code kSpecialized = kTrap + 1;

// The blocks of per-operator codes. The first six are the fused codes kLocalConstOp
// to kOpStore in that order (specialize). The rest are the codes of a verified
// function (VM-10): only rewrite_verified (vm_verify.hpp) emits them, from what the
// verifier proved at that pc, and they do not re-check it:
// - stack: a plain operator whose two operands the verifier counted: no has_operands.
// - stack_int64: a plain operator on two operands proven Int64: no kind test.
// - const_op_int64, locals_branch_int64, const_branch_int64: the fused code with each
//   local operand proven Int64 and an Int64 constant: no kind test.
// - const_store_fast, locals_store_fast, op_store_fast: the fused store of a Machine
//   without RunHooks::on_destroy: no fast_store_ test (op_store_fast: no
//   has_operands either).
// - const_store_int64, locals_store_int64, op_store_int64: those stores with every
//   operand proven Int64: no kind test.
// The overflow and division checks stay in every one: they depend on the values.
enum class Family : Code {
    const_op,
    locals_branch,
    const_branch,
    const_store,
    locals_store,
    op_store,
    stack,
    stack_int64,
    const_op_int64,
    locals_branch_int64,
    const_branch_int64,
    const_store_fast,
    const_store_int64,
    locals_store_fast,
    locals_store_int64,
    op_store_fast,
    op_store_int64,
};
inline constexpr Code kFamilyCount = static_cast<Code>(Family::op_store_int64) + 1;

// The index of `op` in kOperators, or kOperatorCount for any other operation.
constexpr Code operator_index(ir::Op op) noexcept {
    Code index = 0;
    while (index < kOperatorCount && kOperators[index] != op) {
        ++index;
    }
    return index;
}

// The code of `op` in block `family`.
constexpr Code family_code(Family family, ir::Op op) noexcept {
    return static_cast<Code>(kSpecialized + static_cast<Code>(family) * kOperatorCount +
                             operator_index(op));
}

// The per-operator code of fused code `fused` (kLocalConstOp to kOpStore) with `op`.
constexpr Code specialized(Code fused, ir::Op op) noexcept {
    return family_code(static_cast<Family>(fused - kLocalConstOp), op);
}

// The single codes of a verified function (VM-10), after the blocks: store_local of
// a Machine without on_destroy (no operand count, no fast_store_ test),
// jump_if_false (no operand count; kVerifiedBranchBool on an operand proven Bool, no
// kind test either), call (no argument count: enter's arity check is the verifier's),
// ret (no operand count), load_local and push_int (no capacity test: enter_frame
// reserved the function's maximum depth) and a value-level call_builtin (no operand
// count: the verifier counted builtin_operands).
inline constexpr Code kVerifiedStore = kSpecialized + kFamilyCount * kOperatorCount;
inline constexpr Code kVerifiedBranch = kVerifiedStore + 1;
inline constexpr Code kVerifiedCall = kVerifiedStore + 2;
inline constexpr Code kVerifiedRet = kVerifiedStore + 3;
inline constexpr Code kVerifiedBranchBool = kVerifiedStore + 4;
inline constexpr Code kVerifiedLoad = kVerifiedStore + 5;
inline constexpr Code kVerifiedPushInt = kVerifiedStore + 6;
inline constexpr Code kVerifiedBuiltin = kVerifiedStore + 7;

static_assert(kVerifiedBuiltin <= 0xFFFF, "every code fits a Code");

// One decoded instruction, at most 32 bytes (static_asserted below); an
// ir::Instruction also carries a std::string and a std::vector.
// - code: the compact opcode; in code the Machine decodes with fusion, a fused
//   instruction's per-operator code (specialize), and in a verified function's code
//   the verified code the verifier's facts chose (rewrite_verified, VM-10).
// - op: the instruction's ir::Op; for a fused one the operator's (OP or CMP).
// - num: the instruction's num; for a fused one starting at load_local its second
//   instruction's (the push_int's where there is one), for kOpStore the operator's.
// - a, b: the instruction's operands (slot, jump target, count, function, tag);
//   a fused one starting at load_local has slot x in a and, for kLocalsBranch and
//   kLocalsStore, slot y in b.
// - target: the jump_if_false target of kLocalsBranch and kLocalConstBranch; the
//   stored local (y, or z of kLocalsStore) of kLocalConstStore, kLocalsStore and
//   kOpStore.
//   For addr_field and addr_index, how the address is used (classify_addresses).
// - imm: the constant of push_int, push_bool and the fused ones with a constant:
//   the integer, or a UInt64's bits.
// - source: the ir instruction of this pc, whose fields (text, targets, builtin)
//   and span the cold instructions read; for a fused one the operator, so its
//   panics carry the operator's span; null for the trap.
struct Decoded {
    Code code = kTrap;
    ir::Op op = ir::Op::push_unit;
    ir::Num num = ir::Num::int64;
    std::uint32_t a = 0;
    std::uint32_t b = 0;
    std::uint32_t target = 0;
    std::int64_t imm = 0;
    const ir::Instruction* source = nullptr;
};

static_assert(sizeof(Decoded) <= 32, "a decoded instruction stays compact");
static_assert(ir::kOpCount + 6 <= 0xFFFF, "every compact opcode fits a Code");

// The decoded code of `function`: code.size() + 1 slots, the last the trap. With
// `fuse`, the slot of the first instruction of each sequence above holds the fused
// instruction, the longest sequence first, but only when no instruction of the
// sequence after the first is a target of a jump, jump_if_false, and_then, or_else
// or branch_tag. Without `fuse` every slot is its own instruction
// (RunHooks::step_limit and RunHooks::flow count ir instructions, so the Machine
// decodes so when either is set).
std::vector<Decoded> decode(const ir::Function& function, bool fuse);

// Turns every fused code in `code` (kLocalConstOp to kOpStore) into the per-operator
// code of its Decoded::op (VM-8); every other slot is left as it is. The Machine
// applies it to the code it decodes with fusion, which only the uncounted loop runs,
// and then, for a verified function, rewrite_verified (vm_verify.hpp, VM-10).
void specialize(std::vector<Decoded>& code);

// VM-9: stores in the target of each addr_field and addr_index slot of `code`, the
// decoding of `function`, how the address it pushes is used (vm.cpp AddressUse:
// read, write or escape, escape being 0), so place_op loads the answer instead of
// scanning the ir on every execution. The Machine applies it to every function it
// decodes, with or without fusion; a fused instruction never covers either op.
void classify_addresses(const ir::Function& function, std::vector<Decoded>& code);

// The value of comparison `op` (eq, ne, lt, le, gt, ge) on left and right, through
// values_equal and values_less, exactly as the plain comparison instructions do.
bool compare(ir::Op op, const Value& left, const Value& right);

}  // namespace azri::vm_detail
