#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

#include "azri/ir.hpp"
#include "azri/vm_value.hpp"

// The VM's private decoded form of an ir::Function (VM-5), and the kernels the run
// loops compute operators and place operations with (at the end). Shared by vm.cpp
// (the counted run loop), vm_run.cpp (the uncounted one) and vm_verify.cpp (the
// decoder, the verifier and the rewrite of a verified function, VM-10); not part of
// the public contract.
// ir::Instruction, ir::verify and everything outside the VM are unchanged.
//
// The Machine decodes a function the first time it enters it and keeps the result
// for the rest of the run. The decoded code has one slot per ir pc plus a trap slot
// after the last instruction, so every jump, and_then, or_else and branch_tag
// target, every return pc and Frame::pc mean the same pc in both forms: the jump
// target remapping is the identity. A fused instruction sits in the slot of the
// first instruction of its sequence and continues past the whole sequence. The
// slots it covers hold their own decoding, plain or fused (the operator slot of
// kLocalConstStore or kLocalsStore holds a kOpStore), and run only where a fused
// place chain declines (VM-16): it then does what its addr_local does and continues
// at the next slot, so the covered plain instructions finish the chain. No jump
// reaches a covered slot: the decoder rules that out (see decode).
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
// The back_ blocks (VM-18) are the back-edge copies fuse_back_edges (vm_internal.hpp)
// makes of the four compare-and-branch blocks, in that order, in a jump's slot.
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
    back_locals_branch,
    back_const_branch,
    back_locals_branch_int64,
    back_const_branch_int64,
};
inline constexpr Code kFamilyCount = static_cast<Code>(Family::back_const_branch_int64) + 1;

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
// ret where the verifier proved the result is the frame's only operand (VM-15: the
// result stays where it lies, no operand count, move or destructor; a ret with more
// operands keeps the checked code), load_local and push_int (no capacity test:
// enter_frame reserved the function's maximum depth) and a value-level call_builtin
// (no operand count: the verifier counted builtin_operands).
inline constexpr Code kVerifiedStore = kSpecialized + kFamilyCount * kOperatorCount;
inline constexpr Code kVerifiedBranch = kVerifiedStore + 1;
inline constexpr Code kVerifiedCall = kVerifiedStore + 2;
inline constexpr Code kVerifiedRet = kVerifiedStore + 3;
inline constexpr Code kVerifiedBranchBool = kVerifiedStore + 4;
inline constexpr Code kVerifiedLoad = kVerifiedStore + 5;
inline constexpr Code kVerifiedPushInt = kVerifiedStore + 6;
inline constexpr Code kVerifiedBuiltin = kVerifiedStore + 7;
// push_int of an Int256 or UInt256 constant (INT-2), in every decoded code, fused or
// not: Decoded::imm holds the address of the constant Value bind_wide_constants built
// at decode, so running it is one copy (one reference count increment), never a parse.
inline constexpr Code kPushWide = kVerifiedStore + 8;

// How the address that an addr_field or addr_index pushes is used, which picks the
// path to its place (the Value class comment, vm_value.hpp; vm.cpp field_place and
// element_place, and the run loop's place operations, VM-16):
//   read    straight into a load, which copies the place: the read path, so a
//           read never clones a shared cell. No write goes through the address.
//   write   into a store whose right side only computes on constants and locals:
//           the write path (items_mut, dictionary_mut). Nothing in between can
//           copy a value sharing a cell of the place, write through another
//           address or run a call, so the address dies before its cell is
//           shared again and needs no pin.
//   escape  anything else (a Ref or Mut binding, a call argument, a mutating
//           built-in's receiver, a for variable, a right side that reads another
//           place or calls): the pinned write path (items_pinned,
//           dictionary_pinned).
// The answer depends only on the function's ir and the pc, so classify_addresses
// computes it once, when the function is decoded, into the Decoded slot's target;
// escape is 0, so a slot never classified takes the conservative path.
enum class AddressUse : std::uint32_t { escape, read, write };

