#include "azri/vm.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

#include "azri/vm_internal.hpp"

// The execution engine: frames, locals and destruction, calls, contracts, the panic
// report and the ir-level semantics of every instruction the run loop
// (vm_decode.cpp) does not run itself. values_equal and values_less are in
// vm_decode.cpp; the host built-ins (streams, files, args, panic, exit, stdin) in
// vm_files.cpp.
namespace azri {

namespace {

using vm_detail::fault;
using vm_detail::Value;
using Kind = Value::Kind;
using ir::Builtin;
using ir::Op;

constexpr std::size_t kMaxFrames = 10000;  // reference §6.1
constexpr int kPanicExit = 4;              // reference §8.2

Value& target_of(const Value& address) {
    if (address.kind() != Kind::address || address.target() == nullptr) {
        fault("address operand expected");
    }
    return *address.target();
}

// The referent of a Ref, Mut, Own or Shared value (§4.4), for writing.
Value& referent(Value& handle) {
    if (handle.kind() == Kind::address && handle.target() != nullptr) {
        return *handle.target();
    }
    if (handle.kind() == Kind::box) {
        return handle.boxed_mut();
    }
    fault("deref of a value that is not a reference or box");
}

void require_field(const Value& aggregate, std::uint32_t index) {
    if (aggregate.kind() != Kind::aggregate || index >= aggregate.items().size()) {
        fault("field access on a value without that field");
    }
}

// A field through the read path.
const Value& field_of(const Value& aggregate, std::uint32_t index) {
    require_field(aggregate, index);
    return aggregate.items()[index];
}

// v[i]: AZ-P0003 unless 0 <= i < length (§4.6).
std::size_t vector_position(const Value& vector, const Value& index, Span span) {
    if (vector.kind() != Kind::vector || !(index.kind() == Kind::int64)) {
        fault("indexing needs a vector and an Int64");
    }
    if (index.integer() < 0 ||
        index.integer() >= static_cast<std::int64_t>(vector.items().size())) {
        vm_detail::raise_panic("AZ-P0003", span);
    }
    return static_cast<std::size_t>(index.integer());
}

// v[i] or d[key] (AZ-P0013 if absent) through the read path.
const Value& element_of(const Value& vector, const Value& index, Span span) {
    if (vector.kind() == Kind::dictionary) {
        return vm_detail::dictionary_entry(vector, index, span);
    }
    return vector.items()[vector_position(vector, index, span)];
}

// How the address that an addr_field or addr_index pushes is used, which picks
// the path to its place (the Value class comment, vm_value.hpp):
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

// The most instructions address_use reads; a longer right side escapes.
constexpr std::size_t kUseScan = 16;

// Reads the instructions from `next`, the pc after the addr_* op. `depth` counts
// operands from the address up: the rest of the place chain (addr_field, deref,
// and addr_index over its one index operand) keeps the address on top; constants
// and locals push, operators pop; the load or store that ends the chain must
// find the address where it expects it, else the address escapes.
AddressUse address_use(const std::vector<ir::Instruction>& code, std::size_t next) {
    const std::size_t end = std::min(code.size(), next + kUseScan);
    std::size_t depth = 1;
    for (std::size_t at = next; at < end; ++at) {
        switch (code[at].op) {
            case Op::push_unit:
            case Op::push_bool:
            case Op::push_int:
            case Op::push_float:
            case Op::push_string:
            case Op::load_local:
                ++depth;
                break;
            case Op::add:
            case Op::sub:
            case Op::mul:
            case Op::div:
            case Op::rem:
            case Op::bit_and:
            case Op::bit_or:
            case Op::bit_xor:
            case Op::shl:
            case Op::shr:
            case Op::eq:
            case Op::ne:
            case Op::lt:
            case Op::le:
            case Op::gt:
            case Op::ge:
                if (depth < 3) {
                    return AddressUse::escape;
                }
                --depth;
                break;
            case Op::neg:
            case Op::bit_not:
            case Op::logic_not:
                if (depth < 2) {
                    return AddressUse::escape;
                }
                break;
            case Op::addr_field:
            case Op::deref:
                if (depth != 1) {
                    return AddressUse::escape;
                }
                break;
            case Op::addr_index:
                if (depth != 2) {
                    return AddressUse::escape;
                }
                depth = 1;
                break;
            case Op::load:
                return depth == 1 ? AddressUse::read : AddressUse::escape;
            case Op::store:
                return depth == 2 ? AddressUse::write : AddressUse::escape;
            default:
                return AddressUse::escape;
        }
    }
    return AddressUse::escape;
}

// The address of a field (addr_field, unwrap_payload) through the path `use`
// picks. The read path's address may point into a shared cell: only a load
// follows it, so nothing writes through it (const_cast only gives make_address
// its pointer type; the place is never a const object).
Value* field_place(Value& aggregate, std::uint32_t index, AddressUse use) {
    if (use == AddressUse::read) {
        return const_cast<Value*>(&field_of(aggregate, index));
    }
    require_field(aggregate, index);
    std::vector<Value>& items =
        use == AddressUse::write ? aggregate.items_mut() : aggregate.items_pinned();
    return &items[index];
}

// The address of v[i] or d[key] (addr_index), likewise. A dictionary entry's
// reference comes from dictionary_mut() inside dictionary_entry, which leaves the
// cell unshared, so pinning it afterwards moves nothing.
Value* element_place(Value& vector, const Value& index, Span span, AddressUse use) {
    if (use == AddressUse::read) {
        return const_cast<Value*>(&element_of(vector, index, span));
    }
    if (vector.kind() == Kind::dictionary) {
        Value& entry = vm_detail::dictionary_entry(vector, index, span);
        if (use == AddressUse::escape) {
            vector.dictionary_pinned();
        }
        return &entry;
    }
    const std::size_t position = vector_position(vector, index, span);
    std::vector<Value>& items =
        use == AddressUse::write ? vector.items_mut() : vector.items_pinned();
    return &items[position];
}

int exit_code_of(const Value& code) {
    if (code.kind() == Kind::aggregate && code.tag() == ir::kExitSuccessTag) {
        return 0;
    }
    if (code.kind() == Kind::aggregate && code.tag() == ir::kExitFailureTag) {
        return 1;
    }
    fault("entry main must return an ExitCode");
}

}  // namespace

// The Machine (vm_internal.hpp): execute and the run loop are in vm_decode.cpp.
namespace vm_detail {

Diagnostic Machine::report(const vm_detail::Panic& panic) {
    out_.flush();
    Diagnostic diagnostic{panic.code, Severity::panic, panic.message, panic.span, {}, std::nullopt};
    // The spans of a frame index the source of its function: in a linked program
    // (modules M1-3) the module file that holds it (ir::Function::file).
    std::vector<SourceFile> files;
    files.reserve(module_.files.size() + 1);
    for (std::uint32_t index = 0; index <= module_.files.size(); ++index) {
        files.emplace_back(ir::file_path(module_, index), ir::file_text(module_, index));
    }
    const auto source_of = [&](std::size_t depth) -> const SourceFile& {
        return depth == 0 ? files.front() : files[frames_[depth - 1]->function->file];
    };
    const SourceFile& file = source_of(frames_.size());
    if (hooks_.json_panic) {
        // One object, one line: the call stack is its notes, innermost first, one
        // `at <function>` note per frame, the same frames and spans as the text report.
        Diagnostic json = diagnostic;
        for (std::size_t depth = frames_.size(); depth > 0; --depth) {
            const Span where = depth == frames_.size() ? panic.span : frames_[depth]->call_span;
            const SourceFile& frame_file = source_of(depth);
            json.notes.push_back(Note{"at " + frames_[depth - 1]->function->name, where,
                                      &frame_file == &file ? nullptr : &frame_file});
        }
        err_ << render_json(file, {json});
        err_.flush();
        return diagnostic;
    }
    std::string text = render_text(file, {diagnostic});
    // Innermost first: the panic site, then each caller at its call site.
    for (std::size_t depth = frames_.size(); depth > 0; --depth) {
        const Span where = depth == frames_.size() ? panic.span : frames_[depth]->call_span;
        const SourceFile& frame_file = source_of(depth);
        const LineColumn at = frame_file.location(where.start);
        text += "  at " + frames_[depth - 1]->function->name + " " + frame_file.path() + ":" +
                std::to_string(at.line) + ":" + std::to_string(at.column) + "\n";
    }
    err_ << text;
    err_.flush();
    return diagnostic;
}

void Machine::step(const ir::Instruction& in) {
    switch (in.op) {
        case Op::push_unit:
            return push(vm_detail::make_unit());
        case Op::push_bool:
            return push(vm_detail::make_bool(in.integer != 0));
        case Op::push_int:
            return push(in.num == ir::Num::uint64 ? vm_detail::make_unsigned(in.natural)
                                                  : vm_detail::make_signed(in.num, in.integer));
        case Op::push_float:
            return push(vm_detail::make_float(in.real));
        case Op::push_string:
            return push(vm_detail::make_text(in.text));
        case Op::load_local:
        case Op::move_local:
        case Op::bind_local:
        case Op::store_local:
        case Op::addr_local:
            return local_op(in);
        case Op::addr_field:
        case Op::addr_index:
        case Op::deref:
        case Op::load:
        case Op::store:
        case Op::get_field:
        case Op::get_index:
        case Op::pop:
        case Op::dup:
            return place_op(in);
        case Op::add:
        case Op::sub:
        case Op::mul:
        case Op::div:
        case Op::rem:
        case Op::neg:
        case Op::bit_and:
        case Op::bit_or:
        case Op::bit_xor:
        case Op::bit_not:
        case Op::shl:
        case Op::shr:
        case Op::eq:
        case Op::ne:
        case Op::lt:
        case Op::le:
        case Op::gt:
        case Op::ge:
        case Op::logic_not:
            return operator_op(in);
        case Op::jump:
        case Op::jump_if_false:
        case Op::and_then:
        case Op::or_else:
        case Op::scope_begin:
        case Op::scope_end:
        case Op::require:
        case Op::ensure:
        case Op::expect:
            return control_op(in);
        case Op::make_struct:
        case Op::make_variant:
        case Op::make_box:
        case Op::branch_tag:
        case Op::unwrap_payload:
            return aggregate_op(in);
        case Op::call:
            return call(in);
        case Op::call_builtin:
            if (in.builtin >= Builtin::print) {
                return host_builtin(in);  // pops through pop() and top(): frame-bounded
            }
            // run_builtin pops stack_ itself, so its operands are counted against this
            // frame's base first: it never takes a caller's operand (VM-10). A verified
            // function's built-ins were counted at decode (kVerifiedBuiltin).
            if (stack_.size() < frame().stack_base + vm_detail::builtin_operands(in.builtin)) {
                vm_detail::builtin_underflow(in.builtin);
            }
            return vm_detail::run_builtin(in, stack_, module_);
        case Op::ret:
            return ret();
    }
    fault("unknown opcode");
}

void Machine::local_op(const ir::Instruction& in) {
    Frame& current = frame();
    Value& slot = current.locals[in.a];
    switch (in.op) {
        case Op::load_local:
            return push(slot);
        case Op::move_local:
            push(std::move(slot));
            slot = Value{};
            if (track_moved_) {
                current.moved.set(in.a, true);
            }
            return;
        case Op::bind_local:
            if (std::find(current.live.begin(), current.live.end(), in.a) != current.live.end()) {
                fault("local bound twice in one scope");
            }
            slot = pop();
            if (track_moved_) {
                current.moved.set(in.a, false);
            }
            current.live.push_back(in.a);
            return;
        case Op::store_local:
            return store_local(current, in.a);
        case Op::addr_local:
            return push(vm_detail::make_address(&slot));
        default:
            fault("not a local operation");
    }
}

// Assignment to the whole local `slot` (store_local). The counted loop, a run with
// RunHooks::on_destroy set, and a fused store's fallback call it directly; the
// uncounted loop otherwise takes Machine::assign_local or kVerifiedStore
// (vm_decode.cpp).
void Machine::store_local(Frame& current, std::uint32_t slot) {
    Value value = pop();
    if (std::find(current.live.begin(), current.live.end(), slot) != current.live.end()) {
        destroy(current, slot);  // §6.1 step 3: the old value goes first
    }
    current.locals[slot] = std::move(value);
    if (track_moved_) {
        current.moved.set(slot, false);
    }
}

// Stores the AddressUse of each addr_field and addr_index of `function` in the
// target of its slot in `code`, its decoding (decode_first, once per function and
// run). A fused instruction never covers one, so each slot is its plain decoding.
void classify_addresses(const ir::Function& function, std::vector<Decoded>& code) {
    for (std::size_t pc = 0; pc < function.code.size(); ++pc) {
        const Op op = function.code[pc].op;
        if ((op == Op::addr_field || op == Op::addr_index) && code[pc].code == code_of(op)) {
            code[pc].target = static_cast<std::uint32_t>(address_use(function.code, pc + 1));
        }
    }
}

// addr_field and addr_index reach their place through the path classify_addresses
// stored in their slot (read, write, or pinned write): both run loops move pc past
// an instruction before step runs it, so the slot is code[pc - 1]. deref and store
// go through the write path; get_field and get_index through the read path.
void Machine::place_op(const ir::Instruction& in) {
    switch (in.op) {
        case Op::addr_field: {
            const Frame& current = frame();
            const auto use = static_cast<AddressUse>(current.code[current.pc - 1].target);
            Value* place = field_place(target_of(pop()), in.a, use);
            return push(vm_detail::make_address(place));
        }
        case Op::addr_index: {
            const Frame& current = frame();
            const auto use = static_cast<AddressUse>(current.code[current.pc - 1].target);
            const Value index = pop();
            Value* place = element_place(target_of(pop()), index, in.span, use);
            return push(vm_detail::make_address(place));
        }
        case Op::deref:
            return push(vm_detail::make_address(&referent(target_of(pop()))));
        case Op::load:
            return push(target_of(pop()));
        case Op::store: {
            Value value = pop();
            target_of(pop()) = std::move(value);
            return;
        }
        case Op::get_field: {
            const Value value = pop();
            const Value& aggregate = value.kind() == Kind::address ? target_of(value) : value;
            return push(field_of(aggregate, in.a));
        }
        case Op::get_index: {
            const Value index = pop();
            const Value value = pop();
            const Value& vector = value.kind() == Kind::address ? target_of(value) : value;
            return push(element_of(vector, index, in.span));
        }
        case Op::pop:
            pop();
            return;
        case Op::dup:
            return push(top());
        default:
            fault("not a place operation");
    }
}

// The run loop dispatches the binary operators itself; this is the same code.
void Machine::operator_op(const ir::Instruction& in) {
    if (in.op == Op::neg || in.op == Op::bit_not || in.op == Op::logic_not) {
        const Value operand = pop();
        return push(vm_detail::apply_unary(in, operand));
    }
    switch (in.op) {
        case Op::eq:
        case Op::ne:
        case Op::lt:
        case Op::le:
        case Op::gt:
        case Op::ge:
            return comparison(in.op);
        default:
            return binary(in);
    }
}

void Machine::control_op(const ir::Instruction& in) {
    Frame& current = frame();
    switch (in.op) {
        case Op::jump:
            current.pc = in.a;
            return;
        case Op::jump_if_false:
            if (!truth(pop())) {
                current.pc = in.a;
            }
            return;
        case Op::and_then:
        case Op::or_else:
            if (truth(top()) == (in.op == Op::or_else)) {
                current.pc = in.a;  // short circuit: the deciding operand stays
            } else {
                pop();
            }
            return;
        case Op::scope_begin:
            current.scopes.push_back(current.live.size());
            return;
        case Op::scope_end: {
            if (current.scopes.empty()) {
                fault("scope_end without scope_begin");
            }
            const std::size_t first = current.scopes.back();
            current.scopes.pop_back();
            return destroy_from(current, first);
        }
        case Op::require:
            if (!truth(pop())) {
                vm_detail::raise_panic("AZ-P0004", in.span);
            }
            return;
        case Op::ensure:
            if (!truth(pop())) {
                vm_detail::raise_panic("AZ-P0005", in.span);
            }
            return;
        case Op::expect:
            if (!truth(pop())) {
                failed_expect_ = in.span;
            }
            return;
        default:
            fault("not a control operation");
    }
}

void Machine::aggregate_op(const ir::Instruction& in) {
    switch (in.op) {
        case Op::make_struct: {
            if (stack_.size() < frame().stack_base + in.a) {
                fault("make_struct without its fields");
            }
            // The fields move straight from the stack into the struct's cell.
            const auto first = stack_.end() - static_cast<std::ptrdiff_t>(in.a);
            Value made = vm_detail::make_aggregate_from(0, std::span<Value>(first, stack_.end()));
            stack_.erase(first, stack_.end());
            return push(std::move(made));
        }
        case Op::make_variant:
            if (in.b == 1) {
                return push(vm_detail::make_single(in.a, pop()));
            }
            return push(vm_detail::make_aggregate(in.a, {}));
        case Op::make_box:
            return push(vm_detail::make_box(pop()));
        case Op::branch_tag: {
            const Value& value = vm_detail::view(top());
            if (value.kind() != Kind::aggregate || value.tag() >= in.targets.size()) {
                fault("branch_tag on a value without a matching target");
            }
            frame().pc = in.targets[value.tag()];
            return;
        }
        case Op::unwrap_payload: {
            Value value = pop();
            if (value.kind() == Kind::address) {
                // An address into the payload that a binder holds: pinned, like an
                // addr_field whose address escapes.
                return push(vm_detail::make_address(
                    field_place(target_of(value), 0, AddressUse::escape)));
            }
            // The popped value is owned: its payload moves out, or is copied
            // (sharing its cell) when the popped value shares its own cell.
            require_field(value, 0);
            return push(value.take_item(0));
        }
        default:
            fault("not an aggregate operation");
    }
}

void Machine::call(const ir::Instruction& in) {
    if (frames_.size() >= kMaxFrames) {
        vm_detail::raise_panic("AZ-P0009", in.span);
    }
    enter(in.a, in.span);
}

// call at a call site the verifier counted (kVerifiedCall, VM-10): the depth limit as
// call checks it, then enter_frame without the argument count, which the verifier
// proved at this site (at least the callee's param_count operands in this frame).
void Machine::call_verified(const Decoded& in) {
    if (frames_.size() >= kMaxFrames) {
        vm_detail::raise_panic("AZ-P0009", in.source->span);
    }
    enter_frame(decoded(in.a), in.source->span);
}

// The checked entry (execute, and a call site of an unverified function): faults
// unless the operand stack holds the callee's arguments above the caller's base.
void Machine::enter(std::uint32_t index, Span call_span) {
    const FunctionInfo& info = decoded(index);
    const std::size_t floor = frames_.empty() ? 0 : frame().stack_base;
    if (stack_.size() < floor + info.params) {
        fault("call without its arguments");
    }
    enter_frame(info, call_span);
}

// Binds the arguments to fresh parameters (§6.1); requires checks follow in code.
// The Frame is the pooled one of the new depth and the locals are the callee's own
// slots on top of the LocalStack, all unit already: a warm enter allocates nothing
// and writes nothing beyond the callee's locals. The arguments move from the operand
// stack into the first slots: they cannot stay where they are, because stack_ is a
// vector that reallocates as it grows (and run_builtin works on it), while a local's
// address must stay valid for the whole call. The function's code and constants are
// one load once it was decoded on its first enter in the run (decode_first); the
// moved flags are reset only when on_destroy is set (track_moved_, VM-10). Last,
// stack_ gets room for the function's max_depth operands above the new base (0 unless
// its verified codes run): one capacity test per call instead of one per push, and
// stack_ never shrinks, so the room holds until the frame returns. It at least
// doubles, so a deep recursion reallocates a logarithmic number of times.
void Machine::enter_frame(const FunctionInfo& info, Span call_span) {
    if (frames_.size() == frame_pool_.size()) {
        frame_pool_.push_back(std::make_unique<Frame>());
    }
    Frame& next = *frame_pool_[frames_.size()];
    next.function = info.function;
    next.code = info.code;
    next.pc = 0;
    next.local_count = info.locals;
    next.call_span = call_span;
    const LocalStack::Region region = locals_.take(info.locals, next.mark);
    next.locals = region.locals;
    next.live.reset(region.live);
    if (track_moved_) {
        next.moved.reset(info.locals);
    }
    next.scopes.clear();  // a return inside a block leaves its scopes open
    const std::size_t first = stack_.size() - info.params;
    for (std::uint32_t i = 0; i < info.params; ++i) {
        vm_detail::overwrite(next.locals[i], std::move(stack_[first + i]));  // a unit slot
        next.live.push_back(i);
    }
    stack_.erase(stack_.begin() + static_cast<std::ptrdiff_t>(first), stack_.end());
    const std::size_t room = first + info.max_depth;
    if (stack_.capacity() < room) [[unlikely]] {
        stack_.reserve(std::max(room, 2 * stack_.capacity()));
    }
    next.stack_base = first;
    frames_.push_back(&next);
}

void Machine::ret() {
    leave(pop());
}

// The ensures checks already ran in code; now every live local goes (§6.5). Only an
// on_destroy hook observes that, so only then does each live local go through
// destroy, newest first; either way give destroys every value of the frame's slots,
// the ones never bound (store_local) too. The Frame stays in frame_pool_ for the
// next call at its depth; reusing it and its slots is safe only because it already
// returned: no address into its locals can outlive the call (AZ-E0606: no call
// result holds a reference). `result` is the popped operand: ret pops it with the
// underflow test, kVerifiedRet without (VM-10).
void Machine::leave(Value result) {
    Frame& current = frame();
    if (track_moved_) {  // on_destroy is set
        destroy_from(current, 0);
    }
    stack_.erase(stack_.begin() + static_cast<std::ptrdiff_t>(current.stack_base), stack_.end());
    locals_.give(current.locals, current.local_count, current.mark);
    frames_.pop_back();
    if (frames_.empty()) {
        finished_ = std::move(result);
    } else {
        push(std::move(result));
    }
}

// The event decides on the moved flag, which exists only with on_destroy set.
void Machine::destroy(Frame& current, std::uint32_t slot) {
    if (track_moved_ && !current.moved.test(slot)) {
        hooks_.on_destroy(
            DestroyEvent{current.function->name, current.function->locals[slot].name});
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

}  // namespace vm_detail

namespace {

using vm_detail::Machine;

void require_valid(const ir::Module& module) {
    if (auto problem = ir::verify(module)) {
        throw std::invalid_argument("azri vm: invalid IR module: " + *problem);
    }
}

}  // namespace

RunResult run_module(const ir::Module& module, std::span<const std::string_view> args,
                     std::ostream& out, std::ostream& err, const RunHooks& hooks) {
    require_valid(module);
    if (!module.entry) {
        throw std::invalid_argument("azri vm: the module has no entry function");
    }
    // Cells are recycled for the run (vm_value.hpp); declared first, so the lists
    // are drained only after the machine and every value of the run are gone.
    const vm_detail::CellRecycling recycling;
    Machine machine(module, args, out, err, hooks);
    try {
        const Value code = machine.execute(*module.entry);
        out.flush();
        return RunResult{exit_code_of(code), std::nullopt};
    } catch (const vm_detail::Panic& panic) {
        return RunResult{kPanicExit, machine.report(panic)};
    } catch (const vm_detail::Exit& stop) {
        // §6.1: the program's own exit code, after everything it printed.
        out.flush();
        err.flush();
        return RunResult{stop.code, std::nullopt};
    }
}

TestCaseResult run_test_case(const ir::Module& module, std::size_t case_index,
                             std::ostream& out, std::ostream& err, const RunHooks& hooks) {
    require_valid(module);
    if (case_index >= module.tests.size()) {
        throw std::out_of_range("azri vm: test case index out of range");
    }
    const vm_detail::CellRecycling recycling;  // outlives the machine and its values
    Machine machine(module, {}, out, err, hooks);
    try {
        machine.execute(module.tests[case_index].function);
    } catch (const vm_detail::Panic& panic) {
        return TestCaseResult{TestStatus::panicked, std::nullopt, machine.report(panic)};
    } catch (const vm_detail::Exit&) {
        // `exit` needs `process`, which a test case may not use (§5.3, AZ-E0501).
        throw std::logic_error("azri vm: exit inside a test case");
    }
    out.flush();
    if (machine.failed_expect()) {
        const Span failure = *machine.failed_expect();
        return TestCaseResult{TestStatus::failed, failure, std::nullopt};
    }
    return TestCaseResult{TestStatus::passed, std::nullopt, std::nullopt};
}

}  // namespace azri
