#include "azri/vm.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>

#include "azri/vm_internal.hpp"

// The execution engine: locals, contracts, run_module and run_test_case, the counted
// run loop (run<true>, VM-16 moved it here) and the ir-level semantics of every
// instruction the uncounted run loop (vm_decode.cpp) does not run itself. Frames,
// calls, returns, destruction and the panic report are in vm_frames.cpp; values_equal
// and values_less in vm_collections.cpp; the host built-ins (streams, files, args, panic,
// exit, stdin) in vm_files.cpp.
namespace azri {

namespace {

using vm_detail::fault;
using vm_detail::Value;
using Kind = Value::Kind;
using ir::Builtin;
using ir::Op;

constexpr int kPanicExit = 4;  // reference §8.2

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

// How the address that an addr_field or addr_index pushes is used (read, write or
// escape), which picks the path to its place: AddressUse, in vm_decode.hpp since VM-16
// so the run loop's place operations pick the same path.
using vm_detail::AddressUse;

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

// The Machine (vm_internal.hpp): execute and the run loop are in vm_decode.cpp, the
// calls, returns, destruction and the panic report in vm_frames.cpp.
namespace vm_detail {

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
            // The built-in reads its operands where they lie, so they are counted against
            // this frame's base first: it never takes a caller's operand (VM-10). A
            // verified function's built-ins were counted at decode (kVerifiedBuiltin).
            if (stack_.size() < frame().stack_base + vm_detail::builtin_operands(in.builtin)) {
                vm_detail::builtin_underflow(in.builtin);
            }
            return value_builtin(in);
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
            if (current.live.contains(in.a)) {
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
    if (current.live.contains(slot)) {
        destroy(current, slot);  // §6.1 step 3: the old value goes first
    }
    current.locals[slot] = std::move(value);
    if (track_moved_) {
        current.moved.set(slot, false);
    }
}

// Stores the AddressUse of each addr_field and addr_index of `function` in the
// target of its slot in `code`, its decoding (decode_first, once per function and
// run). Only a fused place chain (VM-16) covers an addr_field: the chain gets the use
// of that addr_field (at pc + 1 or pc + 2), unchanged, and kRefFieldAddr the code of
// it; the covered slot keeps its plain decoding and is classified as before, for the
// plain path a declined chain runs. A load right after the addr_field makes the use
// read, so the fused loads always get read, the path they take.
void classify_addresses(const ir::Function& function, std::vector<Decoded>& code) {
    for (std::size_t pc = 0; pc < function.code.size(); ++pc) {
        const Op op = function.code[pc].op;
        Decoded& slot = code[pc];
        if ((op == Op::addr_field || op == Op::addr_index) && slot.code == code_of(op)) {
            slot.target = static_cast<std::uint32_t>(address_use(function.code, pc + 1));
        } else if (slot.code == kRefFieldLoad || slot.code == kLocalFieldLoad ||
                   slot.code == kRefFieldAddr) {
            const std::size_t field = pc + (slot.code == kLocalFieldLoad ? 1 : 2);
            slot.target = static_cast<std::uint32_t>(address_use(function.code, field + 1));
            if (slot.code == kRefFieldAddr) {
                slot.code = static_cast<Code>(kRefFieldAddr + slot.target);
            }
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
            const auto use = static_cast<AddressUse>(current.code()[current.pc - 1].target);
            Value* place = field_place(target_of(pop()), in.a, use);
            return push(vm_detail::make_address(place));
        }
        case Op::addr_index: {
            const Frame& current = frame();
            const auto use = static_cast<AddressUse>(current.code()[current.pc - 1].target);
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

// The run loop dispatches the binary operators itself; this is the same code. A unary
// operand is handed over (moved), so an unshared Int256 or UInt256 takes -x or ~x in
// its own cell (wide_unary).
void Machine::operator_op(const ir::Instruction& in) {
    if (in.op == Op::neg || in.op == Op::bit_not || in.op == Op::logic_not) {
        Value operand = pop();
        return push(vm_detail::apply_unary(in, std::move(operand)));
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
            // The fields move straight from the stack into the struct's cell (struct_of,
            // as kVerifiedStruct makes it, VM-17).
            Value made = vm_detail::struct_of(stack_.last(in.a), in.a);
            stack_.drop(in.a);  // the moved-from units
            return push(std::move(made));
        }
        case Op::make_variant:  // as kVerifiedVariant and kVerifiedTag make it (VM-17)
            if (in.b == 1) {
                return push(vm_detail::variant_of(in.a, pop()));
            }
            return push(vm_detail::make_aggregate_from(in.a, {}));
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
            // The popped value is owned: its payload moves out, or is copied (sharing its
            // cell) when the popped value shares its own cell (unwrap_owned, VM-17).
            if (!vm_detail::unwrap_owned(value)) {
                require_field(value, 0);  // faults: no payload
            }
            return push(std::move(value));
        }
        default:
            fault("not an aggregate operation");
    }
}

void ran_past(const Frame& current) {
    fault("function '" + current.function().name + "' ran past its last instruction");
}

// Before each instruction of the counted loop, in the order the checks always
// ran: running past the code faults first, then the step limit (AZ-P0010 at the
// instruction that would pass it), then the step and its flow record. The code is
// decoded without fusion here, so a step is one ir instruction.
void Machine::count(const Frame& current) {
    const Decoded& in = current.code()[current.pc];
    if (in.code == kTrap) {
        ran_past(current);
    }
    if (hooks_.step_limit != 0 && steps_ == hooks_.step_limit) {
        panic_at("AZ-P0010", in.source->span);  // the next one would pass the limit
    }
    ++steps_;
    if (hooks_.flow != nullptr) {
        hooks_.flow->record(current.function(), depth_, *in.source);
    }
}

// The counted loop (RunHooks::step_limit or RunHooks::flow set), as before VM-8: the
// code is decoded without fusion, count runs before each instruction, pc lives in the
// Frame and every operator and store_local runs its generic helper. One flat switch
// over the compact opcodes; the cold ones run their ir instruction through step. pc
// moves past an instruction before it runs (a call returns to the next one). Only ret
// and expect can end the run, so only they test for its end. Here since VM-16, which
// moved it out of vm_decode.cpp unchanged; it runs no fused place chain, so the flow
// counts stay those of the plain code.
template <>
void Machine::run<true>() {
    for (;;) {
        Frame& current = frame();
        const Decoded& in = current.code()[current.pc];
        count(current);
        ++current.pc;
        switch (in.code) {
            case code_of(Op::push_unit):
                push(make_unit());
                break;
            case code_of(Op::push_bool):
                push(make_bool(in.imm != 0));
                break;
            case code_of(Op::push_int):
                push(constant(in));
                break;
            case kPushWide:  // an Int256 or UInt256 constant: one more reference
                push(wide_constant(in));
                break;
            case code_of(Op::load_local):
                stack_.push(current.locals[in.a]);  // one copy, no temporary
                break;
            case code_of(Op::store_local):
                store_local(current, in.a);
                break;
            case code_of(Op::pop):
                pop();
                break;
            case code_of(Op::add):
            case code_of(Op::sub):
            case code_of(Op::mul):
            case code_of(Op::div):
            case code_of(Op::rem):
            case code_of(Op::bit_and):
            case code_of(Op::bit_or):
            case code_of(Op::bit_xor):
            case code_of(Op::shl):
            case code_of(Op::shr):
                binary(*in.source);
                break;
            case code_of(Op::eq):
            case code_of(Op::ne):
            case code_of(Op::lt):
            case code_of(Op::le):
            case code_of(Op::gt):
            case code_of(Op::ge):
                comparison(in.op);
                break;
            case code_of(Op::jump):
                current.pc = in.a;
                break;
            case code_of(Op::jump_if_false):
                if (!truth(pop())) {
                    current.pc = in.a;
                }
                break;
            case code_of(Op::call):
                call(*in.source);
                break;
            case code_of(Op::ret):
                ret();
                if (depth_ == 0) {
                    return;
                }
                break;
            case code_of(Op::expect):
                step(*in.source);
                if (failed_expect_) {
                    return;
                }
                break;
            case kTrap:
                ran_past(current);
                break;
            default:
                step(*in.source);
                break;
        }
    }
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
