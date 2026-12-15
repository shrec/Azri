#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <ostream>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "azri/diag.hpp"
#include "azri/ir.hpp"
#include "azri/source.hpp"
#include "azri/vm.hpp"
#include "azri/vm_decode.hpp"
#include "azri/vm_value.hpp"

// The Machine, its frames and the helpers its two halves share: vm.cpp holds the
// ir-level semantics (cold instructions, calls, returns, destruction, the panic
// report), vm_decode.cpp the decoder and the run loop over the decoded code. Not
// part of the public contract.
namespace azri::vm_detail {

// The runtime moved flags of a frame's locals (§6.5), one bit per local: locals 0-63
// in one inline word, so enter clears the flags of a frame with at most 64 locals with
// one store, and the rest in 64-bit words that only a frame with more locals sizes.
// Every reader and writer of a moved flag goes through test and set.
class MovedBits {
public:
    // `count` flags, all false; the words past the first keep their capacity.
    void reset(std::size_t count) {
        low_ = 0;
        if (count > kBits) {
            high_.assign((count - 1) / kBits, std::uint64_t{0});
        }
    }
    bool test(std::uint32_t slot) const {
        return ((word(slot) >> (slot % kBits)) & 1U) != 0;
    }
    void set(std::uint32_t slot, bool value) {
        const std::uint64_t bit = std::uint64_t{1} << (slot % kBits);
        std::uint64_t& bits = word(slot);
        bits = value ? (bits | bit) : (bits & ~bit);
    }

private:
    static constexpr std::size_t kBits = 64;

    // `slot` is below the count of the last reset, so high_ was sized for it.
    const std::uint64_t& word(std::uint32_t slot) const {
        return slot < kBits ? low_ : high_[slot / kBits - 1];
    }
    std::uint64_t& word(std::uint32_t slot) {
        return slot < kBits ? low_ : high_[slot / kBits - 1];
    }

    std::uint64_t low_ = 0;             // locals 0-63
    std::vector<std::uint64_t> high_;   // locals 64 and up
};

// The live locals of a frame (bound, not yet destroyed) in binding order, the
// parameters first: a view of the frame's own live entries in the LocalStack, one
// per local. bind_local faults on a local that is already live and store_local adds
// none, so the list never holds more entries than the frame has locals.
class LiveList {
public:
    void reset(std::uint32_t* entries) {
        entries_ = entries;
        size_ = 0;
    }
    const std::uint32_t* begin() const { return entries_; }
    const std::uint32_t* end() const { return entries_ + size_; }
    std::size_t size() const { return size_; }
    std::uint32_t back() const { return entries_[size_ - 1]; }
    void push_back(std::uint32_t slot) { entries_[size_++] = slot; }
    void pop_back() { --size_; }

private:
    std::uint32_t* entries_ = nullptr;
    std::size_t size_ = 0;
};

// The slots of the live frames' locals (VM-7): one stack over chunks. enter takes a
// frame's function.locals.size() contiguous slots on top and ret gives them back, so
// a warm call moves an index instead of sizing a vector. A slot is a Value and a
// live-list entry, at the same index of a chunk.
//
// Why an address stays valid: addr_local points into a chunk; a chunk is never moved,
// shrunk or freed while a frame holds a slot of it (chunks_ owns each one through a
// pointer), and only the frame's own ret gives its slots back. So the address holds
// for as long as its frame is live, however much later calls grow the stack.
//
// Every slot that no live frame holds is unit (give resets the ones it gets back), so
// take fills nothing. A frame that does not fit the rest of the current chunk starts
// at the next one, made (or remade larger) only while no frame holds a slot of it; its
// Mark returns the stack to the earlier chunk. Bound: the chunks are kept for the run
// and hold the slots of the deepest call stack it reached (at most kMaxFrames frames)
// plus the unused tail of each chunk.
class LocalStack {
public:
    struct Region {
        Value* locals;
        std::uint32_t* live;
    };
    // Where the stack stood before a take: give returns it there.
    struct Mark {
        std::size_t next = 0;  // chunks in use
        std::size_t used = 0;  // slots in use in the last of them
    };

    // `count` contiguous slots, every Value unit.
    Region take(std::size_t count, Mark& before) {
        before = Mark{next_, used_};
        if (size_ - used_ < count) [[unlikely]] {
            open(count);
        }
        const Region region{values_ + used_, live_ + used_};
        used_ += count;
        return region;
    }

    // Destroys the `count` values from `locals` (each slot is unit again) and returns
    // the stack to `before`, the Mark of the take that gave them.
    void give(Value* locals, std::size_t count, const Mark& before) {
        for (std::size_t slot = 0; slot < count; ++slot) {
            locals[slot] = Value{};
        }
        if (before.next != next_) [[unlikely]] {
            use(before.next);
        }
        used_ = before.used;
    }

private:
    // Hypothesis, not measured: 1024 slots (16 KiB of Values) make a chunk change rare
    // for the bench/vm programs and cost one allocation for a shallow run.
    static constexpr std::size_t kChunkSlots = 1024;

