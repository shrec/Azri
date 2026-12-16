#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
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

// The Machine, its frames and the helpers its parts share: vm.cpp holds the ir-level
// semantics of the cold instructions and the counted run loop, vm_frames.cpp the checked
// calls and returns, destruction, the frame and scope growth and the panic report, this
// header the fast paths of every call and return (enter_frame, leave, leave_verified) and
// the uncounted loop's operators (VM-18), vm_verify.cpp the decode-time work (the decoder,
// the verifier, decode_first), vm_run.cpp the uncounted run loop and vm_decode.cpp
// Machine::execute and the back-edge fusion. Not part of the public contract.
//
// What the run loop's hot path calls is explicit (VM-15), the same at -O2 and -O3: its
// helpers are forced inline ([[gnu::always_inline]]), every fault, panic, growth and
// hook path it can reach is [[gnu::noinline, gnu::cold]], its fallbacks are
// [[gnu::noinline]], and no store in it goes through a character type (Value's header
// is a std::uint32_t), so the compiler need not reload Machine and Frame state after one.
namespace azri::vm_detail {

// MovedBits, a frame's runtime moved flags, is in vm.hpp since VM-18.

// The live locals of a frame (bound, not yet destroyed) in binding order, the
// parameters first: a view of the frame's own live entries in the LocalStack, one
// per local. bind_local faults on a local that is already live and store_local adds
// none, so the list never holds more entries than the frame has locals.
//
// The parameters are taken by the size alone (VM-15): parameter i is entry i and its
// own slot i, so reset stores no entry for them. That holds for the frame's whole
// life: a scope_begin records a size of at least `params`, so scope_end never pops
// below them, and only the frame's return (destroy_all) does. Only the entries from
// index `params` on are kept in `entries`.
class LiveList {
public:
    void reset(std::uint32_t* entries, std::uint32_t params) {
        entries_ = entries;
        params_ = params;
        size_ = params;
    }
    [[gnu::always_inline]] std::size_t size() const { return size_; }
    [[gnu::always_inline]] std::uint32_t at(std::size_t index) const {
        return index < params_ ? static_cast<std::uint32_t>(index) : entries_[index];
    }
    [[gnu::always_inline]] std::uint32_t back() const { return at(size_ - 1); }
    // Whether local `slot` is live: a parameter while its entry is, another local once
    // bound and until destroyed.
    bool contains(std::uint32_t slot) const {
        if (slot < params_) {
            return slot < size_;
        }
        for (std::size_t index = params_; index < size_; ++index) {
            if (entries_[index] == slot) {
                return true;
            }
        }
        return false;
    }
    [[gnu::always_inline]] void push_back(std::uint32_t slot) { entries_[size_++] = slot; }
    [[gnu::always_inline]] void pop_back() { --size_; }

private:
    std::uint32_t* entries_ = nullptr;
    std::size_t params_ = 0;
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
// plus the unused tail of each chunk. take and give are forced inline into every call
// and return; a chunk change is cold and out of line (open, use; VM-15).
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
    [[gnu::always_inline]] Region take(std::size_t count, Mark& before) {
        before = Mark{next_, used_};
        if (size_ - used_ < count) [[unlikely]] {
            open(count);
        }
        const Region region{values_ + used_, live_ + used_};
        used_ += count;
        return region;
    }