// The place chains of VM-16, fused only in code decoded with fusion (the uncounted
// loop): the ones bench/vm/flow.py counted hottest at 199612c, addr_local -> deref ->
// addr_field (11.9% of fields' steps, then deref -> addr_field -> load 4.8%) and
// addr_local -> addr_field -> load (4.4% of copies'). a is the local x, b the field f,
// target the AddressUse of the chain's addr_field (classify_addresses). A chain whose
// hot path does not hold declines (vm_decode.hpp, the place operations).
// addr_local x; deref; addr_field f; load: pushes a copy of field f of x's referent.
inline constexpr Code kRefFieldLoad = kVerifiedStore + 9;
// addr_local x; addr_field f; load: pushes a copy of field f of x.
inline constexpr Code kLocalFieldLoad = kVerifiedStore + 10;
// addr_local x; deref; addr_field f, not followed by load (the target of a store in
// fields.azr): pushes the address of field f of x's referent. decode emits
// kRefFieldAddr; classify_addresses adds the addr_field's AddressUse, so the code
// itself is the path: kRefFieldAddr + escape, + read or + write.
inline constexpr Code kRefFieldAddr = kVerifiedStore + 11;

// The codes of VM-17, which only bind_hot_codes (vm_frames.cpp) emits, into code decoded
// with fusion after specialize and rewrite_verified. kPushString in every such code; the
// others only at a pc the verifier reached in a verified function of a Machine without
// on_destroy, so they skip what it proved (operand count, slot, open scope) and keep only
// the tests that depend on values (a kind, a tag, a field, a key, an index). Where one
// fails, the instruction declines with nothing changed and the plain one runs (step; a
// built-in value_builtin), which raises the same panic or fault.
// push_string: a copy of the String Value made once at decode, imm its address (as
// kPushWide, the same code): one more reference to its cell, no new cell. That Value keeps
// a reference for the run, so no copy owns the cell alone and no write reaches the literal.
inline constexpr Code kPushString = kPushWide;
inline constexpr Code kVerifiedBind = kRefFieldAddr + 3;       // bind_local, unbound_binds proved
inline constexpr Code kVerifiedMove = kVerifiedBind + 1;       // move_local
inline constexpr Code kVerifiedScopeEnd = kVerifiedBind + 2;   // scope_end
inline constexpr Code kVerifiedStruct = kVerifiedBind + 3;     // make_struct
inline constexpr Code kVerifiedVariant = kVerifiedBind + 4;    // make_variant with a payload
inline constexpr Code kVerifiedTag = kVerifiedBind + 5;        // make_variant without one
inline constexpr Code kVerifiedBranchTag = kVerifiedBind + 6;  // imm: &targets[0], b: count
inline constexpr Code kVerifiedUnwrap = kVerifiedBind + 7;     // unwrap_payload
inline constexpr Code kVerifiedDeref = kVerifiedBind + 8;      // deref
inline constexpr Code kVerifiedPlaceLoad = kVerifiedBind + 9;  // load
inline constexpr Code kVerifiedPlaceStore = kVerifiedBind + 10;  // store
// addr_index (read) and the load after it, no jump target: a copy of v[i] or d[key].
inline constexpr Code kIndexLoad = kVerifiedBind + 11;
// The hot value-level built-ins, each running its own kernel.
inline constexpr Code kVectorLength = kVerifiedBind + 12;
inline constexpr Code kVectorPush = kVerifiedBind + 13;
inline constexpr Code kStringLength = kVerifiedBind + 14;
inline constexpr Code kStringConcat = kVerifiedBind + 15;
inline constexpr Code kIntegerText = kVerifiedBind + 16;       // to_string, not kWideOperands
inline constexpr Code kDictionaryHas = kVerifiedBind + 17;     // dictionary_contains_key
inline constexpr Code kDictionarySet = kVerifiedBind + 18;
inline constexpr Code kDictionaryRemove = kVerifiedBind + 19;
// addr_field and addr_index with their AddressUse in the code: + escape, + read, + write.
inline constexpr Code kVerifiedAddrField = kVerifiedBind + 20;
inline constexpr Code kVerifiedAddrIndex = kVerifiedBind + 23;

