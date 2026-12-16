#include "azri/vm_decode.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "azri/vm.hpp"
#include "azri/vm_internal.hpp"

// The uncounted run loop over the decoded code of VM-5 (the decoder, its fusions and
// the verifier are in vm_verify.cpp; the counted loop, which runs the generic helpers
// only, is in vm.cpp since VM-16 moved it there to keep this file under the size
// limit; value comparison, which the plain and the fused instructions share, is in
// vm_collections.cpp since VM-17, for the same reason): Machine::run<false>, one flat
// switch over the compact opcodes. It keeps its dispatch state in registers and runs the
// operators, store_local, the place operations and the fused instructions through the
// kernels of vm_decode.hpp, Int64 inline per operator (VM-8), which fall back to the
// generic helpers; a verified function's codes run without the checks the verifier
// proved (VM-10), and the VM-17 codes inline as well (the handlers below).
namespace azri::vm_detail {

namespace {

using ir::Num;
using ir::Op;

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

// The handlers of the VM-17 codes (vm_decode.hpp), forced inline into run<false>. Each
// replaces the default case's save, step (two switches and the generic helper) and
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

// The generic fallbacks of the operators below (local_const_op to op_store, never
// inlined) are in vm_frames.cpp since VM-17, which needed their room here.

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
// The place operations (VM-16, vm_decode.hpp): the hot path in place on the operand
// stack once this frame holds the operands; anything else, or a declined kernel, runs
// step on the untouched stack, as the default case does.
#define AZRI_PLACE(OP, HOT, OPERANDS)                                   \
    case code_of(OP):                                                   \
        if (!has_operands(*current, OPERANDS) || !(HOT)) [[unlikely]] { \
            save();                                                     \
            step(*in.source);                                           \
            reload();                                                   \
        }                                                               \
        break;
// kRefFieldAddr, one code per AddressUse (classify_addresses); declined, ip stays and
// the covered deref and addr_field run.
#define AZRI_FIELD_ADDR(USE)                                                    \
    case kRefFieldAddr + static_cast<Code>(AddressUse::USE):                    \
        ip += ref_field_addr<AddressUse::USE>(stack_, locals[in.a], in) ? 2 : 0; \
        break;
// A VM-17 code (vm_decode.hpp) whose operands the verifier counted: the handler HOT; where
// it declines, step on the untouched stack, which raises the plain instruction's panic or
// fault (a built-in declines to value_builtin, AZRI_BUILTIN).
#define AZRI_INLINE(CODE, HOT)     \
    case CODE:                     \
        if (!(HOT)) [[unlikely]] { \
            save();                \
            step(*in.source);      \
            reload();              \
        }                          \
        break;
#define AZRI_BUILTIN(CODE, HOT)       \
    case CODE:                        \
        if (!(HOT)) [[unlikely]] {    \
            value_builtin(*in.source); \
        }                             \
        break;
// The verified addr_field and addr_index of each AddressUse: no operand count, no test of
// in.target (VM-17, the VM-16 waste the manager measured with objdump).
#define AZRI_VERIFIED_ADDR(USE)                                                 \
    AZRI_INLINE(kVerifiedAddrField + static_cast<Code>(AddressUse::USE),        \
                field_use<AddressUse::USE>(stack_.back(), in.a))                \
    AZRI_INLINE(kVerifiedAddrIndex + static_cast<Code>(AddressUse::USE),        \
                index_use<AddressUse::USE>(stack_))

// The uncounted loop (VM-8), after LuaJIT's interpreter. Its dispatch state lives in
// variables the compiler can keep in registers instead of in the Frame: `current`
// (the live frame), `code` (its decoded code), `ip` (the next instruction: the loop
// moves past an instruction before running it, as Frame::pc does) and `locals` (the
// frame's locals, which never move while it is live, see LocalStack). The plain and
// fused operators run under a code per operator (specialize), the Int64 case inline.
// A verified function's code (VM-10) also has the single verified codes of
// vm_decode.hpp: kVerifiedLoad and kVerifiedPushInt push into the room enter_frame
// reserved, the others run store_local, jump_if_false, call, ret and a value-level
// call_builtin without the operand count the verifier proved. The place operations
// and the fused place chains (VM-16) run inline too, their declines through step or
// the covered plain slots; so do the VM-17 codes (scope_begin in any fused code).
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
                case code_of(Op::addr_local):  // measured (VM-16): 15 instructions, one push
                    push_address(stack_, locals + in.a);
                    break;
                AZRI_PLACE(Op::deref, deref_top(stack_.back()), 1)
                AZRI_PLACE(Op::addr_field, field_top(stack_.back(), in), 1)
                AZRI_PLACE(Op::addr_index, index_top(stack_, in), 2)
                AZRI_PLACE(Op::load, load_top(stack_.back()), 1)
                AZRI_PLACE(Op::store, store_top(stack_), 2)
                case kRefFieldLoad:  // declined: ip stays, the covered deref runs next
                    if (ref_field_load(stack_, locals[in.a], in)) [[likely]] {
                        ip += 3;
                    }
                    break;
                case kLocalFieldLoad:  // declined: ip stays, the covered addr_field runs
                    if (local_field_load(stack_, locals[in.a], in)) [[likely]] {
                        ip += 2;
                    }
                    break;
                AZRI_FIELD_ADDR(escape)
                AZRI_FIELD_ADDR(read)
                AZRI_FIELD_ADDR(write)
                // VM-17 (vm_decode.hpp; the handlers above say what each removes).
                case code_of(Op::scope_begin):  // control_op's, which checks nothing
                    current->scopes.push_back(current->live.size());
                    break;
                case kVerifiedBind:
                    bind_unbound(*current, stack_, in.a);
                    break;
                case kVerifiedMove:  // the move leaves unit in the slot, as local_op's
                    stack_.push_unchecked(std::move(locals[in.a]));
                    break;
                case kVerifiedScopeEnd:
                    end_scope(*current);
                    break;
                case kVerifiedStruct:
                    make_struct_top(stack_, in.a);
                    break;
                case kVerifiedVariant:
                    make_variant_top(stack_, in.a);
                    break;
                case kVerifiedTag:  // no payload: the header and the tag, no cell
                    stack_.push_unchecked(make_aggregate_from(in.a, {}));
                    break;
                AZRI_INLINE(kVerifiedBranchTag, branch_on_tag(stack_.back(), in, code, ip))
                AZRI_INLINE(kVerifiedUnwrap, unwrap_top(stack_.back()))
                AZRI_INLINE(kVerifiedDeref, deref_top(stack_.back()))
                AZRI_INLINE(kVerifiedPlaceLoad, load_top(stack_.back()))
                AZRI_INLINE(kVerifiedPlaceStore, store_top(stack_))
                AZRI_VERIFIED_ADDR(escape)
                AZRI_VERIFIED_ADDR(read)
                AZRI_VERIFIED_ADDR(write)
                case kIndexLoad:  // declined: addr_index through step, then the covered load
                    if (index_load(stack_, in)) [[likely]] {
                        ++ip;
                    } else {
                        save();
                        step(*in.source);
                        reload();
                    }
                    break;
                case kVectorLength:
                    length_top<false>(stack_.back());
                    break;
                case kStringLength:
                    length_top<true>(stack_.back());
                    break;
                AZRI_BUILTIN(kVectorPush, push_top(stack_))
                AZRI_BUILTIN(kIntegerText, integer_text_top(stack_.back()))
                case kStringConcat:  // the receiver moves out, as string_builtin's
                    replace_operands(stack_, 2,
                                     concat_text(std::move(stack_.below(1)), stack_.back()));
                    break;
                case kDictionaryHas:
                    replace_operands(stack_, 2, contains_key_of(stack_.last(2)));
                    break;
                case kDictionarySet:
                    replace_operands(stack_, 3, put_entry(*in.source, stack_.last(3)));
                    break;
                case kDictionaryRemove:
                    replace_operands(stack_, 2, remove_key(stack_.last(2)));
                    break;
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
#undef AZRI_PLACE
#undef AZRI_FIELD_ADDR
#undef AZRI_INLINE
#undef AZRI_BUILTIN
#undef AZRI_VERIFIED_ADDR

}  // namespace azri::vm_detail