    // Destroys the `count` values from `locals` (each slot is unit again: Value::reset,
    // a release only for a value that owns a cell) and returns the stack to `before`,
    // the Mark of the take that gave them.
    [[gnu::always_inline]] void give(Value* locals, std::size_t count, const Mark& before) {
        for (std::size_t slot = 0; slot < count; ++slot) {
            locals[slot].reset();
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

    [[gnu::noinline, gnu::cold]] void open(std::size_t count);  // vm_frames.cpp
    [[gnu::noinline, gnu::cold]] void use(std::size_t next);    // vm_frames.cpp

    std::vector<Chunk> chunks_;
    Value* values_ = nullptr;        // the last chunk in use, or null when none is
    std::uint32_t* live_ = nullptr;
    std::size_t size_ = 0;
    std::size_t used_ = 0;
    std::size_t next_ = 0;           // chunks in use: the last is chunks_[next_ - 1]
};

// What enter needs of a function, read once (VM-10): Machine::decode_first fills it on
// the function's first enter in the run, with its decoded code (null until then). A
// Frame points to it (VM-15). max_depth is the verifier's maximum operand depth of a
// function whose verified codes run (0 for any other): enter_frame reserves that room on
// the operand stack above the frame's base once per call, so those codes push without a
// capacity test (OperandStack::push_unchecked).
struct FunctionInfo {
    const Decoded* code = nullptr;
    const ir::Function* function = nullptr;
    std::uint32_t params = 0;     // param_count
    std::uint32_t locals = 0;     // locals.size()
    std::uint32_t max_depth = 0;
};

struct FunctionFacts;  // vm_verify.hpp

// The decoded code the Machine runs for `function` of `module`, and in `max_depth` the
// room enter_frame reserves for it (decode_first runs it once per function and run; the
// tests read a function's codes through it): decode, classify_addresses and
// bind_wide_constants; with `fuse`, specialize, then rewrite_verified for a verified
// function when `fast_store` (no on_destroy), then bind_hot_codes (VM-17). `pool` keeps
// the constant Values the code points to for the run. In vm_verify.cpp.
std::vector<Decoded> decode_for_run(const ir::Module& module, const ir::Function& function,
                                    bool fuse, bool fast_store, std::deque<Value>& pool,
                                    std::uint32_t& max_depth);
// VM-17, on code decoded with fusion: every push_string becomes kPushString, its String
// Value made once into `pool`; with `facts` (a verified function whose verified codes run,
// else null) each reached instruction vm_decode.hpp lists gets its VM-17 code. Bound: one
// Value per push_string of the functions decoded. In vm_frames.cpp.
void bind_hot_codes(const ir::Function& function, std::vector<Decoded>& code,
                    const FunctionFacts* facts, std::deque<Value>& pool);
// Every pc a jump, jump_if_false, and_then, or_else or branch_tag continues at, as decode
// reads them for its fusions. In vm_verify.cpp.
std::vector<bool> jump_targets(const ir::Function& function);
// VM-18, on code decoded with fusion, last (decode_for_run): each jump whose target slot
// holds a fused compare-and-branch becomes that head's back-edge copy (the back_* families
// of vm_decode.hpp). A copy of an Int64 head (proven at the head, so on every edge into it)
// is made only at a pc `facts` (null when no verified codes run) says the verifier
// reached. In vm_decode.cpp.
void fuse_back_edges(std::vector<Decoded>& code, const FunctionFacts* facts);

// builtin_operands and builtin_underflow are in vm.hpp since VM-18.

// A frame's open scopes: live.size() at each open scope_begin, newest last. Its own
// buffer instead of a std::vector (VM-15), so enter resets it with one store and no
// vector member call; it grows (cold) only when a function nests more scopes than any
// earlier call at this depth did. Bound: the deepest scope nesting of a function.
class ScopeStack {
public:
    void clear() { size_ = 0; }
    bool empty() const { return size_ == 0; }
    [[gnu::always_inline]] std::size_t back() const { return marks_[size_ - 1]; }
    [[gnu::always_inline]] void pop_back() { --size_; }
    [[gnu::always_inline]] void push_back(std::size_t live) {
        if (size_ == capacity_) [[unlikely]] {
            grow();
        }
        marks_[size_++] = live;
    }

private:
    [[gnu::noinline, gnu::cold]] void grow();  // vm_frames.cpp

    std::unique_ptr<std::size_t[]> marks_;
    std::size_t size_ = 0;
    std::size_t capacity_ = 0;
};

// A frame's layout: its function (through its FunctionInfo) and pc; locals, the
// function's info->locals slots of the Machine's LocalStack (taken in enter, given back
// in ret), with their live list and moved flags (only with on_destroy, see MovedBits);
// the operand stack height at entry, the call site, the open scopes and the links to
// the frames one depth below and above (Machine::top_).
struct Frame {
    // The function, its decoded code (one slot per pc, then the trap) and the constants
    // enter reads (VM-15: one pointer instead of copies of its fields).
    const FunctionInfo* info = nullptr;
    std::size_t pc = 0;
    Value* locals = nullptr;           // never moves while the frame is live (LocalStack)
    LiveList live;                     // bound locals in binding order
    std::size_t stack_base = 0;        // operand stack height at entry
    LocalStack::Mark mark{};           // the LocalStack before enter took locals
    const ir::Instruction* call_site = nullptr;  // the call in the caller; null for the entry
    Frame* caller = nullptr;           // one depth below: set once, when the Frame is made
    Frame* callee = nullptr;           // one depth above: null until a call first reaches it
    ScopeStack scopes;                 // live.size() at each open scope_begin
    MovedBits moved;                   // runtime moved flags (§6.5)

    const ir::Function& function() const { return *info->function; }
    const Decoded* code() const { return info->code; }
};

inline bool truth(const Value& value) {
    if (value.kind() != Value::Kind::boolean) {
        fault("Bool operand expected");
    }
    return value.flag();
}

// The deepest call stack (reference §6.1): call and call_verified raise AZ-P0009 before
// an enter would pass it.
inline constexpr std::size_t kMaxFrames = 10000;

// raise_panic (vm.hpp) behind a call that is cold and never inlined (VM-15): a panic
// site in the run loop's reach keeps one call it never takes. In vm_frames.cpp.
[[noreturn, gnu::noinline, gnu::cold]] void panic_at(std::string_view code, Span span);

// The fault of running into the trap slot past the last instruction, cold and never
// inlined (VM-15): each run loop's kTrap case keeps one call it never takes. In vm.cpp.
[[noreturn, gnu::noinline, gnu::cold]] void ran_past(const Frame& current);

class Machine {
public:
    // fuse_: fused decoding only when nothing counts ir instructions (VM-5).
    // fast_store_: store_local's fast path only when nothing observes destruction;
    // track_moved_: the moved flags only when something does (VM-10).
    Machine(const ir::Module& module, std::span<const std::string_view> args,
            std::ostream& out, std::ostream& err, const RunHooks& hooks)
        : module_(module),
          args_(args),
          out_(out),
          err_(err),
          hooks_(hooks),
          fuse_(hooks.step_limit == 0 && hooks.flow == nullptr),
          fast_store_(!hooks.on_destroy),
          track_moved_(static_cast<bool>(hooks.on_destroy)),
          decoded_(module.functions.size()),
          info_(module.functions.size()) {}
    Machine(const Machine&) = delete;
    Machine& operator=(const Machine&) = delete;

    // Runs a function without parameters until it returns or an expect fails.
    // In vm_decode.cpp.
    Value execute(std::uint32_t function);

    const std::optional<Span>& failed_expect() const { return failed_expect_; }

    // Reference §6.3: flush stdout, then one report on stderr. In vm_frames.cpp.
    Diagnostic report(const Panic& panic);

private:
    // The run loops, the two explicit specializations declared after the class:
    // run<true> (vm.cpp) checks the step limit and records RunHooks::flow before each
    // instruction and runs the generic helpers; run<false> (vm_run.cpp) tests neither,
    // keeps its dispatch state in locals and runs the kernels below (VM-6, VM-8, VM-10).
    template <bool kCounted>
    void run();
    void count(const Frame& current);
    // run<false>'s operators, one instantiation per operator (VM-8, after the class):
    // two Int64 operands inline, anything else through the VM-6 helpers after them.
    // kChecked: the code of an unverified function, which counts its operands (VM-10).
    template <ir::Op kOp, bool kChecked>
    [[gnu::always_inline]] inline void hot_stack(const Frame& current, const Decoded& in);
    template <ir::Op kOp>
    [[gnu::always_inline]] inline void hot_const_op(const Value& left, const Decoded& in);
    template <ir::Op kOp>
    [[gnu::always_inline]] inline void hot_store(Frame& current, Value* locals,
                                                 const Decoded& in, const Value& left,
                                                 const Value& right, bool fast_store);
    template <ir::Op kOp, bool kChecked>
    [[gnu::always_inline]] inline void hot_op_store(Frame& current, Value* locals,
                                                    const Decoded& in, bool fast_store);
    // The operators of a verified function on operands proven Int64 (VM-10, after the
    // class): no kind test, only the kernel's overflow and division checks.
    template <ir::Op kOp>
    [[gnu::always_inline]] inline void int64_stack(const Frame& current, const Decoded& in);
    template <ir::Op kOp>
    [[gnu::always_inline]] inline void int64_const_op(const Value& left, const Decoded& in);
    template <ir::Op kOp, bool kConstant>
    [[gnu::always_inline]] inline void int64_store(Frame& current, Value* locals,
                                                   const Decoded& in);
    template <ir::Op kOp>
    [[gnu::always_inline]] inline void int64_op_store(Frame& current, Value* locals,
                                                      const Decoded& in);
    // The generic fallbacks of those (vm_frames.cpp), never inlined (VM-15): the run
    // loop keeps one call per fallback at -O2 and -O3 alike, instead of each level's
    // inliner deciding how much of them to copy into it.
    [[gnu::noinline]] void local_const_op(const Value& left, const Decoded& in);
    [[gnu::noinline]] void arith_in_place(const Frame& current, const Decoded& in, bool checked);
    [[gnu::noinline]] void compare_in_place(const Frame& current, ir::Op op, bool checked);
    [[gnu::noinline]] void assign_local(Frame& current, std::uint32_t slot);
    [[gnu::noinline]] void op_into_local(Frame& current, const Decoded& in, const Value& left,
                                         const Value& right, bool fast_store);
    [[gnu::noinline]] void op_store(Frame& current, const Decoded& in, bool checked);
    // What enter needs of `function`: one load once enter met it, else decode_first
    // decodes and verifies it (vm_verify.cpp; once per function and run, so cold).
    const FunctionInfo& decoded(std::uint32_t function) {
        const FunctionInfo& info = info_[function];
        if (info.code == nullptr) [[unlikely]] {
            return decode_first(function);
        }
        return info;
    }
    [[gnu::noinline, gnu::cold]] const FunctionInfo& decode_first(std::uint32_t function);

    // The ir-level semantics (vm.cpp); the run loop calls step for the cold ones.
    [[gnu::noinline]] void step(const ir::Instruction& in);
    void local_op(const ir::Instruction& in);
    [[gnu::noinline]] void store_local(Frame& current, std::uint32_t slot);
    void place_op(const ir::Instruction& in);
    void operator_op(const ir::Instruction& in);
    void control_op(const ir::Instruction& in);
    void aggregate_op(const ir::Instruction& in);
    void host_builtin(const ir::Instruction& in);  // vm_files.cpp
    [[gnu::always_inline]] inline void value_builtin(const ir::Instruction& in);  // below

    // Calls and returns. call, enter and ret are the checked ones (vm_frames.cpp), for
    // an unverified function's code and the counted loop; enter_frame, leave and
    // leave_verified are the fast paths every call and return runs (below the class),
    // forced inline, their rare parts cold (VM-15).
    [[gnu::noinline]] void call(const ir::Instruction& in);
    [[gnu::always_inline]] inline void call_verified(const Decoded& in);
    void enter(std::uint32_t function, const ir::Instruction* call_site);
    [[gnu::always_inline]] inline void enter_frame(const FunctionInfo& info,
                                                   const ir::Instruction* call_site);
    [[gnu::noinline]] void ret();
    [[gnu::always_inline]] inline void leave(Value result);
    [[gnu::always_inline]] inline void leave_verified();
    [[gnu::always_inline]] inline void pop_frame(Frame& current);
    [[gnu::noinline, gnu::cold]] Frame* make_frame();
    [[gnu::noinline, gnu::cold]] void start_tracking(Frame& frame);
    [[gnu::noinline, gnu::cold]] void destroy_all(Frame& frame);
    [[gnu::noinline]] void destroy(Frame& frame, std::uint32_t slot);
    [[gnu::noinline]] void destroy_from(Frame& frame, std::size_t first);

    // [l, r] -> [l OP r] for the arithmetic and bitwise operators. l is handed over
    // (moved, no count change), so an Int256 or UInt256 temporary's own cell takes the
    // result (wide_binary).
    void binary(const ir::Instruction& in) {
        const Value right = pop();
        Value left = pop();
        push(apply_binary(in, std::move(left), right));
    }

    // [l, r] -> [l CMP r] for eq, ne, lt, le, gt and ge.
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
        if (depth_ == 0 || stack_.size() <= top_->stack_base) [[unlikely]] {
            fault("operand stack underflow");
        }
        return stack_.pop();
    }

    // pop without the underflow test, where the verifier counted the operand (VM-10).
    Value take() { return stack_.pop(); }

    // jump_if_false's operand where the verifier proved it Bool (VM-10): its flag,
    // dropped without truth's kind test or a destructor (OperandStack::drop_scalar).
    bool take_flag() {
        const bool flag = stack_.back().flag();
        stack_.drop_scalar();
        return flag;
    }

    Value& top() {
        if (depth_ == 0 || stack_.size() <= top_->stack_base) [[unlikely]] {
            fault("operand stack underflow");
        }
        return stack_.back();
    }

    // By value, so a push of top() (dup) holds its copy before the stack may grow.
    void push(Value value) { stack_.push(std::move(value)); }

    Frame& frame() { return *top_; }

    // Frames are made in blocks of this many (make_frame). Hypothesis, not measured: 64
    // Frames (about 10 KiB) cover a shallow run with one allocation.
    static constexpr std::size_t kFrameBlock = 64;

    const ir::Module& module_;
    std::span<const std::string_view> args_;
    std::ostream& out_;
    std::ostream& err_;
    const RunHooks& hooks_;
    const bool fuse_;
    // RunHooks::on_destroy is empty, as in every production run (only tests set
    // it): the uncounted loop may then store without the destroy round trip (VM-6),
    // and a verified function runs its verified codes (VM-10). Tested once here,
    // never per store.
    const bool fast_store_;
    // RunHooks::on_destroy is set: only then are the moved flags reset in enter and
    // set by every write of a local, because only destroy's event reads them (VM-10).
    const bool track_moved_;
    // The decoded code per function index, filled when enter first meets it and kept
    // for the run: bounded by module_.functions.size() entries, never resized, so a
    // Frame's FunctionInfo pointer and the code pointer in it stay valid. info_ holds
    // each one's code pointer (null until it is decoded) and the constants enter reads,
    // so a warm enter finds them with one load (decoded).
    std::vector<std::vector<Decoded>> decoded_;
    std::vector<FunctionInfo> info_;
    // The Int256 and UInt256 constants of the decoded functions (INT-2,
    // bind_wide_constants) and, in fused code, their String literals (VM-17,
    // bind_hot_codes): one Value per such push_int or push_string, kept for the run, which
    // its kPushWide slot copies. Bound: those literals of the functions the run entered.
    std::deque<Value> constants_;
    // The live call stack (VM-15), explicit, never the C++ stack: top_ is the live frame
    // and each frame's caller the one below it, down to root_, which is never live (the
    // caller of the entry frame); depth_ live frames (report() and AZ-P0009 read it).
    // A Frame is made by the first call that reaches its depth and linked as its
    // caller's callee; each later call at that depth reuses it, so enter finds it with
    // one load and leave with another. Frames live in frame_blocks_ and never move. At
    // most kMaxFrames (call checks the depth before enter). A reused Frame keeps its
    // capacity, so an enter allocates only at a depth reached for the first time, or
    // when its function needs more moved-flag words or open scopes than every earlier
    // call at that depth did.
    Frame root_;
    Frame* top_ = &root_;
    std::size_t depth_ = 0;
    std::vector<std::unique_ptr<Frame[]>> frame_blocks_;
    std::size_t block_used_ = kFrameBlock;  // Frames made in the last block
    LocalStack locals_;  // the slots of every live frame's locals
    OperandStack stack_;
    std::optional<Value> finished_;
    std::optional<Span> failed_expect_;
    std::uint64_t steps_ = 0;  // instructions executed, for RunHooks::step_limit
    bool stdin_read_ = false;  // a `read_stdin()` already ran
};

// The two run loops (VM-8): the counted one (vm.cpp) and the uncounted one (vm_run.cpp).
template <>
void Machine::run<true>();
template <>
void Machine::run<false>();

// call at a call site the verifier counted (kVerifiedCall, VM-10): the depth limit as
// call checks it (AZ-P0009, cold), then enter_frame without the argument count, which
// the verifier proved at this site (at least the callee's param_count operands here).
inline void Machine::call_verified(const Decoded& in) {
    if (depth_ >= kMaxFrames) [[unlikely]] {
        panic_at("AZ-P0009", in.source->span);
    }
    enter_frame(decoded(in.a), in.source);
}

// A value-level built-in (VM-15). builtin_in_place reads its operands where they lie on
// the operand stack: one call, no scratch vector and no relocation out and back, which
// cost about 100 instructions per built-in (value_builtin of the first VM-15 candidate,
// callgrind, strings at -O2). Then the operands go (a receiver changed in place was
// moved out, so its slot is unit) and the result is pushed in the first one's place.
// They are this frame's: the verifier counted them (kVerifiedBuiltin), or step did.
inline void Machine::value_builtin(const ir::Instruction& in) {
    const std::uint32_t count = builtin_operands(in.builtin);
    Value result = builtin_in_place(in, stack_.last(count), module_);
    stack_.drop(count);
    stack_.push(std::move(result));
}

// Binds the arguments to fresh parameters (§6.1); requires checks follow in code. A warm
// enter allocates nothing and runs no out-of-line code (VM-15):
// - the Frame is the one every call at this depth uses, top_->callee: one load; a depth
//   reached for the first time makes it (make_frame, cold);
// - it points to the callee's FunctionInfo instead of copying its fields;
// - the locals are the callee's own slots on top of the LocalStack, all unit already (a
//   chunk change is cold: LocalStack::open, use);
// - the arguments relocate bitwise from the operand stack into the first slots, and the
//   stack abandons them: no copy, no unit store, no destructor. They cannot stay where
//   they are, because the operand stack moves its Values when it grows while a local's
//   address must stay valid for the whole call. The live list takes them by its size;
// - the moved flags are reset only when on_destroy is set (start_tracking, cold);
// - last, the operand stack gets room for the function's max_depth operands above the
//   new base (0 unless its verified codes run): one test per call instead of one per
//   push, and the stack never shrinks, so the room holds until the frame returns.
inline void Machine::enter_frame(const FunctionInfo& info, const ir::Instruction* call_site) {
    Frame* next = top_->callee;
    if (next == nullptr) [[unlikely]] {
        next = make_frame();
    }
    next->info = &info;
    next->pc = 0;
    next->call_site = call_site;
    const LocalStack::Region region = locals_.take(info.locals, next->mark);
    next->locals = region.locals;
    next->live.reset(region.live, info.params);
    next->scopes.clear();  // a return inside a block leaves its scopes open
    // __restrict: `to` is a slot of a LocalStack chunk and `from` a Value of the operand
    // stack's buffer, two separate allocations, so no store of the copy reaches a source.
    Value* __restrict to = region.locals;
    const Value* __restrict from = stack_.last(info.params);
    for (std::uint32_t i = 0; i < info.params; ++i) {
        ::new (static_cast<void*>(to + i)) Value(Value::Relocate{}, from[i]);  // over a unit
    }
    stack_.abandon(info.params);
    next->stack_base = stack_.size();
    stack_.reserve(info.max_depth);
    if (track_moved_) [[unlikely]] {
        start_tracking(*next);
    }
    top_ = next;
    ++depth_;
}

// The returning frame's slots go back to the LocalStack (each value destroyed, the slots
// unit again) and its caller becomes the live frame. The Frame stays linked for the next
// call at its depth; reusing it and its slots is safe only because it already returned:
// no address into its locals can outlive the call (AZ-E0606: no call result holds a
// reference).
inline void Machine::pop_frame(Frame& current) {
    locals_.give(current.locals, current.info->locals, current.mark);
    top_ = current.caller;
    --depth_;
}

// ret's return: `result` is the popped operand, ret pops it with the underflow test. The
// ensures checks already ran in code; now every live local goes (§6.5). Only an
// on_destroy hook observes that, so only then does each live local go through destroy,
// newest first (destroy_all, cold); either way give destroys every value of the frame's
// slots, the ones never bound (store_local) too, and the frame's other operands go.
inline void Machine::leave(Value result) {
    Frame& current = *top_;
    if (track_moved_) [[unlikely]] {
        destroy_all(current);
    }
    stack_.truncate(current.stack_base);
    pop_frame(current);
    if (depth_ == 0) [[unlikely]] {
        finished_ = std::move(result);
    } else {
        stack_.push(std::move(result));
    }
}

// kVerifiedRet's return (VM-15): the verifier proved the result is the frame's only
// operand, so it already lies at the frame's stack_base, which is the caller's top after
// the arguments it gave: it stays where it is, and no operand is moved or destroyed. A
// Machine with on_destroy never runs verified codes; the test only guards that.
inline void Machine::leave_verified() {
    Frame& current = *top_;
    if (track_moved_) [[unlikely]] {
        destroy_all(current);
    }
    pop_frame(current);
    if (depth_ == 0) [[unlikely]] {
        finished_ = stack_.pop();
    }
}

// The operators of run<false> (vm_run.cpp), forced inline into it; here since VM-18,
// which moved them out of vm_decode.cpp with the run loop (no room for both in
// vm_run.cpp). Their generic fallbacks (local_const_op to op_store, never inlined) are in
// vm_frames.cpp.

// local `slot` = a OP b on two Int64 values (VM-8): false, nothing written, where
// int64_arith declines. The result is computed before the store, which may replace an
// operand (i = i + 1); it goes in by the raw store. Only a Machine without on_destroy
// runs it, so no moved flag is kept (VM-10). Always inlined: at 5b5dec9 the call cost
// about 15 of its 41 Ir per store (callgrind, bench/vm/loop.azr).
template <ir::Op kOp>
[[gnu::always_inline]] inline bool store_int64(Value* locals, std::uint32_t slot,
                                               std::int64_t a, std::int64_t b) {
    std::int64_t result = 0;
    if (!int64_arith<kOp>(a, b, result)) {
        return false;
    }
    overwrite(locals[slot], make_signed(ir::Num::int64, result));
    return true;
}

// [l, r] -> [l OP r] or [l CMP r] for a plain operator (VM-8). Two Int64 inline: the
// result goes over l by the raw store (l is an Int64, so it owns no cell) and r, an
// Int64 too, is dropped without a destructor. Anything else, or a declined kernel:
// arith_in_place or compare_in_place. kChecked: an unverified function's code, which
// counts its operands first.
template <ir::Op kOp, bool kChecked>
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
                overwrite_scalar(left, make_signed(ir::Num::int64, result));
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
template <ir::Op kOp>
inline void Machine::hot_const_op(const Value& left, const Decoded& in) {
    if (is_int64(left) && in.num == ir::Num::int64) {
        if constexpr (is_comparison(kOp)) {
            stack_.push(make_bool(int64_compare<kOp>(left.integer(), in.imm)));
            return;
        } else {
            std::int64_t result = 0;
            if (int64_arith<kOp>(left.integer(), in.imm, result)) {
                stack_.push(make_signed(ir::Num::int64, result));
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
template <ir::Op kOp>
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
template <ir::Op kOp, bool kChecked>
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
template <ir::Op kOp>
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
        overwrite_scalar(left, make_signed(ir::Num::int64, result));
    }
    stack_.drop_scalar();
}

// x OP k, x proven Int64 and k an Int64 constant: the result pushed into the room
// enter_frame reserved, without a capacity test.
template <ir::Op kOp>
inline void Machine::int64_const_op(const Value& left, const Decoded& in) {
    const std::int64_t a = proven_int64(left);
    if constexpr (is_comparison(kOp)) {
        stack_.push_unchecked(make_bool(int64_compare<kOp>(a, in.imm)));
    } else {
        std::int64_t result = 0;
        if (!int64_arith<kOp>(a, in.imm, result)) [[unlikely]] {
            return local_const_op(left, in);  // panics
        }
        stack_.push_unchecked(make_signed(ir::Num::int64, result));
    }
}

// local in.target = x OP k (kConstant) or x OP y, x and y proven Int64.
template <ir::Op kOp, bool kConstant>
inline void Machine::int64_store(Frame& current, Value* locals, const Decoded& in) {
    const Value& left = locals[in.a];
    const std::int64_t a = proven_int64(left);
    const std::int64_t b = kConstant ? in.imm : proven_int64(locals[in.b]);
    if (!store_int64<kOp>(locals, in.target, a, b)) [[unlikely]] {
        op_into_local(current, in, left, kConstant ? constant(in) : locals[in.b], true);
    }
}

// [l, r] OP; store_local y, l and r proven Int64: both dropped after the store.
template <ir::Op kOp>
inline void Machine::int64_op_store(Frame& current, Value* locals, const Decoded& in) {
    if (!store_int64<kOp>(locals, in.target, proven_int64(stack_.below(1)),
                          proven_int64(stack_.back()))) [[unlikely]] {
        return op_store(current, in, false);  // panics
    }
    stack_.drop_scalar();
    stack_.drop_scalar();
}

}  // namespace azri::vm_detail