// One past the last Code: run<false>'s dispatch table has an entry per Code below it
// (vm_run.cpp, VM-18). Every Code the decoder gives out is below it, proven here once:
// code_of of any ir::Op value (one byte, so even an Op past ir::kOpCount stays a table
// index, as it stayed a switch value) and each named code of this header.
inline constexpr Code kCodeCount = kVerifiedAddrIndex + static_cast<Code>(AddressUse::write) + 1;
static_assert(kCodeCount <= 0xFFFF, "every code fits a Code");
static_assert(kCodeCount > std::numeric_limits<std::underlying_type_t<ir::Op>>::max(),
              "code_of of every ir::Op value indexes the dispatch table");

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
//   kLocalsStore, slot y in b; a fused place chain (VM-16) the local in a and the
//   field in b.
// - target: the jump_if_false target of kLocalsBranch and kLocalConstBranch; the
//   stored local (y, or z of kLocalsStore) of kLocalConstStore, kLocalsStore and
//   kOpStore.
//   For addr_field and addr_index, how the address is used (classify_addresses); for
//   a fused place chain, how its addr_field's address is used.
// - imm: the constant of push_int, push_bool and the fused ones with a constant:
//   the integer, or a UInt64's bits; for kPushWide the address of its constant Value.
// - A back-edge copy (VM-18) is its head with the head's exit in target and the loop
//   body's pc (the head's + 4) in its free field: imm for a locals head, b for a
//   constant one.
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
// decoding of `function`, how the address it pushes is used (AddressUse: read, write
// or escape, escape being 0), so place_op and the run loop load the answer instead of
// scanning the ir on every execution. The Machine applies it to every function it
// decodes, with or without fusion. A fused place chain (VM-16) gets the use of its
// addr_field in its own target, and kRefFieldAddr the code of that use; the plain
// addr_field slot it covers is classified too, for the plain path a declined chain runs.
void classify_addresses(const ir::Function& function, std::vector<Decoded>& code);

// INT-2: builds, once per function and run, the constant Value of each push_int of an
// Int256 or UInt256 in `function` (its decimal text read here, never when it runs) and
// appends it to `pool`, which keeps it for the run; the push_int's slot in `code`, its
// decoding, becomes kPushWide with the Value's address in imm. A std::deque never moves
// an element it appends behind, so every address stays valid. Bound: one Value per
// such push_int of the functions decoded. In vm_wide.cpp.
void bind_wide_constants(const ir::Function& function, std::vector<Decoded>& code,
                         std::deque<Value>& pool);

// The constant Value of a kPushWide slot (bind_wide_constants).
[[gnu::always_inline]] inline const Value& wide_constant(const Decoded& in) noexcept {
    return *reinterpret_cast<const Value*>(static_cast<std::intptr_t>(in.imm));
}

// The constant of a push_int or a fused instruction, as push_int makes it. Here since
// VM-16, which moved the counted loop to vm.cpp: both run loops read it.
[[gnu::always_inline]] inline Value constant(const Decoded& in) noexcept {
    return in.num == ir::Num::uint64 ? make_unsigned(static_cast<std::uint64_t>(in.imm))
                                     : make_signed(in.num, in.imm);
}

// The value of comparison `op` (eq, ne, lt, le, gt, ge) on left and right, through
// values_equal and values_less, exactly as the plain comparison instructions do.
bool compare(ir::Op op, const Value& left, const Value& right);

