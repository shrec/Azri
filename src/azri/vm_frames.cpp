#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "azri/vm.hpp"
#include "azri/vm_internal.hpp"
#include "azri/vm_verify.hpp"

// The frames of the Machine (VM-15, moved out of vm.cpp): the checked calls and returns,
// the rare parts of enter and leave (a Frame made at a new depth, the moved flags, the
// on_destroy events, a LocalStack chunk change, a scope stack's growth), destruction,
// the vector forms of the value-level built-ins and the panic report. The fast paths of
// every call and return are inline in vm_internal.hpp (enter_frame, leave,
// leave_verified), as is value_builtin. At the end, VM-17: the out-of-line kernels of the
// run loop's hot codes and bind_hot_codes, the decode-time pass that gives them out, with
// its proof that a bind_local never finds its local live (they are here, next to the live
// lists and destruction they reason about, because vm_verify.cpp is at the size limit).
namespace azri::vm_detail {

void panic_at(std::string_view code, Span span) {
    raise_panic(code, span);
}

Diagnostic Machine::report(const Panic& panic) {
    out_.flush();
    Diagnostic diagnostic{panic.code, Severity::panic, panic.message, panic.span, {}, std::nullopt};
    // The live frames, the entry first: frames[d] is the frame at depth d + 1, and
    // frames[d]->call_site is its call inside frames[d - 1] (the entry has none).
    std::vector<const Frame*> frames(depth_);
    const Frame* walk = top_;
    for (std::size_t depth = depth_; depth > 0; --depth) {
        frames[depth - 1] = walk;
        walk = walk->caller;
    }
    // The spans of a frame index the source of its function: in a linked program
    // (modules M1-3) the module file that holds it (ir::Function::file).
    std::vector<SourceFile> files;
    files.reserve(module_.files.size() + 1);
    for (std::uint32_t index = 0; index <= module_.files.size(); ++index) {
        files.emplace_back(ir::file_path(module_, index), ir::file_text(module_, index));
    }
    const auto source_of = [&](std::size_t depth) -> const SourceFile& {
        return depth == 0 ? files.front() : files[frames[depth - 1]->function().file];
    };
    // Where the frame at `depth` stands: the panic site for the innermost, else the call
    // site of the frame above it.
    const auto where_of = [&](std::size_t depth) -> Span {
        return depth == depth_ ? panic.span : frames[depth]->call_site->span;
    };
    const SourceFile& file = source_of(depth_);
    if (hooks_.json_panic) {
        // One object, one line: the call stack is its notes, innermost first, one
        // `at <function>` note per frame, the same frames and spans as the text report.
        Diagnostic json = diagnostic;
        for (std::size_t depth = depth_; depth > 0; --depth) {
            const SourceFile& frame_file = source_of(depth);
            json.notes.push_back(Note{"at " + frames[depth - 1]->function().name, where_of(depth),
                                      &frame_file == &file ? nullptr : &frame_file});
        }
        err_ << render_json(file, {json});
        err_.flush();
        return diagnostic;
    }
    std::string text = render_text(file, {diagnostic});
    // Innermost first: the panic site, then each caller at its call site.
    for (std::size_t depth = depth_; depth > 0; --depth) {
        const SourceFile& frame_file = source_of(depth);
        const LineColumn at = frame_file.location(where_of(depth).start);
        text += "  at " + frames[depth - 1]->function().name + " " + frame_file.path() + ":" +
                std::to_string(at.line) + ":" + std::to_string(at.column) + "\n";
    }
    err_ << text;
    err_.flush();
    return diagnostic;
}

namespace {

// Where `instruction`'s operands start on a vector stack; when it holds fewer, the
// fault its family words a missing operand with (builtin_underflow).
std::size_t first_operand(const ir::Instruction& instruction, const std::vector<Value>& stack) {
    const std::size_t count = builtin_operands(instruction.builtin);
    if (stack.size() < count) {
        builtin_underflow(instruction.builtin);
    }
    return stack.size() - count;
}

}  // namespace

// The vector forms of the value-level built-ins (vm.hpp), for tests and tools: the
// built-in reads its operands where they lie in `stack`, as on the operand stack, and
// only then are they popped. The run loops never call these (Machine::value_builtin).
void run_builtin(const ir::Instruction& instruction, std::vector<Value>& stack,
                 const ir::Module& module) {
    if (instruction.builtin >= ir::Builtin::print) {
        fault("host built-ins run in the machine");
    }
    const std::size_t first = first_operand(instruction, stack);
    Value result = builtin_in_place(instruction, stack.data() + first, module);
    stack.erase(stack.begin() + static_cast<std::ptrdiff_t>(first), stack.end());
    stack.push_back(std::move(result));
}

Value collection_builtin(const ir::Instruction& instruction, std::vector<Value>& stack) {
    const std::size_t first = first_operand(instruction, stack);
    Value result = collection_builtin(instruction, stack.data() + first);
    stack.erase(stack.begin() + static_cast<std::ptrdiff_t>(first), stack.end());
    return result;
}

// The checked call (an unverified function's call site and the counted loop): the depth
// limit (AZ-P0009 at the call that would pass kMaxFrames frames), then enter.
void Machine::call(const ir::Instruction& in) {
    if (depth_ >= kMaxFrames) {
        panic_at("AZ-P0009", in.span);
    }
    enter(in.a, &in);
}

// The checked entry (execute, and a call site of an unverified function): faults
// unless the operand stack holds the callee's arguments above the caller's base (root_'s
// base is 0, for the entry).
void Machine::enter(std::uint32_t index, const ir::Instruction* call_site) {
    const FunctionInfo& info = decoded(index);
    if (stack_.size() < top_->stack_base + info.params) {
        fault("call without its arguments");
    }
    enter_frame(info, call_site);
}

// The checked return: the result popped with the underflow test.
void Machine::ret() {
    leave(pop());
}

// The Frame of a depth reached for the first time, linked above the live frame. Frames
// are made kFrameBlock at a time and never move or go before the Machine does.
Frame* Machine::make_frame() {
    if (block_used_ == kFrameBlock) {
        frame_blocks_.push_back(std::make_unique<Frame[]>(kFrameBlock));
        block_used_ = 0;
    }
    Frame* made = &frame_blocks_.back()[block_used_];
    ++block_used_;
    made->caller = top_;
    top_->callee = made;
    return made;
}

// The moved flags of a new frame, all false (only with on_destroy, VM-10).
void Machine::start_tracking(Frame& entered) {
    entered.moved.reset(entered.info->locals);
}

// The on_destroy path of a return: each live local through destroy, newest first.
void Machine::destroy_all(Frame& returning) {
    destroy_from(returning, 0);
}

// The event decides on the moved flag, which exists only with on_destroy set.
void Machine::destroy(Frame& current, std::uint32_t slot) {
    if (track_moved_ && !current.moved.test(slot)) {
        hooks_.on_destroy(
            DestroyEvent{current.function().name, current.function().locals[slot].name});
    }
    current.locals[slot] = Value{};
    if (track_moved_) {
        current.moved.set(slot, false);
    }
}

// Destroys the locals bound since live index `first`, newest first (§6.5).
void Machine::destroy_from(Frame& current, std::size_t first) {
    while (current.live.size() > first) {
        const std::uint32_t slot = current.live.back();
        current.live.pop_back();
        destroy(current, slot);
    }
}

// Twice the marks, keeping the open ones. Hypothesis, not measured: 8 marks hold the
// scopes of most functions with one allocation per Frame.
void ScopeStack::grow() {
    const std::size_t capacity = capacity_ == 0 ? std::size_t{8} : 2 * capacity_;
    auto marks = std::make_unique<std::size_t[]>(capacity);
    std::copy(marks_.get(), marks_.get() + size_, marks.get());
    marks_ = std::move(marks);
    capacity_ = capacity;
}

// The next chunk becomes the top of the stack, with room for `count` slots. No frame
// holds a slot of it, so a chunk too small for `count` is remade; its values are all
// unit, so dropping them destroys nothing.
void LocalStack::open(std::size_t count) {
    if (next_ == chunks_.size()) {
        chunks_.emplace_back();
    }
    Chunk& chunk = chunks_[next_];
    if (chunk.size < count) {
        const std::size_t size = std::max(kChunkSlots, count);
        chunk = Chunk{std::make_unique<Value[]>(size), std::make_unique<std::uint32_t[]>(size),
                      size};
    }
    use(next_ + 1);
    used_ = 0;
}

// The first `next` chunks are in use, the last of them on top.
void LocalStack::use(std::size_t next) {
    next_ = next;
    if (next == 0) {
        values_ = nullptr;
        live_ = nullptr;
        size_ = 0;
        return;
    }
    Chunk& chunk = chunks_[next - 1];
    values_ = chunk.values.get();
    live_ = chunk.live.get();
    size_ = chunk.size;
}

// The generic fallbacks of run<false>'s operators (vm_decode.cpp), never inlined
// (VM-15); moved here unchanged from vm_decode.cpp by VM-17, which needed their room.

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
void Machine::compare_in_place(const Frame& current, ir::Op op, bool checked) {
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

// The kernels of the VM-17 codes (vm.hpp): the cell work behind the run loop's inline
// tests, which builtin_in_place and aggregate_op run too.

// A receiver this call owns alone (Value::text_alone: a popped string value, never an
// address, whose cell no other value shares) is appended to in place, without allocating
// once its buffer has room: the result of the previous concat in a.concat(b).concat(c).
// `other` cannot share that cell (it would hold a second reference), so its text stays
// valid while it is appended, s.concat(s) included. A shared receiver (a String
// literal's always, VM-17) or an address keeps its text: the result is one new cell of
// the joined length, or the other side's cell, shared, when one side is empty. Moved here
// from vm_builtins.cpp unchanged (VM-17).
Value concat_text(Value receiver, const Value& other) {
    const std::string& tail = view(other).text();
    if (std::string* own = receiver.text_alone()) {
        own->append(tail);
        return receiver;
    }
    const Value& head = view(receiver);
    if (tail.empty()) {
        return head;
    }
    if (head.text().empty()) {
        return view(other);
    }
    return make_text(head.text(), tail);
}

// std::to_chars writes the text std::to_string wrote before VM-17 (the decimal digits
// after a `-` for a negative value): at most 20 characters for an Int64.
Value integer_text(std::int64_t value) {
    std::array<char, 24> digits{};
    char* const first = digits.data();
    const char* const end = std::to_chars(first, first + digits.size(), value).ptr;
    return make_text(std::string_view(first, static_cast<std::size_t>(end - first)));
}

void push_item(Value& vector, Value&& item) {
    vector.items_mut().push_back(std::move(item));
}

Value struct_of(Value* fields, std::uint32_t count) {
    return make_aggregate_from(0, std::span<Value>(fields, count));
}

Value variant_of(std::uint32_t tag, Value&& payload) {
    return make_single(tag, std::move(payload));
}

// The payload is taken (moved out of an unshared cell, else copied) before the aggregate
// it replaces goes, as aggregate_op took it from the popped value.
bool unwrap_owned(Value& operand) {
    if (operand.kind() != Value::Kind::aggregate || operand.items().empty()) {
        return false;
    }
    Value payload = operand.take_item(0);
    operand = std::move(payload);
    return true;
}

namespace {

constexpr std::uint32_t kNotLive = std::numeric_limits<std::uint32_t>::max();

// Each pc the instruction `in` at `pc` continues at, as Verifier::step follows them; a
// panic or exit built-in is followed too, which only keeps more locals possibly live.
template <typename Visit>
void successors(const ir::Instruction& in, std::size_t pc, Visit visit) {
    switch (in.op) {
        case ir::Op::ret:
            return;
        case ir::Op::jump:
            visit(in.a);
            return;
        case ir::Op::branch_tag:
            for (const std::uint32_t target : in.targets) {
                visit(target);
            }
            return;
        case ir::Op::jump_if_false:
        case ir::Op::and_then:
        case ir::Op::or_else:
            visit(in.a);
            break;
        default:
            break;
    }
    visit(pc + 1);
}

// Per pc, whether the bind_local there finds its local not live on every path that
// reaches it (VM-17): there kVerifiedBind skips the Frame::live search whose hit faults
// "local bound twice", once at decode instead of per run, and pushes no live entry twice.
// A forward dataflow over the pcs the verifier reached: per local kNotLive, or the fewest
// open scopes it was bound under on a path to here (a parameter 0). bind_local sets it to
// the pc's open scopes (it binds afresh or faults); scope_end closing scope s makes every
// local bound under s or more not live, as destroy_from pops the entries above s's mark;
// store_local and move_local leave the live list as it is. Paths meet by the minimum, so a
// local live on any path stays live, and a state only decreases, so the worklist ends.
// Bound: one entry per local and pc, dropped once the code is rewritten.
std::vector<bool> unbound_binds(const ir::Function& function, const FunctionFacts& facts) {
    const std::size_t count = function.code.size();
    const std::size_t locals = function.locals.size();
    std::vector<std::vector<std::uint32_t>> states(count);
    std::vector<bool> reached(count, false);
    std::vector<std::size_t> work;
    const auto flow = [&](std::size_t target, const std::vector<std::uint32_t>& state) {
        if (target >= count) {
            return;  // the trap
        }
        bool changed = !reached[target];
        if (changed) {
            reached[target] = true;
            states[target] = state;
        }
        for (std::size_t local = 0; local < locals; ++local) {
            if (state[local] < states[target][local]) {
                states[target][local] = state[local];
                changed = true;
            }
        }
        if (changed) {
            work.push_back(target);
        }
    };
    std::vector<std::uint32_t> entry(locals, kNotLive);
    std::fill_n(entry.begin(), std::min<std::size_t>(function.param_count, locals), 0U);
    flow(0, entry);
    while (!work.empty()) {
        const std::size_t pc = work.back();
        work.pop_back();
        if (!facts.pcs[pc].reached) {
            continue;
        }
        std::vector<std::uint32_t> state = states[pc];
        const ir::Instruction& in = function.code[pc];
        const std::uint32_t scopes = facts.pcs[pc].scopes;  // open before `in`
        if (in.op == ir::Op::bind_local && in.a < locals) {
            state[in.a] = scopes;
        } else if (in.op == ir::Op::scope_end) {
            for (std::uint32_t& bound : state) {
                bound = bound >= scopes ? kNotLive : bound;
            }
        }
        successors(in, pc, [&](std::size_t target) { flow(target, state); });
    }
    std::vector<bool> unbound(count, false);
    for (std::size_t pc = 0; pc < count; ++pc) {
        const ir::Instruction& in = function.code[pc];
        unbound[pc] = reached[pc] && in.op == ir::Op::bind_local && in.a < locals &&
                      states[pc][in.a] == kNotLive;
    }
    return unbound;
}

// The VM-17 code of a value-level built-in (kVerifiedBuiltin) with its own kernel.
Code builtin_code(const ir::Instruction& in) {
    switch (in.builtin) {
        case ir::Builtin::vector_length:
            return kVectorLength;
        case ir::Builtin::vector_push:
            return kVectorPush;
        case ir::Builtin::string_length:
            return kStringLength;
        case ir::Builtin::string_concat:
            return kStringConcat;
        case ir::Builtin::to_string:  // an Int256 or UInt256 operand is vm_wide.cpp's
            return in.b == ir::kWideOperands ? kVerifiedBuiltin : kIntegerText;
        case ir::Builtin::dictionary_contains_key:
            return kDictionaryHas;
        case ir::Builtin::dictionary_set:
            return kDictionarySet;
        case ir::Builtin::dictionary_remove:
            return kDictionaryRemove;
        default:
            return kVerifiedBuiltin;
    }
}

// The VM-17 code of `in`, the decoding of the reached instruction at `pc` of a verified
// function; a branch_tag also gets its targets in imm and b.
Code hot_code(const ir::Function& function, Decoded& in, std::size_t pc,
              const std::vector<bool>& targets, bool unbound) {
    const ir::Instruction& source = function.code[pc];
    switch (in.code) {
        case code_of(ir::Op::bind_local):
            return unbound ? kVerifiedBind : in.code;
        case code_of(ir::Op::move_local):
            return kVerifiedMove;
        case code_of(ir::Op::scope_end):
            return kVerifiedScopeEnd;
        case code_of(ir::Op::make_struct):
            return kVerifiedStruct;
        case code_of(ir::Op::make_variant):
            return source.b == 1 ? kVerifiedVariant : kVerifiedTag;
        case code_of(ir::Op::branch_tag):
            in.imm = static_cast<std::int64_t>(reinterpret_cast<std::intptr_t>(source.targets.data()));
            in.b = static_cast<std::uint32_t>(source.targets.size());
            return kVerifiedBranchTag;
        case code_of(ir::Op::unwrap_payload):
            return kVerifiedUnwrap;
        case code_of(ir::Op::deref):
            return kVerifiedDeref;
        case code_of(ir::Op::load):
            return kVerifiedPlaceLoad;
        case code_of(ir::Op::store):
            return kVerifiedPlaceStore;
        case code_of(ir::Op::addr_field):
            return static_cast<Code>(kVerifiedAddrField + in.target);
        case code_of(ir::Op::addr_index):
            if (in.target == static_cast<std::uint32_t>(AddressUse::read) &&
                pc + 1 < function.code.size() && function.code[pc + 1].op == ir::Op::load &&
                !targets[pc + 1]) {
                return kIndexLoad;
            }
            return static_cast<Code>(kVerifiedAddrIndex + in.target);
        case kVerifiedBuiltin:
            return builtin_code(source);
        default:
            return in.code;
    }
}

}  // namespace

void bind_hot_codes(const ir::Function& function, std::vector<Decoded>& code,
                    const FunctionFacts* facts, std::deque<Value>& pool) {
    for (std::size_t pc = 0; pc < function.code.size(); ++pc) {
        if (code[pc].code == code_of(ir::Op::push_string)) {
            pool.push_back(make_text(function.code[pc].text));
            code[pc].code = kPushString;
            code[pc].imm = static_cast<std::int64_t>(reinterpret_cast<std::intptr_t>(&pool.back()));
        }
    }
    if (facts == nullptr) {
        return;
    }
    const std::vector<bool> targets = jump_targets(function);
    const std::vector<bool> unbound = unbound_binds(function, *facts);
    for (std::size_t pc = 0; pc < function.code.size(); ++pc) {
        if (facts->pcs[pc].reached) {
            code[pc].code = hot_code(function, code[pc], pc, targets, unbound[pc]);
        }
    }
}

}  // namespace azri::vm_detail
