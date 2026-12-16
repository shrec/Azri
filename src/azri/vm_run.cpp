#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <utility>

#include "azri/vm.hpp"
#include "azri/vm_decode.hpp"
#include "azri/vm_internal.hpp"

// The uncounted run loop, Machine::run<false> (VM-8), over the decoded code of VM-5: the
// decoder, its fusions and the verifier are in vm_verify.cpp, the counted loop in vm.cpp,
// Machine::execute and the back-edge fusion in vm_decode.cpp, and the operators the
// handlers call (hot_stack to int64_op_store) in vm_internal.hpp. VM-18 moved it here
// from vm_decode.cpp and made its dispatch threaded (below). It keeps its dispatch state
// in registers and runs the operators, store_local, the place operations and the fused
// instructions through the kernels of vm_decode.hpp, Int64 inline per operator (VM-8),
// which fall back to the generic helpers; a verified function's codes run without the
// checks the verifier proved (VM-10), and the VM-17 codes inline as well (the handlers
// below).
namespace azri::vm_detail {

namespace {

using ir::Num;
using ir::Op;

// x CMP y for a fused branch (VM-8): two Int64 inline; anything else through
// fast_compare (VM-6). Forced inline: GCC kept it out of line in the threaded run<false>,
// a call per loop test (VM-18 callgrind: loop 0.870 of HEAD with the call).
template <Op kOp>
[[gnu::always_inline]] inline bool holds(const Value& left, const Value& right) {
    if (is_int64(left) && is_int64(right)) {
        return int64_compare<kOp>(left.integer(), right.integer());
    }
    return fast_compare(kOp, left, right);
}

// The handlers of the VM-17 codes (vm_decode.hpp), forced inline into run<false>. Each
// replaces the cold path's save, step (two switches and the generic helper) and
// reload, about 3x a fast op at 753729a (callgrind and the VM-2 flow counter, bench/vm);
// what each one still costs is a hypothesis until the manager's callgrind measures it.
// None calls a std::vector member: the cell work is the out-of-line kernels of vm.hpp.

// A value passed as an address is read through it (view, inline).
[[gnu::always_inline]] inline const Value& viewed(const Value& value) noexcept {
    const Value* const target = value.target();
    return target != nullptr ? *target : value;
}

// kVerifiedBind: the operand into the local by the raw store, the local onto the live
// list. Safe without local_op's Frame::live search: unbound_binds proved at decode that the
// local is not live here, the verifier counted the operand, and no moved flag is kept (a
// Machine with on_destroy runs no verified code). Removes step and the search loop.
[[gnu::always_inline]] inline void bind_unbound(Frame& current, OperandStack& stack,
                                                std::uint32_t slot) {
    overwrite(current.locals[slot], stack.pop());
    current.live.push_back(slot);
}

// kVerifiedScopeEnd: control_op's scope_end without on_destroy, where destroy is the reset
// of each local bound since the scope began, newest first, as destroy_from runs it. The
// verifier proved the scope open (Verdict::scope). Removes step, destroy_from and a call
// per local.
[[gnu::always_inline]] inline void end_scope(Frame& current) {
    const std::size_t first = current.scopes.back();
    current.scopes.pop_back();
    while (current.live.size() > first) {
        const std::uint32_t slot = current.live.back();
        current.live.pop_back();
        current.locals[slot].reset();
    }
}

// kVerifiedStruct: the fields, which the verifier counted, move into the cell (struct_of)
// and their units are forgotten; the struct goes into the room they left, or with no field
// into the room max_depth reserved. Removes step, aggregate_op and the operand count.
[[gnu::always_inline]] inline void make_struct_top(OperandStack& stack, std::uint32_t count) {
    Value made = struct_of(stack.last(count), count);
    stack.abandon(count);
    stack.push_unchecked(std::move(made));
}

// kVerifiedVariant: the payload, moved out of the top, into its cell (variant_of); the
// variant goes where it lay, a unit now. Removes step, aggregate_op, a pop and a push.
[[gnu::always_inline]] inline void make_variant_top(OperandStack& stack, std::uint32_t tag) {
    Value made = variant_of(tag, std::move(stack.back()));
    overwrite_scalar(stack.back(), std::move(made));
}

// kVerifiedBranchTag: ip at the target of the top's tag (read through an address, not
// popped), from the targets decode put in imm and b; false, nothing changed, where
// aggregate_op faults. Removes step, aggregate_op and the Frame::pc round trip.
[[gnu::always_inline]] inline bool branch_on_tag(const Value& top, const Decoded& in,
                                                 const Decoded* code, const Decoded*& ip) {
    const Value& value = viewed(top);
    if (value.kind() != Value::Kind::aggregate || value.tag() >= in.b) {
        return false;
    }
    const auto* const targets =
        reinterpret_cast<const std::uint32_t*>(static_cast<std::intptr_t>(in.imm));
    ip = code + targets[value.tag()];
    return true;
}

// kVerifiedUnwrap: through an address, the address of the payload by the pinned path (as
// aggregate_op's field_place escape); an owned aggregate's payload over it (unwrap_owned).
// False, nothing changed, where aggregate_op faults. Removes step, aggregate_op, a pop and
// a push.
[[gnu::always_inline]] inline bool unwrap_top(Value& top) {
    if (top.target() != nullptr) {
        return field_use<AddressUse::escape>(top, 0);
    }
    return unwrap_owned(top);
}

// kIndexLoad: [address of v or d, index] -> [copy of v[i] or d[key]] by the read path, as
// addr_index (read) and load leave it, with no address pushed and popped and one dispatch.
// An absent key raises AZ-P0013 at the addr_index's span, as element_place does. False,
// nothing changed, anywhere else (an index out of range, a box, a fault): addr_index then
// runs through step and the covered load follows.
[[gnu::always_inline]] inline bool index_load(OperandStack& stack, const Decoded& in) {
    Value* const container = stack.below(1).target();
    if (container == nullptr) {
        return false;
    }
    if (const Value* const element = element_in<AddressUse::read>(*container, stack.back())) {
        Value copy(*element);
        stack.drop_scalar();  // the Int64 index
        overwrite_scalar(stack.back(), std::move(copy));  // over the address: no cell
        return true;
    }
    if (container->kind() != Value::Kind::dictionary) {
        return false;
    }
    Value copy(dictionary_entry(std::as_const(*container), stack.back(), in.source->span));
    stack.drop(1);  // the key, which may own a cell
    overwrite_scalar(stack.back(), std::move(copy));
    return true;
}

// A value-level built-in's operands go and its result takes their place, as value_builtin
// leaves them: the result made first, then the operands dropped, then the result pushed
// into the room they left.
[[gnu::always_inline]] inline void replace_operands(OperandStack& stack, std::uint32_t count,
                                                    Value result) {
    stack.drop(count);
    stack.push_unchecked(std::move(result));
}

// kVectorLength and kStringLength: the operand's length (read through an address) over
// it, as container_builtin and string_builtin give it. Each built-in code removes
// value_builtin's builtin_operands switch, builtin_in_place's family tests and the
// family's own switch.
template <bool kText>
[[gnu::always_inline]] inline void length_top(Value& top) {
    const Value& value = viewed(top);
    std::size_t length = 0;
    if constexpr (kText) {
        length = value.text().size();
    } else {
        length = value.items().size();
    }
    overwrite(top, make_signed(Num::int64, static_cast<std::int64_t>(length)));
}

// kVectorPush: the item onto the vector the address operand names (push_item), then unit
// over the address. False, nothing changed, unless it names a vector: value_builtin then
// faults as vector_place does.
[[gnu::always_inline]] inline bool push_top(OperandStack& stack) {
    Value* const vector = stack.below(1).target();
    if (vector == nullptr || vector->kind() != Value::Kind::vector) {
        return false;
    }
    push_item(*vector, std::move(stack.back()));
    stack.drop_scalar();  // the moved-out item: unit
    overwrite_scalar(stack.back(), make_unit());  // over the address: no cell
    return true;
}

// kIntegerText: an Int32 or Int64 operand's text over it (integer_text). False, nothing
// changed, for another kind: value_builtin runs conversion_builtin (Float64, Bool, a fault).
[[gnu::always_inline]] inline bool integer_text_top(Value& top) {
    const Value& value = viewed(top);
    if (value.kind() != Value::Kind::int64 && value.kind() != Value::Kind::int32) {
        return false;
    }
    overwrite(top, integer_text(value.integer()));
    return true;
}

// VM-18: threaded dispatch, after LuaJIT's interpreter. Every handler of run<false> ends
// with its own dispatch of the next instruction (AZRI_NEXT: `goto *` through the table
// below, labels as values, a GNU extension GCC and clang both have), so each handler has
// its own indirect jump and the branch predictor learns each one's successors apart.
// Until VM-17 one `switch (in.code)` shared a single jump among every handler (53-99%
// mispredicted in cachegrind's last-target model at VM-8) and tested in.code against the
// case range first: with `*ip++`, 29.7% of loop's instructions, 15.9% of calls' and 16.6%
// of variants' (callgrind total Ir by line, Release, at 4f61f02). What the threaded form
// saves is a hypothesis until the manager's callgrind and wall time measure it.
//
// The table has one entry per Code (kCodeCount, vm_decode.hpp), built once, on the first
// run<false> of the process (a function-local static: thread-safe): every entry the cold
// path, then each Route's code its handler. No entry is checked per instruction; its
// coverage is proven once, at compile time: every Code the decoder gives out is below
// kCodeCount (vm_decode.hpp's static_asserts: code_of of any one-byte ir::Op, every named
// code), so in->code always indexes the table; routes_valid below proves every routed
// code below kCodeCount and routed once; a Route naming a label run<false> lacks does not
// compile, and a handler no Route names is an unused label (-Wunused-label, -Werror). A
// code without a handler of its own (the unspecialized fused codes, the cold
// instructions) runs the cold path, save; step; reload, as the switch's default did.
//
// GCC factors every `goto *` of a function into one shared jump early and copies it back
// into each predecessor late, but only while the block holding the jump stays small
// (--param max-goto-duplication-insns, 8 by default); crossjumping can merge identical
// tails too. AZRI_NEXT is kept to the move of ip, the load of the code, the table load and
// the jump, so the copies should stay. Not checked by the worker, who cannot build: the
// manager's objdump -d of the Release run<false> (more than one `jmp *`, one per hot
// handler of bench/vm/loop.azr) decides, and if GCC merged them, the next step is a flag
// on this file (-fno-crossjumping, -fno-gcse), measured.
struct Route {
    Code code;
    void* label;
};

struct DispatchTable {
    template <std::size_t kCount>
    DispatchTable(const Route (&routes)[kCount], void* cold) noexcept {
        std::fill(std::begin(at), std::end(at), cold);
        for (const Route& route : routes) {
            at[route.code] = route.label;
        }
    }
    void* at[kCodeCount];
};

// Every routed code is below kCodeCount and routed once.
template <std::size_t kCount>
consteval bool routes_valid(const Code (&codes)[kCount]) {
    bool seen[kCodeCount] = {};
    for (const Code code : codes) {
        if (code >= kCodeCount || seen[code]) {
            return false;
        }
        seen[code] = true;
    }
    return true;
}

}  // namespace

// The handlers' shared parts. Each handler is a label (h_...) and ends with AZRI_NEXT: the
// next instruction becomes `in`, ip moves past it (as Frame::pc does) and the handler's
// own indirect jump goes to its handler. AZRI_COLD is the cold path, the switch's default
// until VM-18: the plain instruction through step, the Frame current before it, the
// loop's state reloaded after it.
#define AZRI_NEXT()                \
    do {                           \
        in = ip++;                 \
        goto* kTable.at[in->code]; \
    } while (false)
#define AZRI_COLD()    \
    save();            \
    step(*in->source); \
    reload()

// The per-operator codes (VM-8, VM-10). A list macro expands M(X, OP) once per operator:
// X is the route macro where M lists the codes' Routes (AZRI_ROUTES), `body` where M
// defines the handlers, over the loop's own variables (current, code, ip, in, locals and
// fast_store). The checked codes (an unverified function's) count their operands and
// test fast_store; the verified ones (rewrite_verified) run what the verifier proved
// without re-checking it, and a Machine with on_destroy never runs them.
#define AZRI_ARITHMETIC(M, X) M(X, add) M(X, sub) M(X, mul) M(X, div) M(X, rem)
#define AZRI_COMPARISONS(M, X) M(X, eq) M(X, ne) M(X, lt) M(X, le) M(X, gt) M(X, ge)
#define AZRI_CONST_OPERATORS(M, X) \
    M(X, add) M(X, sub) M(X, mul) M(X, rem) AZRI_COMPARISONS(M, X)
#define AZRI_USES(M, X) M(X, escape) M(X, read) M(X, write)
#define AZRI_STACK(X, OP)                    \
    h_stack_checked_##OP:                    \
    hot_stack<Op::OP, true>(*current, *in);  \
    AZRI_NEXT();                             \
    h_stack_##OP:                            \
    hot_stack<Op::OP, false>(*current, *in); \
    AZRI_NEXT();                             \
    h_stack_int64_##OP:                      \
    int64_stack<Op::OP>(*current, *in);      \
    AZRI_NEXT();
#define AZRI_STACK_ROUTES(X, OP)                     \
    X(h_stack_checked_##OP, code_of(Op::OP))         \
    X(h_stack_##OP, family_code(Family::stack, Op::OP)) \
    X(h_stack_int64_##OP, family_code(Family::stack_int64, Op::OP))
#define AZRI_CONST_OP(X, OP)                    \
    h_const_op_##OP:                            \
    hot_const_op<Op::OP>(locals[in->a], *in);   \
    ip += 2;                                    \
    AZRI_NEXT();                                \
    h_const_op_int64_##OP:                      \
    int64_const_op<Op::OP>(locals[in->a], *in); \
    ip += 2;                                    \
    AZRI_NEXT();
#define AZRI_CONST_OP_ROUTES(X, OP)                           \
    X(h_const_op_##OP, family_code(Family::const_op, Op::OP)) \
    X(h_const_op_int64_##OP, family_code(Family::const_op_int64, Op::OP))
// A compare-and-branch head continues past its four slots (ip + 3) when the compare holds,
// else at its exit (target). Its back-edge copy (VM-18, fuse_back_edges in vm_decode.cpp),
// in a jump's slot, continues at the loop body the head would (imm for two locals, b for
// a constant) when it holds, else at the head's exit: the loop's test runs without the
// jump's dispatch.
#define AZRI_BRANCHES(X, OP)                                                                \
    h_locals_branch_##OP:                                                                   \
    ip = holds<Op::OP>(locals[in->a], locals[in->b]) ? ip + 3 : code + in->target;          \
    AZRI_NEXT();                                                                            \
    h_const_branch_##OP:                                                                    \
    ip = holds<Op::OP>(locals[in->a], constant(*in)) ? ip + 3 : code + in->target;          \
    AZRI_NEXT();                                                                            \
    h_locals_branch_int64_##OP:                                                             \
    ip = int64_compare<Op::OP>(proven_int64(locals[in->a]), proven_int64(locals[in->b]))    \
             ? ip + 3                                                                       \
             : code + in->target;                                                           \
    AZRI_NEXT();                                                                            \
    h_const_branch_int64_##OP:                                                              \
    ip = int64_compare<Op::OP>(proven_int64(locals[in->a]), in->imm) ? ip + 3               \
                                                                     : code + in->target;   \
    AZRI_NEXT();                                                                            \
    h_back_locals_##OP:                                                                     \
    ip = code + (holds<Op::OP>(locals[in->a], locals[in->b]) ? in->imm : in->target);       \
    AZRI_NEXT();                                                                            \
    h_back_const_##OP:                                                                      \
    ip = code + (holds<Op::OP>(locals[in->a], constant(*in)) ? in->b : in->target);         \
    AZRI_NEXT();                                                                            \
    h_back_locals_int64_##OP:                                                               \
    ip = code + (int64_compare<Op::OP>(proven_int64(locals[in->a]),                         \
                                       proven_int64(locals[in->b]))                         \
                     ? in->imm                                                              \
                     : in->target);                                                         \
    AZRI_NEXT();                                                                            \
    h_back_const_int64_##OP:                                                                \
    ip = code + (int64_compare<Op::OP>(proven_int64(locals[in->a]), in->imm) ? in->b        \
                                                                             : in->target); \
    AZRI_NEXT();
#define AZRI_BRANCH_ROUTES(X, OP)                                                      \
    X(h_locals_branch_##OP, family_code(Family::locals_branch, Op::OP))                \
    X(h_const_branch_##OP, family_code(Family::const_branch, Op::OP))                  \
    X(h_locals_branch_int64_##OP, family_code(Family::locals_branch_int64, Op::OP))    \
    X(h_const_branch_int64_##OP, family_code(Family::const_branch_int64, Op::OP))      \
    X(h_back_locals_##OP, family_code(Family::back_locals_branch, Op::OP))             \
    X(h_back_const_##OP, family_code(Family::back_const_branch, Op::OP))               \
    X(h_back_locals_int64_##OP, family_code(Family::back_locals_branch_int64, Op::OP)) \
    X(h_back_const_int64_##OP, family_code(Family::back_const_branch_int64, Op::OP))
#define AZRI_STORES(X, OP)                                                                 \
    h_const_store_##OP:                                                                    \
    hot_store<Op::OP>(*current, locals, *in, locals[in->a], constant(*in), fast_store);    \
    ip += 3;                                                                               \
    AZRI_NEXT();                                                                           \
    h_const_store_fast_##OP:                                                               \
    hot_store<Op::OP>(*current, locals, *in, locals[in->a], constant(*in), true);          \
    ip += 3;                                                                               \
    AZRI_NEXT();                                                                           \
    h_const_store_int64_##OP:                                                              \
    int64_store<Op::OP, true>(*current, locals, *in);                                      \
    ip += 3;                                                                               \
    AZRI_NEXT();                                                                           \
    h_locals_store_##OP:                                                                   \
    hot_store<Op::OP>(*current, locals, *in, locals[in->a], locals[in->b], fast_store);    \
    ip += 3;                                                                               \
    AZRI_NEXT();                                                                           \
    h_locals_store_fast_##OP:                                                              \
    hot_store<Op::OP>(*current, locals, *in, locals[in->a], locals[in->b], true);          \
    ip += 3;                                                                               \
    AZRI_NEXT();                                                                           \
    h_locals_store_int64_##OP:                                                             \
    int64_store<Op::OP, false>(*current, locals, *in);                                     \
    ip += 3;                                                                               \
    AZRI_NEXT();                                                                           \
    h_op_store_##OP:                                                                       \
    hot_op_store<Op::OP, true>(*current, locals, *in, fast_store);                         \
    ++ip;                                                                                  \
    AZRI_NEXT();                                                                           \
    h_op_store_fast_##OP:                                                                  \
    hot_op_store<Op::OP, false>(*current, locals, *in, true);                              \
    ++ip;                                                                                  \
    AZRI_NEXT();                                                                           \
    h_op_store_int64_##OP:                                                                 \
    int64_op_store<Op::OP>(*current, locals, *in);                                         \
    ++ip;                                                                                  \
    AZRI_NEXT();
#define AZRI_STORE_ROUTES(X, OP)                                                     \
    X(h_const_store_##OP, family_code(Family::const_store, Op::OP))                  \
    X(h_const_store_fast_##OP, family_code(Family::const_store_fast, Op::OP))        \
    X(h_const_store_int64_##OP, family_code(Family::const_store_int64, Op::OP))      \
    X(h_locals_store_##OP, family_code(Family::locals_store, Op::OP))                \
    X(h_locals_store_fast_##OP, family_code(Family::locals_store_fast, Op::OP))      \
    X(h_locals_store_int64_##OP, family_code(Family::locals_store_int64, Op::OP))    \
    X(h_op_store_##OP, family_code(Family::op_store, Op::OP))                        \
    X(h_op_store_fast_##OP, family_code(Family::op_store_fast, Op::OP))              \
    X(h_op_store_int64_##OP, family_code(Family::op_store_int64, Op::OP))
// The place operations (VM-16, vm_decode.hpp): the hot path in place on the operand
// stack once this frame holds the operands; anything else, or a declined kernel, runs
// the cold path on the untouched stack.
#define AZRI_PLACE(LABEL, HOT, OPERANDS)                            \
    LABEL:                                                          \
    if (!has_operands(*current, OPERANDS) || !(HOT)) [[unlikely]] { \
        AZRI_COLD();                                                \
    }                                                               \
    AZRI_NEXT();
// kRefFieldAddr, one code per AddressUse (classify_addresses); declined, ip stays and
// the covered deref and addr_field run.
#define AZRI_FIELD_ADDR(X, USE)                                                 \
    h_field_addr_##USE:                                                         \
    ip += ref_field_addr<AddressUse::USE>(stack_, locals[in->a], *in) ? 2 : 0;  \
    AZRI_NEXT();
#define AZRI_FIELD_ADDR_ROUTES(X, USE) \
    X(h_field_addr_##USE, kRefFieldAddr + static_cast<Code>(AddressUse::USE))
// A VM-17 code (vm_decode.hpp) whose operands the verifier counted: the handler HOT; where
// it declines, the cold path on the untouched stack, which raises the plain instruction's
// panic or fault (a built-in declines to value_builtin, AZRI_BUILTIN).
#define AZRI_INLINE(LABEL, HOT)    \
    LABEL:                         \
    if (!(HOT)) [[unlikely]] {     \
        AZRI_COLD();               \
    }                              \
    AZRI_NEXT();
#define AZRI_BUILTIN(LABEL, HOT)   \
    LABEL:                         \
    if (!(HOT)) [[unlikely]] {     \
        value_builtin(*in->source); \
    }                              \
    AZRI_NEXT();
// The verified addr_field and addr_index of each AddressUse: no operand count, no test of
// in.target (VM-17, the VM-16 waste the manager measured with objdump).
#define AZRI_VERIFIED_ADDR(X, USE)                                                  \
    AZRI_INLINE(h_verified_field_##USE, field_use<AddressUse::USE>(stack_.back(), in->a)) \
    AZRI_INLINE(h_verified_index_##USE, index_use<AddressUse::USE>(stack_))
#define AZRI_VERIFIED_ADDR_ROUTES(X, USE)                                                 \
    X(h_verified_field_##USE, kVerifiedAddrField + static_cast<Code>(AddressUse::USE)) \
    X(h_verified_index_##USE, kVerifiedAddrIndex + static_cast<Code>(AddressUse::USE))

// Every handler of run<false> and the codes it runs: X(label, code), once per code (the
// bitwise operators share one handler). Expanded twice: into the Routes the table is built
// from and into the codes routes_valid checks.
#define AZRI_ROUTES(X)                                                                       \
    X(h_push_unit, code_of(Op::push_unit)) X(h_push_bool, code_of(Op::push_bool))            \
    X(h_push_int, code_of(Op::push_int)) X(h_verified_push_int, kVerifiedPushInt)            \
    X(h_push_wide, kPushWide) X(h_load_local, code_of(Op::load_local))                       \
    X(h_verified_load, kVerifiedLoad) X(h_store_local, code_of(Op::store_local))             \
    X(h_verified_store, kVerifiedStore) X(h_pop, code_of(Op::pop))                           \
    X(h_bitwise, code_of(Op::bit_and)) X(h_bitwise, code_of(Op::bit_or))                     \
    X(h_bitwise, code_of(Op::bit_xor)) X(h_bitwise, code_of(Op::shl))                        \
    X(h_bitwise, code_of(Op::shr)) X(h_jump, code_of(Op::jump))                              \
    X(h_jump_if_false, code_of(Op::jump_if_false)) X(h_verified_branch, kVerifiedBranch)     \
    X(h_verified_branch_bool, kVerifiedBranchBool) X(h_call, code_of(Op::call))              \
    X(h_verified_call, kVerifiedCall) X(h_ret, code_of(Op::ret))                             \
    X(h_verified_ret, kVerifiedRet) X(h_verified_builtin, kVerifiedBuiltin)                  \
    X(h_expect, code_of(Op::expect)) X(h_addr_local, code_of(Op::addr_local))                \
    X(h_deref, code_of(Op::deref)) X(h_addr_field, code_of(Op::addr_field))                  \
    X(h_addr_index, code_of(Op::addr_index)) X(h_load, code_of(Op::load))                    \
    X(h_store, code_of(Op::store)) X(h_ref_field_load, kRefFieldLoad)                        \
    X(h_local_field_load, kLocalFieldLoad) X(h_scope_begin, code_of(Op::scope_begin))        \
    X(h_verified_bind, kVerifiedBind) X(h_verified_move, kVerifiedMove)                      \
    X(h_verified_scope_end, kVerifiedScopeEnd) X(h_verified_struct, kVerifiedStruct)         \
    X(h_verified_variant, kVerifiedVariant) X(h_verified_tag, kVerifiedTag)                  \
    X(h_verified_branch_tag, kVerifiedBranchTag) X(h_verified_unwrap, kVerifiedUnwrap)       \
    X(h_verified_deref, kVerifiedDeref) X(h_verified_place_load, kVerifiedPlaceLoad)         \
    X(h_verified_place_store, kVerifiedPlaceStore) X(h_index_load, kIndexLoad)               \
    X(h_vector_length, kVectorLength) X(h_string_length, kStringLength)                      \
    X(h_vector_push, kVectorPush) X(h_integer_text, kIntegerText)                            \
    X(h_string_concat, kStringConcat) X(h_dictionary_has, kDictionaryHas)                    \
    X(h_dictionary_set, kDictionarySet) X(h_dictionary_remove, kDictionaryRemove)            \
    X(h_trap, kTrap)                                                                         \
    AZRI_ARITHMETIC(AZRI_STACK_ROUTES, X) AZRI_COMPARISONS(AZRI_STACK_ROUTES, X)             \
    AZRI_CONST_OPERATORS(AZRI_CONST_OP_ROUTES, X) AZRI_COMPARISONS(AZRI_BRANCH_ROUTES, X)    \
    AZRI_ARITHMETIC(AZRI_STORE_ROUTES, X) AZRI_USES(AZRI_FIELD_ADDR_ROUTES, X)               \
    AZRI_USES(AZRI_VERIFIED_ADDR_ROUTES, X)
#define AZRI_ROUTE(LABEL, CODE) Route{static_cast<Code>(CODE), &&LABEL},
#define AZRI_ROUTED_CODE(LABEL, CODE) static_cast<Code>(CODE),

namespace {

constexpr Code kRoutedCodes[] = {AZRI_ROUTES(AZRI_ROUTED_CODE)};
static_assert(routes_valid(kRoutedCodes), "every routed code is a table index, routed once");

}  // namespace

// The uncounted loop (VM-8), after LuaJIT's interpreter. Its dispatch state lives in
// variables the compiler can keep in registers instead of in the Frame: `current`
// (the live frame), `code` (its decoded code), `ip` (the next instruction: the loop
// moves past an instruction before running it, as Frame::pc does), `in` (the running
// one) and `locals` (the frame's locals, which never move while it is live, see
// LocalStack). The plain and fused operators run under a code per operator
// (specialize), the Int64 case inline. A verified function's code (VM-10) also has the
// single verified codes of vm_decode.hpp: kVerifiedLoad and kVerifiedPushInt push into
// the room enter_frame reserved, the others run store_local, jump_if_false, call, ret
// and a value-level call_builtin without the operand count the verifier proved. The
// place operations and the fused place chains (VM-16) run inline too, their declines
// through step or the covered plain slots; so do the VM-17 codes (scope_begin in any
// fused code) and the back-edge copies of VM-18.
//
// What it calls is explicit (VM-15): the operand stack's members, Value's copy, move
// and destructor, call_verified, enter_frame, leave_verified, value_builtin and the
// place kernels and VM-17 handlers are forced inline; its other calls go to the cold
// paths (fault, panic_at, growth, decode_first, the on_destroy path), the cell work
// (copy_cell, release_cell, unshare_cell and the VM-17 kernels of vm.hpp), the generic
// fallbacks (all [[gnu::noinline]]), step, builtin_in_place, dictionary_entry and the
// checked call and ret. No handler calls a std::vector member (the place kernels read
// only the inline size and data).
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
//
// Labels as values and `goto *` are GNU extensions, which -Wpedantic reports (clang:
// -Wgnu-label-as-value): the diagnostic is off for this function alone, not globally.
// No handler declares a variable at the try block's level (clang refuses an indirect
// jump that would leave the scope of one with a destructor); each one's work is in the
// forced-inline functions above.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#if defined(__clang__)
#pragma clang diagnostic ignored "-Wgnu-label-as-value"
#endif
template <>
void Machine::run<false>() {
    Frame* current = nullptr;
    const Decoded* code = nullptr;
    const Decoded* ip = nullptr;
    const Decoded* in = nullptr;
    Value* locals = nullptr;
    const bool fast_store = fast_store_;
    const auto reload = [&] {
        current = top_;
        code = current->code();
        ip = code + current->pc;
        locals = current->locals;
    };
    const auto save = [&] { current->pc = static_cast<std::size_t>(ip - code); };
    static const Route kRoutes[] = {AZRI_ROUTES(AZRI_ROUTE)};
    static const DispatchTable kTable(kRoutes, &&h_cold);
    reload();
    try {
        AZRI_NEXT();
    h_push_unit:
        stack_.push(make_unit());
        AZRI_NEXT();
    h_push_bool:
        stack_.push(make_bool(in->imm != 0));
        AZRI_NEXT();
    h_push_int:
        stack_.push(constant(*in));
        AZRI_NEXT();
    h_verified_push_int:
        stack_.push_unchecked(constant(*in));
        AZRI_NEXT();
    h_push_wide:  // an Int256 or UInt256 constant, or a String literal: one more reference
        stack_.push(wide_constant(*in));
        AZRI_NEXT();
    h_load_local:
        stack_.push(locals[in->a]);  // one copy, no temporary
        AZRI_NEXT();
    h_verified_load:
        stack_.push_unchecked(locals[in->a]);  // one copy, no temporary
        AZRI_NEXT();
    h_store_local:
        if (fast_store) {
            assign_local(*current, in->a);
        } else {
            store_local(*current, in->a);
        }
        AZRI_NEXT();
    h_verified_store:  // assign_local without the operand count
        overwrite(locals[in->a], stack_.pop());
        AZRI_NEXT();
    h_pop:
        pop();
        AZRI_NEXT();
    h_bitwise:
        binary(*in->source);
        AZRI_NEXT();
    h_jump:
        ip = code + in->a;
        AZRI_NEXT();
    h_jump_if_false:
        if (!truth(pop())) {
            ip = code + in->a;
        }
        AZRI_NEXT();
    h_verified_branch:
        if (!truth(take())) {
            ip = code + in->a;
        }
        AZRI_NEXT();
    h_verified_branch_bool:
        if (!take_flag()) {
            ip = code + in->a;
        }
        AZRI_NEXT();
    h_call:
        save();
        call(*in->source);
        reload();
        AZRI_NEXT();
    h_verified_call:
        save();
        call_verified(*in);
        reload();
        AZRI_NEXT();
    h_ret:
        ret();
        if (depth_ == 0) {
            return;
        }
        reload();
        AZRI_NEXT();
    h_verified_ret:  // the result is the only operand: it stays in place
        leave_verified();
        if (depth_ == 0) {
            return;
        }
        reload();
        AZRI_NEXT();
    h_verified_builtin:  // a value-level built-in: no frame changes
        value_builtin(*in->source);
        AZRI_NEXT();
    h_expect:
        save();
        step(*in->source);
        if (failed_expect_) {
            return;
        }
        reload();
        AZRI_NEXT();
        AZRI_ARITHMETIC(AZRI_STACK, body)
        AZRI_COMPARISONS(AZRI_STACK, body)
        AZRI_CONST_OPERATORS(AZRI_CONST_OP, body)
        AZRI_COMPARISONS(AZRI_BRANCHES, body)
        AZRI_ARITHMETIC(AZRI_STORES, body)
    h_addr_local:  // measured (VM-16): 15 instructions, one push
        push_address(stack_, locals + in->a);
        AZRI_NEXT();
        AZRI_PLACE(h_deref, deref_top(stack_.back()), 1)
        AZRI_PLACE(h_addr_field, field_top(stack_.back(), *in), 1)
        AZRI_PLACE(h_addr_index, index_top(stack_, *in), 2)
        AZRI_PLACE(h_load, load_top(stack_.back()), 1)
        AZRI_PLACE(h_store, store_top(stack_), 2)
    h_ref_field_load:  // declined: ip stays, the covered deref runs next
        if (ref_field_load(stack_, locals[in->a], *in)) [[likely]] {
            ip += 3;
        }
        AZRI_NEXT();
    h_local_field_load:  // declined: ip stays, the covered addr_field runs
        if (local_field_load(stack_, locals[in->a], *in)) [[likely]] {
            ip += 2;
        }
        AZRI_NEXT();
        AZRI_USES(AZRI_FIELD_ADDR, body)
        // VM-17 (vm_decode.hpp; the handlers above say what each removes).
    h_scope_begin:  // control_op's, which checks nothing
        current->scopes.push_back(current->live.size());
        AZRI_NEXT();
    h_verified_bind:
        bind_unbound(*current, stack_, in->a);
        AZRI_NEXT();
    h_verified_move:  // the move leaves unit in the slot, as local_op's
        stack_.push_unchecked(std::move(locals[in->a]));
        AZRI_NEXT();
    h_verified_scope_end:
        end_scope(*current);
        AZRI_NEXT();
    h_verified_struct:
        make_struct_top(stack_, in->a);
        AZRI_NEXT();
    h_verified_variant:
        make_variant_top(stack_, in->a);
        AZRI_NEXT();
    h_verified_tag:  // no payload: the header and the tag, no cell
        stack_.push_unchecked(make_aggregate_from(in->a, {}));
        AZRI_NEXT();
        AZRI_INLINE(h_verified_branch_tag, branch_on_tag(stack_.back(), *in, code, ip))
        AZRI_INLINE(h_verified_unwrap, unwrap_top(stack_.back()))
        AZRI_INLINE(h_verified_deref, deref_top(stack_.back()))
        AZRI_INLINE(h_verified_place_load, load_top(stack_.back()))
        AZRI_INLINE(h_verified_place_store, store_top(stack_))
        AZRI_USES(AZRI_VERIFIED_ADDR, body)
    h_index_load:  // declined: addr_index through the cold path, then the covered load
        if (index_load(stack_, *in)) [[likely]] {
            ++ip;
        } else {
            AZRI_COLD();
        }
        AZRI_NEXT();
    h_vector_length:
        length_top<false>(stack_.back());
        AZRI_NEXT();
    h_string_length:
        length_top<true>(stack_.back());
        AZRI_NEXT();
        AZRI_BUILTIN(h_vector_push, push_top(stack_))
        AZRI_BUILTIN(h_integer_text, integer_text_top(stack_.back()))
    h_string_concat:  // the receiver moves out, as string_builtin's
        replace_operands(stack_, 2, concat_text(std::move(stack_.below(1)), stack_.back()));
        AZRI_NEXT();
    h_dictionary_has:
        replace_operands(stack_, 2, contains_key_of(stack_.last(2)));
        AZRI_NEXT();
    h_dictionary_set:
        replace_operands(stack_, 3, put_entry(*in->source, stack_.last(3)));
        AZRI_NEXT();
    h_dictionary_remove:
        replace_operands(stack_, 2, remove_key(stack_.last(2)));
        AZRI_NEXT();
    h_trap:
        ran_past(*current);  // never returns
    h_cold:
        AZRI_COLD();
        AZRI_NEXT();
    } catch (...) {
        save();
        throw;
    }
}
#pragma GCC diagnostic pop

#undef AZRI_NEXT
#undef AZRI_COLD
#undef AZRI_ARITHMETIC
#undef AZRI_COMPARISONS
#undef AZRI_CONST_OPERATORS
#undef AZRI_USES
#undef AZRI_STACK
#undef AZRI_STACK_ROUTES
#undef AZRI_CONST_OP
#undef AZRI_CONST_OP_ROUTES
#undef AZRI_BRANCHES
#undef AZRI_BRANCH_ROUTES
#undef AZRI_STORES
#undef AZRI_STORE_ROUTES
#undef AZRI_PLACE
#undef AZRI_FIELD_ADDR
#undef AZRI_FIELD_ADDR_ROUTES
#undef AZRI_INLINE
#undef AZRI_BUILTIN
#undef AZRI_VERIFIED_ADDR
#undef AZRI_VERIFIED_ADDR_ROUTES
#undef AZRI_ROUTES
#undef AZRI_ROUTE
#undef AZRI_ROUTED_CODE

}  // namespace azri::vm_detail