// The kernels of the uncounted loop (vm_run.cpp), after LuaJIT's interpreter: the
// operands' kinds are tested inline and the common case is computed in place, without
// the generic helper. A kernel never raises a panic: where settle would raise one, or
// where an operand is of another kind, it declines, and the caller runs the generic
// helper on the untouched operands, which raises the same panic (AZ code and the
// operator's span) or faults, exactly as before. An Int32 operand lies in the Int32
// range, as signed_exact and multiply_fits assume too. (Here since VM-15, which moved
// them out of vm_internal.hpp to keep that header under the size limit.) The ones the
// run loop's Int64 cases call are forced inline (VM-15), so -O2 and -O3 compile them
// alike instead of each deciding by its own inlining heuristics.

// The raw store (VM-8): `value` into `slot`. When the old value owns no cell (unit, a
// Bool or a number) its destructor would do nothing, so `value` is built in its place,
// header, tag and payload (16 bytes), without the generic assignment's construct, swap
// and destruct. Otherwise it is assigned as before, which releases the old cell.
[[gnu::always_inline]] inline void overwrite(Value& slot, Value&& value) noexcept {
    if (slot.kind() <= Value::Kind::float64) [[likely]] {
        ::new (static_cast<void*>(&slot)) Value(std::move(value));
    } else {
        slot = std::move(value);
    }
}

// The raw store into a slot the verifier proved holds an Int64, Float64 or Bool
// (VM-10): it owns no cell, so `value` is built in its place without a kind test.
[[gnu::always_inline]] inline void overwrite_scalar(Value& slot, Value&& value) noexcept {
    ::new (static_cast<void*>(&slot)) Value(std::move(value));
}

[[gnu::always_inline]] inline bool is_int64(const Value& value) noexcept {
    return value.kind() == Value::Kind::int64;
}

// The integer of an operand or local the verifier proved Int64 (VM-10): the hint lets
// the compiler drop integer()'s kind test. Only a verified function's codes call it,
// at a pc whose facts prove the kind, so the hint holds.
[[gnu::always_inline]] inline std::int64_t proven_int64(const Value& value) noexcept {
    if (!is_int64(value)) {
        std::unreachable();
    }
    return value.integer();
}

// The Int64 kernels (VM-8): both operands Int64, the operator a template argument, so
// each compiles to the bare operation. int64_arith declines (false, nothing written)
// exactly where signed_fast declines: on overflow, a zero divisor, MIN / -1 and
// MIN % -1; div and rem compute a / b and a % b behind the same guards.
template <ir::Op kOp>
[[gnu::always_inline]] inline bool int64_arith(std::int64_t a, std::int64_t b,
                                               std::int64_t& result) noexcept {
    if constexpr (kOp == ir::Op::add) {
        return !__builtin_add_overflow(a, b, &result);
    } else if constexpr (kOp == ir::Op::sub) {
        return !__builtin_sub_overflow(a, b, &result);
    } else if constexpr (kOp == ir::Op::mul) {
        return !__builtin_mul_overflow(a, b, &result);
    } else {
        static_assert(kOp == ir::Op::div || kOp == ir::Op::rem, "an arithmetic operator");
        if (b == 0 || (b == -1 && a == std::numeric_limits<std::int64_t>::min())) {
            return false;
        }
        result = kOp == ir::Op::div ? a / b : a % b;
        return true;
    }
}

template <ir::Op kOp>
[[gnu::always_inline]] inline bool int64_compare(std::int64_t a, std::int64_t b) noexcept {
    if constexpr (kOp == ir::Op::eq) {
        return a == b;
    } else if constexpr (kOp == ir::Op::ne) {
        return a != b;
    } else if constexpr (kOp == ir::Op::lt) {
        return a < b;
    } else if constexpr (kOp == ir::Op::le) {
        return a <= b;
    } else if constexpr (kOp == ir::Op::gt) {
        return a > b;
    } else {
        static_assert(kOp == ir::Op::ge, "a comparison operator");
        return a >= b;
    }
}

