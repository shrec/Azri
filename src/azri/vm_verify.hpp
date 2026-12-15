#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "azri/ir.hpp"
#include "azri/vm_decode.hpp"

// The decode-time verifier of VM-10, after LuaJIT: a function is verified once, when
// the Machine decodes it on its first enter in the run, and its codes then run without
// the checks the verification proved. Not part of the public contract.
//
// verify_function follows every path of the function's code from pc 0 (a worklist
// over the control flow) and computes, for every pc it reaches, the operand stack
// depth above the frame's stack_base before the instruction, a static kind for each
// operand and one for each tracked local, and the function's maximum depth. It
// rejects the function (a Verdict other than verified) at the first of:
// - underflow: an instruction pops (or reads) below the frame's stack_base;
// - merge_depth: two paths reach one pc (a jump target or a fallthrough) with
//   different depths;
// - short_call: a call site has fewer operands than the callee's param_count;
// - scope: a scope_end without an open scope_begin, or two paths reach one pc with
//   different counts of open scopes;
// - unmodeled: a local slot, callee or built-in out of range. Every built-in is
//   modeled: it pops its builtin_operands (vm_internal.hpp) and pushes one result.
// A rejected function runs exactly the checked codes it ran before VM-10, with the
// same faults and panics. A code the verifier never reaches is left as decoded.
//
// Kinds come only from facts the IR fixes, never from a declared type alone:
// - push_int of num int64 is Int64, push_float Float64, push_bool Bool; a comparison
//   and logic_not push Bool (or fault).
// - add, sub, mul, div and rem of two Int64 operands push Int64 and of two Float64
//   operands Float64: any other result would have been a panic or a fault.
// - a local is tracked only when its declared ir::Local::type is Int64, Float64 or
//   Bool and no addr_local names it, so that only bind_local, store_local, move_local,
//   scope_end and ret change it. A tracked local holds the kind its last bind_local or
//   store_local stored when that is its declared kind, else Unknown; parameters and
//   locals not yet stored are Unknown, move_local leaves Unknown, and scope_end leaves
//   Unknown each local a bind_local bound inside the ending scope. load_local and
//   move_local push a tracked local's kind, an untracked local's Unknown.
// - everything else (a call's result, a built-in's, a field, an address) is Unknown.
// Where paths meet, the kinds are the meet: differing kinds become Unknown.
//
// Bound: a pc's facts only lose precision after it is first reached (a kind becomes
// Unknown, a bound scope grows up to the pc's open scope count), so each pc is
// revisited a bounded number of times; the facts take one entry per pc for each
// operand and each tracked local and are dropped once the code is rewritten.
//
// Boundary: the operand stack effect of a call is the callee's param_count operands
// for one result, as enter and ret implement it: the caller's operands below the
// arguments come back unchanged, verified callee or not. That holds because no
// instruction of any frame reaches below its own stack_base: a verified function's
// are proven here, and an unverified function's are checked at run time, a
// value-level built-in's (Machine::value_builtin takes its operands without a test) by
// Machine::step against builtin_operands before it runs, with the underflow fault its
// own pop raises. A ret the verifier proves holds only the result (depth 1) becomes
// kVerifiedRet, whose return leaves the result where it lies (VM-15).
namespace azri::vm_detail {

enum class StaticKind : std::uint8_t { unknown, int64, float64, boolean };

enum class Verdict : std::uint8_t { verified, underflow, merge_depth, short_call, scope, unmodeled };

// What the verifier knows before the instruction at one pc.
struct PcFacts {
    bool reached = false;
    std::uint32_t scopes = 0;               // open scope_begins
    std::vector<StaticKind> operands;       // above stack_base, bottom first; its size is the depth
    std::vector<StaticKind> locals;         // per tracked local (FunctionFacts::tracked)
    std::vector<std::uint32_t> bound_at;    // per tracked local: open scopes at its last
                                            // bind_local on some path, 0 for none
};

struct FunctionFacts {
    Verdict verdict = Verdict::verified;
    std::size_t failed_pc = 0;              // the pc of the rejection
    std::uint32_t max_depth = 0;            // the deepest operand stack of any reached pc
    std::vector<std::int32_t> tracked;      // per local slot: its index in PcFacts::locals, or -1
    std::vector<PcFacts> pcs;               // one per instruction

    bool verified() const { return verdict == Verdict::verified; }
    // The kind of the operand `from_top` places below the top (0 is the top) before
    // `pc`: Unknown when the pc was not reached or the depth is smaller.
    StaticKind operand(std::size_t pc, std::size_t from_top) const;
    // The kind of local `slot` before `pc`: Unknown when untracked or not reached.
    StaticKind local(std::size_t pc, std::uint32_t slot) const;
};

// The facts of `function`, a function of `module` (its call sites name callees there).
FunctionFacts verify_function(const ir::Module& module, const ir::Function& function);

// Turns the codes of a verified function, decoded with fusion and specialized, into
// the codes of a verified function (vm_decode.hpp: Family from stack, and
// kVerifiedStore to kVerifiedBuiltin) at every reached pc, from the facts there. Only for
// a Machine without RunHooks::on_destroy (its stores take the fast path) whose code
// runs in the uncounted loop. Does nothing to an unverified function.
void rewrite_verified(std::vector<Decoded>& code, const FunctionFacts& facts);

}  // namespace azri::vm_detail
