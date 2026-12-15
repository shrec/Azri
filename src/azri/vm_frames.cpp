#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "azri/vm.hpp"
#include "azri/vm_internal.hpp"

// The frames of the Machine (VM-15, moved out of vm.cpp): the checked calls and returns,
// the rare parts of enter and leave (a Frame made at a new depth, the moved flags, the
// on_destroy events, a LocalStack chunk change, a scope stack's growth), destruction,
// the vector forms of the value-level built-ins and the panic report. The fast paths of
// every call and return are inline in vm_internal.hpp (enter_frame, leave,
// leave_verified), as is value_builtin.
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

}  // namespace azri::vm_detail