// The VM-6 kernels, every kind and the operator at run time: the fallbacks of the
// Int64 ones and the fast paths of Int32, UInt64 and Float64.
inline constexpr std::int64_t kInt64Low = std::numeric_limits<std::int64_t>::min();
inline constexpr std::int64_t kInt32Low = std::numeric_limits<std::int32_t>::min();
inline constexpr std::int64_t kInt32High = std::numeric_limits<std::int32_t>::max();

// a OP b for two Int64 or two Int32 (`narrow`) values. Declines on overflow, on
// MIN / -1 and MIN % -1 (AZ-P0001) and on a zero divisor (AZ-P0002), before any
// C++ division could trap. Int32 operands cannot overflow an int64, so an Int32
// result is range-checked afterwards. Any other operator declines.
inline bool signed_fast(ir::Op op, bool narrow, std::int64_t a, std::int64_t b,
                        std::int64_t& result) {
    switch (op) {
        case ir::Op::add:
            if (__builtin_add_overflow(a, b, &result)) {
                return false;
            }
            break;
        case ir::Op::sub:
            if (__builtin_sub_overflow(a, b, &result)) {
                return false;
            }
            break;
        case ir::Op::mul:
            if (__builtin_mul_overflow(a, b, &result)) {
                return false;
            }
            break;
        case ir::Op::div:
        case ir::Op::rem:
            if (b == 0 || (b == -1 && a == (narrow ? kInt32Low : kInt64Low))) {
                return false;
            }
            result = op == ir::Op::div ? a / b : a % b;
            return true;  // in range: the operands are and MIN / -1 declined
        default:
            return false;
    }
    return !narrow || (result >= kInt32Low && result <= kInt32High);
}

// a OP b for two UInt64 values. Declines on overflow (AZ-P0001) and on a zero
// divisor (AZ-P0002). Any other operator declines.
inline bool unsigned_fast(ir::Op op, std::uint64_t a, std::uint64_t b, std::uint64_t& result) {
    switch (op) {
        case ir::Op::add:
            return !__builtin_add_overflow(a, b, &result);
        case ir::Op::sub:
            return !__builtin_sub_overflow(a, b, &result);
        case ir::Op::mul:
            return !__builtin_mul_overflow(a, b, &result);
        case ir::Op::div:
        case ir::Op::rem:
            if (b == 0) {
                return false;
            }
            result = op == ir::Op::div ? a / b : a % b;
            return true;
        default:
            return false;
    }
}

// a OP b for two Float64 values, IEEE 754 as float_binary computes it (a zero
// divisor gives an infinity or NaN, no panic). Declines rem, on which float_binary
// faults, and any other operator.
inline bool float_fast(ir::Op op, double a, double b, double& result) {
    switch (op) {
        case ir::Op::add:
            result = a + b;
            return true;
        case ir::Op::sub:
            result = a - b;
            return true;
        case ir::Op::mul:
            result = a * b;
            return true;
        case ir::Op::div:
            result = a / b;
            return true;
        default:
            return false;
    }
}

// The arithmetic fast path of add, sub, mul, div and rem. Guard: left and right of
// one kind among Int32, Int64, UInt64 and Float64, and a result settle would not
// turn into a panic; the result, of the operands' kind, then goes over `out` by the
// raw store, and `out` may be `left` itself (both operands are read first).
// Fallback: false with nothing written, for the caller to run apply_binary unchanged
// (mismatched or non-numeric kinds, Float64 rem, overflow, a zero divisor).
inline bool fast_arith(ir::Op op, const Value& left, const Value& right, Value& out) {
    const Value::Kind kind = left.kind();
    if (kind != right.kind()) {
        return false;
    }
    switch (kind) {
        case Value::Kind::int32:
        case Value::Kind::int64: {
            const bool narrow = kind == Value::Kind::int32;
            std::int64_t result = 0;
            if (!signed_fast(op, narrow, left.integer(), right.integer(), result)) {
                return false;
            }
            overwrite(out, make_signed(narrow ? ir::Num::int32 : ir::Num::int64, result));
            return true;
        }
        case Value::Kind::uint64: {
            std::uint64_t result = 0;
            if (!unsigned_fast(op, left.natural(), right.natural(), result)) {
                return false;
            }
            overwrite(out, make_unsigned(result));
            return true;
        }
        case Value::Kind::float64: {
            double result = 0.0;
            if (!float_fast(op, left.real(), right.real(), result)) {
                return false;
            }
            overwrite(out, make_float(result));
            return true;
        }
        default:
            return false;
    }
}

