#include "azri/vm.hpp"

#include <algorithm>
#include <iterator>
#include <stdexcept>
#include <utility>

// The execution engine: frames, locals and destruction, control flow, calls,
// contracts, host built-ins (streams, files, args, panic) and the panic report.
namespace azri {

namespace vm_detail {

bool values_equal(const Value& left, const Value& right) {
    if (left.kind() != right.kind()) {
        return false;
    }
    switch (left.kind()) {
        case Value::Kind::unit:
            return true;
        case Value::Kind::boolean:
            return left.flag() == right.flag();
        case Value::Kind::int32:
        case Value::Kind::int64:
            return left.integer() == right.integer();
        case Value::Kind::uint64:
            return left.natural() == right.natural();
        case Value::Kind::float64:
            return left.real() == right.real();  // NaN is unequal (§6.2)
        case Value::Kind::string:
            return left.text() == right.text();
        case Value::Kind::aggregate:
        case Value::Kind::vector: {
            const std::vector<Value>& a = left.items();
            const std::vector<Value>& b = right.items();
            return left.tag() == right.tag() &&
                   std::equal(a.begin(), a.end(), b.begin(), b.end(), values_equal);
        }
        case Value::Kind::address:  // Ref/Mut compare the places' values (§4.2)
            if (left.target() == nullptr || right.target() == nullptr) {
                return left.target() == right.target();
            }
            return values_equal(*left.target(), *right.target());
        case Value::Kind::box:  // Own/Shared compare the boxed values (§4.2)
            return values_equal(left.boxed(), right.boxed());
        case Value::Kind::dictionary:
            return dictionaries_equal(left, right);
    }
    return false;
}

bool values_less(const Value& left, const Value& right) {
    if (left.kind() != right.kind()) {
        fault("ordering between different types");
    }
    switch (left.kind()) {
        case Value::Kind::int32:
        case Value::Kind::int64:
            return left.integer() < right.integer();
        case Value::Kind::uint64:
            return left.natural() < right.natural();
        case Value::Kind::float64:
            return left.real() < right.real();
        case Value::Kind::string:
            return left.text() < right.text();  // char_traits<char> compares bytes as unsigned
        default:
            fault("ordering on a type without it");
    }
}

}  // namespace vm_detail

namespace {

using vm_detail::fault;
using vm_detail::Value;
using Kind = Value::Kind;
using ir::Builtin;
using ir::Op;

constexpr std::size_t kMaxFrames = 10000;  // reference §6.1
constexpr int kPanicExit = 4;              // reference §8.2
constexpr std::int64_t kMaxExitCode = 255;  // `exit(code:)`, reference §6.1

// read_text_file and write_text_file are in vm_files.cpp.

bool truth(const Value& value) {
    if (value.kind() != Kind::boolean) {
        fault("Bool operand expected");
    }
    return value.flag();
}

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

// A field through the read path (field_of) and the write path (field).
const Value& field_of(const Value& aggregate, std::uint32_t index) {
    require_field(aggregate, index);
    return aggregate.items()[index];
}

Value& field(Value& aggregate, std::uint32_t index) {
    require_field(aggregate, index);
    return aggregate.items_mut()[index];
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

// v[i] or d[key] (AZ-P0013 if absent) through the read path (element_of) and
// the write path (element).
const Value& element_of(const Value& vector, const Value& index, Span span) {
    if (vector.kind() == Kind::dictionary) {
        return vm_detail::dictionary_entry(vector, index, span);
    }
    return vector.items()[vector_position(vector, index, span)];
}

Value& element(Value& vector, const Value& index, Span span) {
    if (vector.kind() == Kind::dictionary) {
        return vm_detail::dictionary_entry(vector, index, span);
    }
    return vector.items_mut()[vector_position(vector, index, span)];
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

// The runtime moved flags of a frame's locals (§6.5), one bit per local in 64-bit
// words. Every reader and writer of a moved flag goes through test and set.
class MovedBits {
public:
    // `count` flags, all false: a word fill that keeps the vector's capacity.
    void reset(std::size_t count) {
        words_.assign((count + kBits - 1) / kBits, std::uint64_t{0});
    }
    bool test(std::uint32_t slot) const {
        return ((words_[slot / kBits] >> (slot % kBits)) & 1U) != 0;
    }
    void set(std::uint32_t slot, bool value) {
        const std::uint64_t bit = std::uint64_t{1} << (slot % kBits);
        std::uint64_t& word = words_[slot / kBits];
        word = value ? (word | bit) : (word & ~bit);
    }

private:
    static constexpr std::size_t kBits = 64;
    std::vector<std::uint64_t> words_;
};

struct Frame {
    const ir::Function* function = nullptr;
    std::size_t pc = 0;
    std::vector<Value> locals;  // sized in enter, cleared in ret: never resized while live
    MovedBits moved;            // runtime moved flags (§6.5)
    std::vector<std::uint32_t> live;   // bound locals in binding order
    std::vector<std::size_t> scopes;   // live.size() at each open scope_begin
    std::size_t stack_base = 0;        // operand stack height at entry
    Span call_span{};                  // the call site in the caller
};

class Machine {
public:
    Machine(const ir::Module& module, std::span<const std::string_view> args,
            std::ostream& out, std::ostream& err, const RunHooks& hooks)
        : module_(module), args_(args), out_(out), err_(err), hooks_(hooks) {}

    // Runs a function without parameters until it returns or an expect fails.
    Value execute(std::uint32_t function);

    const std::optional<Span>& failed_expect() const { return failed_expect_; }

    // Reference §6.3: flush stdout, then one report on stderr.
    Diagnostic report(const vm_detail::Panic& panic);

private:
    void step(const ir::Instruction& in);
    void local_op(const ir::Instruction& in);
    void place_op(const ir::Instruction& in);
    void operator_op(const ir::Instruction& in);
    void control_op(const ir::Instruction& in);
    void aggregate_op(const ir::Instruction& in);
    void host_builtin(const ir::Instruction& in);
    void call(const ir::Instruction& in);
    void enter(const ir::Function& function, Span call_span);
    void ret();
    void destroy(Frame& frame, std::uint32_t slot);
    void destroy_from(Frame& frame, std::size_t first);
    Value pop();
    Value& top();
    void push(Value value) { stack_.push_back(std::move(value)); }
    Frame& frame() { return *frames_.back(); }

    const ir::Module& module_;
    std::span<const std::string_view> args_;
    std::ostream& out_;
    std::ostream& err_;
    const RunHooks& hooks_;
    // The live call stack only (report() and AZ-P0009 read it); explicit, never the C++ stack.
    std::vector<std::unique_ptr<Frame>> frames_;
    // Frames that returned, kept for enter to reuse; at most kMaxFrames (ret).
    std::vector<std::unique_ptr<Frame>> free_frames_;
    std::vector<Value> stack_;
    std::optional<Value> finished_;
    std::optional<Span> failed_expect_;
    std::uint64_t steps_ = 0;  // instructions executed, for RunHooks::step_limit
    bool stdin_read_ = false;  // a `read_stdin()` already ran
};

Value Machine::execute(std::uint32_t function) {
    enter(module_.functions[function], Span{0, 0});
    VmFlow* const flow = hooks_.flow;  // null: the one extra test per instruction
    while (!finished_ && !failed_expect_) {
        Frame& current = frame();
        if (current.pc >= current.function->code.size()) {
            fault("function '" + current.function->name + "' ran past its last instruction");
        }
        const ir::Instruction& in = current.function->code[current.pc];
        if (hooks_.step_limit != 0 && steps_ == hooks_.step_limit) {
            vm_detail::raise_panic("AZ-P0010", in.span);  // the next one would pass the limit
        }
        ++steps_;
        ++current.pc;
        if (flow != nullptr) {
            flow->record(*current.function, frames_.size(), in);
        }
        step(in);
    }
    if (finished_) {
        return std::move(*finished_);
    }
    return Value{};
}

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
            return push(vm_detail::make_string(in.text));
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
                return host_builtin(in);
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
            current.moved.set(in.a, true);
            return;
        case Op::bind_local:
            if (std::find(current.live.begin(), current.live.end(), in.a) != current.live.end()) {
                fault("local bound twice in one scope");
            }
            slot = pop();
            current.moved.set(in.a, false);
            current.live.push_back(in.a);
            return;
        case Op::store_local: {
            Value value = pop();
            if (std::find(current.live.begin(), current.live.end(), in.a) != current.live.end()) {
                destroy(current, in.a);  // §6.1 step 3: the old value goes first
            }
            slot = std::move(value);
            current.moved.set(in.a, false);
            return;
        }
        case Op::addr_local:
            return push(vm_detail::make_address(&slot));
        default:
            fault("not a local operation");
    }
}

// addr_field, addr_index, deref and store reach their place through the write
// path; get_field and get_index read through the read path.
void Machine::place_op(const ir::Instruction& in) {
    switch (in.op) {
        case Op::addr_field:
            return push(vm_detail::make_address(&field(target_of(pop()), in.a)));
        case Op::addr_index: {
            const Value index = pop();
            return push(vm_detail::make_address(&element(target_of(pop()), index, in.span)));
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

void Machine::operator_op(const ir::Instruction& in) {
    if (in.op == Op::neg || in.op == Op::bit_not || in.op == Op::logic_not) {
        const Value operand = pop();
        return push(vm_detail::apply_unary(in, operand));
    }
    const Value right = pop();
    const Value left = pop();
    switch (in.op) {
        case Op::eq:
            return push(vm_detail::make_bool(vm_detail::values_equal(left, right)));
        case Op::ne:
            return push(vm_detail::make_bool(!vm_detail::values_equal(left, right)));
        case Op::lt:
            return push(vm_detail::make_bool(vm_detail::values_less(left, right)));
        case Op::le:
            return push(vm_detail::make_bool(vm_detail::values_less(left, right) ||
                                             vm_detail::values_equal(left, right)));
        case Op::gt:
            return push(vm_detail::make_bool(vm_detail::values_less(right, left)));
        case Op::ge:
            return push(vm_detail::make_bool(vm_detail::values_less(right, left) ||
                                             vm_detail::values_equal(left, right)));
        default:
            return push(vm_detail::apply_binary(in, left, right));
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
            const auto first = stack_.end() - static_cast<std::ptrdiff_t>(in.a);
            std::vector<Value> fields(std::make_move_iterator(first),
                                      std::make_move_iterator(stack_.end()));
            stack_.erase(first, stack_.end());
            return push(vm_detail::make_aggregate(0, std::move(fields)));
        }
        case Op::make_variant: {
            std::vector<Value> payload;
            if (in.b == 1) {
                payload.push_back(pop());
            }
            return push(vm_detail::make_aggregate(in.a, std::move(payload)));
        }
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
                // An address into the payload: the write path, like addr_field.
                return push(vm_detail::make_address(&field(target_of(value), 0)));
            }
            return push(std::move(field(value, 0)));  // the popped value is owned
        }
        default:
            fault("not an aggregate operation");
    }
}

void Machine::host_builtin(const ir::Instruction& in) {
    switch (in.builtin) {
        case Builtin::print:
        case Builtin::print_error: {
            const Value text = pop();
            (in.builtin == Builtin::print ? out_ : err_) << vm_detail::view(text).text() << '\n';
            return push(vm_detail::make_unit());
        }
        case Builtin::read_text_file: {
            const Value path = pop();
            return push(vm_detail::read_text_file(vm_detail::view(path).text()));
        }
        case Builtin::write_text_file: {
            const Value text = pop();
            const Value path = pop();
            return push(vm_detail::write_text_file(vm_detail::view(path).text(),
                                                   vm_detail::view(text).text()));
        }
        case Builtin::args: {
            std::vector<Value> list;
            list.reserve(args_.size());
            for (const std::string_view arg : args_) {
                list.push_back(vm_detail::make_string(std::string(arg)));
            }
            return push(vm_detail::make_vector(std::move(list)));
        }
        case Builtin::panic: {
            const Value message = pop();
            throw vm_detail::Panic{"AZ-P0006", vm_detail::view(message).text(), in.span};
        }
        case Builtin::exit: {
            const Value& code = vm_detail::view(top());
            if (code.kind() != Kind::int32) {
                fault("exit needs an Int32 code");
            }
            if (code.integer() < 0 || code.integer() > kMaxExitCode) {
                vm_detail::raise_panic("AZ-P0014", in.span);
            }
            throw vm_detail::Exit{static_cast<int>(code.integer())};
        }
        case Builtin::read_stdin: {
            // Only the first call reads the input; a later one, or a run without a
            // reader (a test case, an embedding), reads an empty one (§4.6).
            std::optional<std::string> bytes = std::string();
            if (!std::exchange(stdin_read_, true) && hooks_.read_stdin) {
                bytes = hooks_.read_stdin();
            }
            return push(vm_detail::stdin_result(std::move(bytes)));
        }
        default:
            fault("not a host built-in");
    }
}

void Machine::call(const ir::Instruction& in) {
    if (frames_.size() >= kMaxFrames) {
        vm_detail::raise_panic("AZ-P0009", in.span);
    }
    enter(module_.functions[in.a], in.span);
}

// Binds the arguments to fresh parameters (§6.1); requires checks follow in code.
// The Frame is one ret kept in free_frames_ when there is one, else a new one;
// either way every field is reset and the vectors keep their capacity. locals is
// sized here and cleared only in ret, after the frame returned, so it is never
// resized while the frame is live and the addresses addr_local produces stay
// valid for the whole call.
void Machine::enter(const ir::Function& function, Span call_span) {
    const std::size_t floor = frames_.empty() ? 0 : frame().stack_base;
    if (stack_.size() < floor + function.param_count) {
        fault("call without its arguments");
    }
    std::unique_ptr<Frame> next;
    if (free_frames_.empty()) {
        next = std::make_unique<Frame>();
    } else {
        next = std::move(free_frames_.back());
        free_frames_.pop_back();
    }
    next->function = &function;
    next->pc = 0;
    next->call_span = call_span;
    next->locals.resize(function.locals.size());  // empty since ret, so all unit
    next->moved.reset(function.locals.size());
    next->live.clear();
    next->scopes.clear();  // a return inside a block leaves its scopes open
    const std::size_t first = stack_.size() - function.param_count;
    for (std::uint32_t i = 0; i < function.param_count; ++i) {
        next->locals[i] = std::move(stack_[first + i]);
        next->live.push_back(i);
    }
    stack_.resize(first);
    next->stack_base = first;
    frames_.push_back(std::move(next));
}

// The ensures checks already ran in code; now every live local goes (§6.5).
// The returned Frame goes to free_frames_ (at most kMaxFrames) for a later enter.
// Reusing it is safe only because it already returned: no address into its locals
// can outlive the call (AZ-E0606: no call result holds a reference).
void Machine::ret() {
    Value result = pop();
    Frame& current = frame();
    destroy_from(current, 0);
    stack_.resize(current.stack_base);
    current.locals.clear();  // values never bound (store_local) go here, as before
    if (free_frames_.size() < kMaxFrames) {
        free_frames_.push_back(std::move(frames_.back()));
    }
    frames_.pop_back();
    if (frames_.empty()) {
        finished_ = std::move(result);
    } else {
        push(std::move(result));
    }
}

void Machine::destroy(Frame& current, std::uint32_t slot) {
    if (!current.moved.test(slot) && hooks_.on_destroy) {
        hooks_.on_destroy(
            DestroyEvent{current.function->name, current.function->locals[slot].name});
    }
    current.locals[slot] = Value{};
    current.moved.set(slot, false);
}

// Destroys the locals bound since live index `first`, newest first (§6.5).
void Machine::destroy_from(Frame& current, std::size_t first) {
    while (current.live.size() > first) {
        const std::uint32_t slot = current.live.back();
        current.live.pop_back();
        destroy(current, slot);
    }
}

Value Machine::pop() {
    if (frames_.empty() || stack_.size() <= frame().stack_base) {
        fault("operand stack underflow");
    }
    Value value = std::move(stack_.back());
    stack_.pop_back();
    return value;
}

Value& Machine::top() {
    if (frames_.empty() || stack_.size() <= frame().stack_base) {
        fault("operand stack underflow");
    }
    return stack_.back();
}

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