    struct Chunk {
        std::unique_ptr<Value[]> values;
        std::unique_ptr<std::uint32_t[]> live;
        std::size_t size = 0;
    };

    void open(std::size_t count);  // vm.cpp
    void use(std::size_t next);    // vm.cpp

    std::vector<Chunk> chunks_;
    Value* values_ = nullptr;        // the last chunk in use, or null when none is
    std::uint32_t* live_ = nullptr;
    std::size_t size_ = 0;
    std::size_t used_ = 0;
    std::size_t next_ = 0;           // chunks in use: the last is chunks_[next_ - 1]
};

// A frame's layout: function, decoded code and pc; locals, the frame's
// function->locals.size() slots of the Machine's LocalStack (taken in enter, given
// back in ret), with their moved flags and live list; the open scopes, the operand
// stack height at entry and the call site.
struct Frame {
    const ir::Function* function = nullptr;
    const Decoded* code = nullptr;  // the decoded function: one slot per pc, then the trap
    std::size_t pc = 0;
    Value* locals = nullptr;           // never moves while the frame is live (LocalStack)
    MovedBits moved;                   // runtime moved flags (§6.5)
    LiveList live;                     // bound locals in binding order
    std::vector<std::size_t> scopes;   // live.size() at each open scope_begin
    std::size_t stack_base = 0;        // operand stack height at entry
    LocalStack::Mark mark{};           // the LocalStack before enter took locals
    Span call_span{};                  // the call site in the caller
};

inline bool truth(const Value& value) {
    if (value.kind() != Value::Kind::boolean) {
        fault("Bool operand expected");
    }
    return value.flag();
}

// The kernels of the uncounted loop (vm_decode.cpp), after LuaJIT's interpreter: the
// operands' kinds are tested inline and the common case is computed in place, without
// the generic helper. A kernel never raises a panic: where settle would raise one, or
// where an operand is of another kind, it declines, and the caller runs the generic
// helper on the untouched operands, which raises the same panic (AZ code and the
// operator's span) or faults, exactly as before. An Int32 operand lies in the Int32
// range, as signed_exact and multiply_fits assume too.

// The raw store (VM-8): `value` into `slot`. When the old value owns no cell (unit, a
// Bool or a number) its destructor would do nothing, so `value` is built in its place,
// header, tag and payload (16 bytes), without the generic assignment's construct, swap
// and destruct. Otherwise it is assigned as before, which releases the old cell.
inline void overwrite(Value& slot, Value&& value) noexcept {
    if (slot.kind() <= Value::Kind::float64) [[likely]] {
        ::new (static_cast<void*>(&slot)) Value(std::move(value));
    } else {
        slot = std::move(value);
    }
}

inline bool is_int64(const Value& value) noexcept {
    return value.kind() == Value::Kind::int64;
}

// The Int64 kernels (VM-8): both operands Int64, the operator a template argument, so
// each compiles to the bare operation. int64_arith declines (false, nothing written)
// exactly where signed_fast declines: on overflow, a zero divisor, MIN / -1 and
// MIN % -1; div and rem compute a / b and a % b behind the same guards.
template <ir::Op kOp>
bool int64_arith(std::int64_t a, std::int64_t b, std::int64_t& result) noexcept {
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
bool int64_compare(std::int64_t a, std::int64_t b) noexcept {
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

class Machine {
public:
    // fuse_: fused decoding only when nothing counts ir instructions (VM-5).
    // fast_store_: store_local's fast path only when nothing observes destruction.
    Machine(const ir::Module& module, std::span<const std::string_view> args,
            std::ostream& out, std::ostream& err, const RunHooks& hooks)
        : module_(module),
          args_(args),
          out_(out),
          err_(err),
          hooks_(hooks),
          fuse_(hooks.step_limit == 0 && hooks.flow == nullptr),
          fast_store_(!hooks.on_destroy),
          decoded_(module.functions.size()),
          code_(module.functions.size(), nullptr) {}

    // Runs a function without parameters until it returns or an expect fails.
    // In vm_decode.cpp.
    Value execute(std::uint32_t function);

    const std::optional<Span>& failed_expect() const { return failed_expect_; }

    // Reference §6.3: flush stdout, then one report on stderr.
    Diagnostic report(const Panic& panic);

private:
    // The run loops (vm_decode.cpp), the two explicit specializations declared after
    // the class: run<true> checks the step limit and records RunHooks::flow before
    // each instruction and runs the generic helpers; run<false> tests neither, keeps
    // its dispatch state in locals and runs the kernels below (VM-6, VM-8).
    template <bool kCounted>
    void run();
    void count(const Frame& current);
    // run<false>'s operators, one instantiation per operator (VM-8, vm_decode.cpp):
    // two Int64 operands inline, anything else through the VM-6 helpers after them.
    template <ir::Op kOp>
    [[gnu::always_inline]] inline void hot_stack(const Frame& current, const Decoded& in);
    template <ir::Op kOp>
    [[gnu::always_inline]] inline void hot_const_op(const Value& left, const Decoded& in);
    template <ir::Op kOp>
    [[gnu::always_inline]] inline void hot_store(Frame& current, Value* locals,
                                                 const Decoded& in, const Value& left,
                                                 const Value& right, bool fast_store);
    template <ir::Op kOp>
    [[gnu::always_inline]] inline void hot_op_store(Frame& current, Value* locals,
                                                    const Decoded& in, bool fast_store);
    void local_const_op(const Value& left, const Decoded& in);
    void arith_in_place(const Frame& current, const Decoded& in);
    void compare_in_place(const Frame& current, ir::Op op);
    void assign_local(Frame& current, std::uint32_t slot);
    void op_into_local(Frame& current, const Decoded& in, const Value& left, const Value& right);
    void op_store(Frame& current, const Decoded& in);
    // The decoded code of `function`: one load once enter met it, else decode_first
    // decodes it.
    const Decoded* decoded(std::uint32_t function) {
        const Decoded* code = code_[function];
        if (code == nullptr) [[unlikely]] {
            return decode_first(function);
        }
        return code;
    }
    const Decoded* decode_first(std::uint32_t function);

    // The ir-level semantics (vm.cpp); the run loop calls step for the cold ones.
    void step(const ir::Instruction& in);
    void local_op(const ir::Instruction& in);
    void store_local(Frame& current, std::uint32_t slot);
    void place_op(const ir::Instruction& in);
    void operator_op(const ir::Instruction& in);
    void control_op(const ir::Instruction& in);
    void aggregate_op(const ir::Instruction& in);
    void host_builtin(const ir::Instruction& in);
    void call(const ir::Instruction& in);
    void enter(std::uint32_t function, Span call_span);
    void ret();
    void destroy(Frame& frame, std::uint32_t slot);
    void destroy_from(Frame& frame, std::size_t first);

    // [l, r] -> [l OP r] for the arithmetic and bitwise operators.
    void binary(const ir::Instruction& in) {
        const Value right = pop();
        const Value left = pop();
        push(apply_binary(in, left, right));
    }

    // [l, r] -> [l OP r] for eq, ne, lt, le, gt and ge.
    void comparison(ir::Op op) {
        const Value right = pop();
        const Value left = pop();
        push(make_bool(compare(op, left, right)));
    }

    // Whether `current`, the live frame, has `count` operands on the stack: a fast
    // path takes them in place only then, else its generic helper pops and faults.
    bool has_operands(const Frame& current, std::size_t count) const {
        return stack_.size() >= current.stack_base + count;
    }

    Value pop() {
        if (frames_.empty() || stack_.size() <= frame().stack_base) {
            fault("operand stack underflow");
        }
        Value value = std::move(stack_.back());
        stack_.pop_back();
        return value;
    }

    Value& top() {
        if (frames_.empty() || stack_.size() <= frame().stack_base) {
            fault("operand stack underflow");
        }
        return stack_.back();
    }

    void push(Value value) { stack_.push_back(std::move(value)); }
    Frame& frame() { return *frames_.back(); }

    const ir::Module& module_;
    std::span<const std::string_view> args_;
    std::ostream& out_;
    std::ostream& err_;
    const RunHooks& hooks_;
    const bool fuse_;
    // RunHooks::on_destroy is empty, as in every production run (only tests set
    // it): the uncounted loop may then store without the destroy round trip (VM-6).
    // Tested once here, never per store.
    const bool fast_store_;
    // The decoded code per function index, filled when enter first meets it and kept
    // for the run: bounded by module_.functions.size() entries, never resized, so a
    // Frame's code pointer stays valid. code_ holds each one's first instruction, null
    // until it is decoded, so a warm enter finds the code with one load (decoded).
    std::vector<std::vector<Decoded>> decoded_;
    std::vector<const Decoded*> code_;
    // The live call stack only (report() and AZ-P0009 read it); explicit, never the C++ stack.
    std::vector<Frame*> frames_;
    // frame_pool_[d] is the Frame of every call at depth d: made by the first enter
    // that reached depth d, reused by each later one. At most kMaxFrames (call checks
    // the depth before enter). A pooled Frame keeps its capacity, so an enter allocates
    // only at a depth reached for the first time, or when its function needs more
    // moved-flag words or open scopes than every earlier call at that depth did.
    std::vector<std::unique_ptr<Frame>> frame_pool_;
    LocalStack locals_;  // the slots of every live frame's locals
    std::vector<Value> stack_;
    std::optional<Value> finished_;
    std::optional<Span> failed_expect_;
    std::uint64_t steps_ = 0;  // instructions executed, for RunHooks::step_limit
    bool stdin_read_ = false;  // a `read_stdin()` already ran
};

// The two run loops (vm_decode.cpp): the counted one and the uncounted one (VM-8).
template <>
void Machine::run<true>();
template <>
void Machine::run<false>();

}  // namespace azri::vm_detail