// a CMP b on two numbers of one type. On Float64 the C++ operators agree with
// values_equal and values_less: NaN is unequal and unordered, so <= is < or ==.
template <typename T>
bool ordered(ir::Op op, T a, T b) {
    switch (op) {
        case ir::Op::eq:
            return a == b;
        case ir::Op::ne:
            return a != b;
        case ir::Op::lt:
            return a < b;
        case ir::Op::le:
            return a <= b;
        case ir::Op::gt:
            return a > b;
        case ir::Op::ge:
            return a >= b;
        default:
            fault("not a comparison operator");
    }
}

// The comparison fast path of eq, ne, lt, le, gt and ge. Guard: left and right of
// one kind among Int32, Int64, UInt64 and Float64, compared inline. Fallback: any
// other pair goes through compare (values_equal, values_less) unchanged, so a
// mismatch is unequal and unordered kinds fault as before.
inline bool fast_compare(ir::Op op, const Value& left, const Value& right) {
    const Value::Kind kind = left.kind();
    if (kind == right.kind()) {
        switch (kind) {
            case Value::Kind::int32:
            case Value::Kind::int64:
                return ordered(op, left.integer(), right.integer());
            case Value::Kind::uint64:
                return ordered(op, left.natural(), right.natural());
            case Value::Kind::float64:
                return ordered(op, left.real(), right.real());
            default:
                break;
        }
    }
    return compare(op, left, right);
}

// The place operations of the uncounted loop (VM-16): addr_local, deref, addr_field,
// addr_index, load and store, and the field chains decode fuses, run without step,
// place_op or a 16-byte address pushed and popped between the steps of a chain. Each
// one does what vm.cpp place_op does where its hot path holds: an address operand with
// a target, a Ref or Mut referent, an aggregate with the field, a vector with an Int64
// index in range. Anywhere else it declines with nothing changed: the run loop then runs
// the plain instruction through step on the untouched stack (a box, a dictionary,
// AZ-P0003, a fault), and a fused chain pushes the address of its local, as addr_local
// does, and continues at the plain slots it covers, so every panic and fault is the
// plain sequence's. A field or element comes by the path its AddressUse picks, as
// field_place and element_place (vm.cpp) take it: read by items() (a shared cell stays
// shared), write by items_mut() (a shared cell is cloned first), escape by
// items_pinned(). Only std::vector's inline accessors (size, data) are used, no member
// call. The x86-64 counts in the comments below are measured: the instructions on the hot
// path from the case's entry to its jump back to the dispatch (the dispatch's own 8 not
// counted), in run<false> of a Release g++ 14 build, by objdump (2026-12-16). No such path
// calls a function for an Int64 or an address.

// Field `field` of `aggregate` by the path kUse picks; null, nothing changed, unless
// `aggregate` is an aggregate with that field (require_field's test). VM-17: the kind is
// read once into a register, against the header stored to the stack and one byte read
// back that objdump showed at 753729a (hypothesis, not measured yet).
template <AddressUse kUse>
[[gnu::always_inline]] inline Value* field_in(Value& aggregate, std::uint32_t field) {
    const Value::Kind kind = aggregate.kind();
    if (kind != Value::Kind::aggregate || field >= aggregate.items().size()) {
        return nullptr;
    }
    if constexpr (kUse == AddressUse::read) {
        return const_cast<Value*>(aggregate.items().data()) + field;  // only a load follows
    } else if constexpr (kUse == AddressUse::write) {
        return aggregate.items_mut().data() + field;
    } else {
        return aggregate.items_pinned().data() + field;
    }
}

