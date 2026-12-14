#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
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
    const Decoded* code = nullptr;  // the decoded function: one slot per pc, then the trap
    std::size_t pc = 0;
    std::vector<Value> locals;  // sized in enter, cleared in ret: never resized while live
    MovedBits moved;            // runtime moved flags (§6.5)
    std::vector<std::uint32_t> live;   // bound locals in binding order
    std::vector<std::size_t> scopes;   // live.size() at each open scope_begin
    std::size_t stack_base = 0;        // operand stack height at entry
    Span call_span{};                  // the call site in the caller
};

inline bool truth(const Value& value) {
    if (value.kind() != Value::Kind::boolean) {
        fault("Bool operand expected");
    }
    return value.flag();
}

class Machine {
public:
    // fuse_: fused decoding only when nothing counts ir instructions (VM-5).
    Machine(const ir::Module& module, std::span<const std::string_view> args,
            std::ostream& out, std::ostream& err, const RunHooks& hooks)
        : module_(module),
          args_(args),
          out_(out),
          err_(err),
          hooks_(hooks),
          fuse_(hooks.step_limit == 0 && hooks.flow == nullptr),
          decoded_(module.functions.size()) {}

    // Runs a function without parameters until it returns or an expect fails.
    // In vm_decode.cpp.
    Value execute(std::uint32_t function);

    const std::optional<Span>& failed_expect() const { return failed_expect_; }

    // Reference §6.3: flush stdout, then one report on stderr.
    Diagnostic report(const Panic& panic);

private:
    // The run loop (vm_decode.cpp): kCounted checks the step limit and records
    // RunHooks::flow before each instruction; the other loop tests neither.
    template <bool kCounted>
    void run();
    void count(const Frame& current);
    void local_const_op(Frame& current, const Decoded& in);
    const Decoded* decoded(std::uint32_t function);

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
    // The decoded code per function index, filled when enter first meets it and kept
    // for the run: bounded by module_.functions.size() entries, never resized, so a
    // Frame's code pointer stays valid. An empty entry is not decoded yet (a decoded
    // one always holds the trap).
    std::vector<std::vector<Decoded>> decoded_;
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

}  // namespace azri::vm_detail