// Element `index` of `vector` by the path kUse picks; null, nothing changed, unless
// `vector` is a vector and `index` an Int64 in range (vector_position's tests).
template <AddressUse kUse>
[[gnu::always_inline]] inline Value* element_in(Value& vector, const Value& index) {
    if (vector.kind() != Value::Kind::vector || index.kind() != Value::Kind::int64 ||
        index.integer() < 0 ||
        index.integer() >= static_cast<std::int64_t>(vector.items().size())) {
        return nullptr;
    }
    const auto at = static_cast<std::size_t>(index.integer());
    if constexpr (kUse == AddressUse::read) {
        return const_cast<Value*>(vector.items().data()) + at;  // only a load follows
    } else if constexpr (kUse == AddressUse::write) {
        return vector.items_mut().data() + at;
    } else {
        return vector.items_pinned().data() + at;
    }
}

// The address of `target` built in `slot` (an address owns no cell) or pushed (VM-17): by
// the copy, which leaves its source as it is, where the move that VM-16 used stored unit
// into a stack temporary first (objdump at 753729a; the saving is a hypothesis, not
// measured yet).
[[gnu::always_inline]] inline void place_address(Value& slot, Value* target) {
    const Value address = make_address(target);
    ::new (static_cast<void*>(&slot)) Value(address);
}
[[gnu::always_inline]] inline void push_address(OperandStack& stack, Value* target) {
    const Value address = make_address(target);
    stack.push(address);
}

// deref: [address of a Ref or Mut] -> [address of its referent], over the operand.
// Measured (VM-16): 27 instructions, 9 of them the frame's operand count, which the
// verified code (kVerifiedDeref) no longer runs; removes step's two switches and
// place_op's pop and push.
[[gnu::always_inline]] inline bool deref_top(Value& top) {
    const Value* const handle = top.target();
    Value* const referent = handle == nullptr ? nullptr : handle->target();
    if (referent == nullptr) {
        return false;  // a box or a fault: place_op's referent
    }
    place_address(top, referent);
    return true;
}

// addr_field: [address] -> [address of field `field`] by the path of kUse. The verified
// codes (kVerifiedAddrField + use) carry the use; field_top, for unverified code, still
// tests in.target. Measured (VM-16, field_top): 49 instructions on the read path, 56 on
// the escape path; removes step's two switches and place_op's pop and push.
template <AddressUse kUse>
[[gnu::always_inline]] inline bool field_use(Value& top, std::uint32_t field) {
    Value* const aggregate = top.target();
    Value* const place = aggregate == nullptr ? nullptr : field_in<kUse>(*aggregate, field);
    if (place == nullptr) {
        return false;
    }
    place_address(top, place);
    return true;
}
[[gnu::always_inline]] inline bool field_top(Value& top, const Decoded& in) {
    const auto use = static_cast<AddressUse>(in.target);
    return use == AddressUse::read    ? field_use<AddressUse::read>(top, in.a)
           : use == AddressUse::write ? field_use<AddressUse::write>(top, in.a)
                                      : field_use<AddressUse::escape>(top, in.a);
}

// addr_index: [address, index] -> [address of the element] by the path of kUse, as
// field_use and field_top. Measured (VM-16, index_top): 54 instructions on the read path,
// 61 on the escape path; removes step, place_op and two pops.
template <AddressUse kUse>
[[gnu::always_inline]] inline bool index_use(OperandStack& stack) {
    Value* const vector = stack.below(1).target();
    Value* const place = vector == nullptr ? nullptr : element_in<kUse>(*vector, stack.back());
    if (place == nullptr) {
        return false;
    }
    stack.drop_scalar();  // the Int64 index: no cell
    place_address(stack.back(), place);
    return true;
}
[[gnu::always_inline]] inline bool index_top(OperandStack& stack, const Decoded& in) {
    const auto use = static_cast<AddressUse>(in.target);
    return use == AddressUse::read    ? index_use<AddressUse::read>(stack)
           : use == AddressUse::write ? index_use<AddressUse::write>(stack)
                                      : index_use<AddressUse::escape>(stack);
}

// load: [address] -> [copy of the place], over the operand (an address owns no cell).
// The copy is made first, so a copy_cell that throws leaves the operand as it was.
// Measured: 30 instructions for an Int64 place; removes step, place_op and a pop.
[[gnu::always_inline]] inline bool load_top(Value& top) {
    const Value* const place = top.target();
    if (place == nullptr) {
        return false;
    }
    Value copy(*place);
    overwrite_scalar(top, std::move(copy));
    return true;
}

// store: [address, value] -> [], the value into the place by the raw store (as the
// generic assignment, which releases an old value that owns a cell). Measured: 33
// instructions over a scalar; removes step, place_op and two checked pops.
[[gnu::always_inline]] inline bool store_top(OperandStack& stack) {
    Value* const place = stack.below(1).target();
    if (place == nullptr) {
        return false;
    }
    overwrite(*place, stack.pop());
    stack.drop_scalar();  // the address: no cell
    return true;
}

// kRefFieldLoad: [] -> [copy of field in.b of the referent of `local`], by the read path
// (a load right after an addr_field is always classified read). Declined: [address of
// `local`]. Measured (VM-16): 44 instructions for an Int64 field, its last 3 (stack top,
// ip, jump back) in run<false>'s .cold section, where GCC placed them; VM-17 marks the
// success branch [[likely]] in the run loop instead of the decline [[unlikely]] here
// (hypothesis, not measured yet). Removes three dispatches, four step calls and three
// address pushes and pops.
[[gnu::always_inline]] inline bool ref_field_load(OperandStack& stack, Value& local,
                                                  const Decoded& in) {
    Value* const referent = local.target();
    const Value* const field =
        referent == nullptr ? nullptr : field_in<AddressUse::read>(*referent, in.b);
    if (field == nullptr) {
        push_address(stack, &local);
        return false;
    }
    stack.push(*field);
    return true;
}

// kLocalFieldLoad: [] -> [copy of field in.b of `local`], by the read path. Declined:
// [address of `local`]. Measured (VM-16): 37 instructions for an Int64 field, its last 3
// in run<false>'s .cold section as kRefFieldLoad's (the same VM-17 change); removes two
// dispatches, three step calls and two address pushes and pops.
[[gnu::always_inline]] inline bool local_field_load(OperandStack& stack, Value& local,
                                                    const Decoded& in) {
    const Value* const field = field_in<AddressUse::read>(local, in.b);
    if (field == nullptr) {
        push_address(stack, &local);
        return false;
    }
    stack.push(*field);
    return true;
}

// kRefFieldAddr + kUse: [] -> [address of field in.b of the referent of `local`], by the
// path of kUse, the AddressUse of the chain's addr_field. Declined: [address of
// `local`]. Measured (VM-16): 45 instructions for read, 50 for write, 51 for escape (the
// pin); removes two dispatches, three step calls and two address pushes and pops.
template <AddressUse kUse>
[[gnu::always_inline]] inline bool ref_field_addr(OperandStack& stack, Value& local,
                                                  const Decoded& in) {
    Value* const referent = local.target();
    Value* const field = referent == nullptr ? nullptr : field_in<kUse>(*referent, in.b);
    push_address(stack, field != nullptr ? field : &local);
    return field != nullptr;
}

}  // namespace azri::vm_detail
