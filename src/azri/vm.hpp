#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "azri/diag.hpp"
#include "azri/ir.hpp"
#include "azri/source.hpp"

// Bytecode VM for ir::Module (reference §6). It depends on no parser or AST
// header, so the JIT and native phases can reuse it.
namespace azri {

// exit_code: 0 for ExitCode.Success, 1 for ExitCode.Failure, `c` after
// `exit(code: c)`, 4 after a panic (reference §6.1, §8.2). `panic` is the
// structured panic diagnostic.
struct RunResult {
    int exit_code;
    std::optional<Diagnostic> panic;
};

// One destruction of a live, not moved local (reference §6.5): at the end of its
// block, at a return, or when an assignment to the whole local replaces it.
struct DestroyEvent {
    std::string_view function;
    std::string_view local;
};

// Observation points and limits for tools and tests, and the standard input.
// json_panic: write the panic report as one JSON object on one line (`--json`,
// reference §6.3) instead of the text report.
// step_limit: 0 is unlimited (the CLI); otherwise executing more than this many
// VM instructions panics with AZ-P0010 `step limit exceeded` (reference §7.5).
// read_stdin: what the program's first `read_stdin()` reads (reference §4.6): the
// whole standard input, or nullopt when reading it failed. Empty, the default, is an
// empty standard input. `azri run` installs read_process_stdin, the `azri mcp` run
// tool its `stdin` text; the VM calls it at most once per run.
struct RunHooks {
    std::function<void(const DestroyEvent&)> on_destroy;
    bool json_panic = false;
    std::uint64_t step_limit = 0;
    std::function<std::optional<std::string>()> read_stdin;
};

// This process's whole standard input, its bytes unchanged: on Windows stdin is put
// in binary mode first, so CRLF stays CRLF and Ctrl-Z is data. A missing or closed
// standard input reads as empty; nullopt when reading fails. In vm_files.cpp.
std::optional<std::string> read_process_stdin();

// Executes `entry main` (reference §6). Program output goes to `out` (print) and
// `err` (print_error, panic report). A panic flushes `out`, writes the §6.3
// report to `err` and returns exit code 4. Throws std::invalid_argument for a
// module that fails ir::verify or has no entry, and std::logic_error for a
// malformed instruction sequence (an internal compiler error).
RunResult run_module(const ir::Module& module, std::span<const std::string_view> args,
                     std::ostream& out, std::ostream& err, const RunHooks& hooks = {});

enum class TestStatus { passed, failed, panicked };

// failure: the span of the first `expect` that was false; the case stops
// there. panic: set when the case panicked (the report is already on `err`;
// under `azri test` a panic aborts the whole run, reference §6.3).
struct TestCaseResult {
    TestStatus status;
    std::optional<Span> failure;
    std::optional<Diagnostic> panic;
};

// Runs module.tests[case_index] for `azri test`; args() is empty there.
// Throws std::out_of_range for a bad index, std::invalid_argument for a module
// that fails ir::verify.
TestCaseResult run_test_case(const ir::Module& module, std::size_t case_index,
                             std::ostream& out, std::ostream& err,
                             const RunHooks& hooks = {});

// Shared by vm.cpp and vm_builtins.cpp; not part of the public contract.
namespace vm_detail {

struct Value {
    enum class Kind : std::uint8_t {
        unit,
        boolean,
        int32,
        int64,
        uint64,
        float64,
        string,
        aggregate,  // struct, enum, Option, Result, ExitCode, IoError
        vector,
        address,    // Ref<T>, Mut<T>, and addresses produced by addr_*
        box,        // Own<T>, Shared<T>
        dictionary,  // Dictionary<K, V>, see vm_collections.cpp
    };

    Kind kind = Kind::unit;
    bool flag = false;           // boolean
    std::int64_t integer = 0;    // int32, int64
    std::uint64_t natural = 0;   // uint64; a dictionary's live entry count
    double real = 0.0;           // float64
    std::uint32_t tag = 0;       // aggregate variant
    std::string text;            // string
    // aggregate fields or payload, vector elements; a dictionary's entries as
    // key, value pairs in insertion order (a removed entry's key is unit)
    std::vector<Value> items;
    Value* target = nullptr;     // address
    std::shared_ptr<Value> box;  // box
    // A dictionary's hash index: 0 is an empty slot, n is entry n - 1. It is
    // copied with the value, like `items`, so a copy never shares it.
    std::vector<std::uint32_t> slots;
};

inline Value make_unit() {
    return Value{};
}

inline Value make_bool(bool value) {
    Value out;
    out.kind = Value::Kind::boolean;
    out.flag = value;
    return out;
}

inline Value make_signed(ir::Num num, std::int64_t value) {
    Value out;
    out.kind = num == ir::Num::int32 ? Value::Kind::int32 : Value::Kind::int64;
    out.integer = value;
    return out;
}

inline Value make_unsigned(std::uint64_t value) {
    Value out;
    out.kind = Value::Kind::uint64;
    out.natural = value;
    return out;
}

inline Value make_float(double value) {
    Value out;
    out.kind = Value::Kind::float64;
    out.real = value;
    return out;
}

inline Value make_string(std::string text) {
    Value out;
    out.kind = Value::Kind::string;
    out.text = std::move(text);
    return out;
}

inline Value make_aggregate(std::uint32_t tag, std::vector<Value> items) {
    Value out;
    out.kind = Value::Kind::aggregate;
    out.tag = tag;
    out.items = std::move(items);
    return out;
}

inline Value make_address(Value* target) {
    Value out;
    out.kind = Value::Kind::address;
    out.target = target;
    return out;
}

inline Value make_some(Value payload) {
    std::vector<Value> items;
    items.push_back(std::move(payload));
    return make_aggregate(ir::kSomeTag, std::move(items));
}

inline Value make_none() {
    return make_aggregate(ir::kNoneTag, {});
}

// A runtime panic in flight (reference §6.3); vm.cpp turns it into the report.
struct Panic {
    std::string code;
    std::string message;
    Span span;
};

// `exit(code: c)` in flight (reference §6.1), c already in 0..255: run_module
// flushes both streams and returns it as the exit code. Like a panic it skips
// every destructor; it never leaves the VM, so the host process keeps running.
struct Exit {
    int code;
};

// The default message for a §7.5 code.
std::string_view panic_message(std::string_view code);

[[noreturn]] void raise_panic(std::string_view code, Span span);

// Faults are malformed IR, never program behavior.
[[noreturn]] void fault(std::string_view problem);

// A value passed as an address is read through it.
const Value& view(const Value& value);

bool values_equal(const Value& left, const Value& right);

// Ordering of integers, Float64 and String (bytewise); see ir::Op::lt.
bool values_less(const Value& left, const Value& right);

// Plain operators of reference §6.2; integer failures panic.
Value apply_binary(const ir::Instruction& instruction, const Value& left, const Value& right);
Value apply_unary(const ir::Instruction& instruction, const Value& operand);

// Reference §4.6 Float64.to_string.
std::string float_to_string(double value);

// Value-level built-ins (everything before ir::Builtin::print): pops the
// arguments from `stack` (pushed in written order) and pushes the result.
void run_builtin(const ir::Instruction& instruction, std::vector<Value>& stack,
                 const ir::Module& module);

// The text operations of reference §4.6 (split, contains, starts_with, ends_with,
// find, trim, join), in vm_text.cpp: pops the arguments and returns the result.
Value text_builtin(const ir::Instruction& instruction, std::vector<Value>& stack);

// The list methods insert, remove_at, clear, contains, index_of and every
// Dictionary operation (vector_insert to dictionary_key_at), in
// vm_collections.cpp: pops the arguments and returns the result.
Value collection_builtin(const ir::Instruction& instruction, std::vector<Value>& stack);

// `d[key]` as a place: the value stored under `key` (a key or the address of
// one); AZ-P0013 at `span` when there is none.
Value& dictionary_entry(Value& dictionary, const Value& key, Span span);

// The host file built-ins of reference §4.6, in vm_files.cpp: the
// Result<String, IoError> of reading `path` and the Result<Unit, IoError> of
// writing `text` to it. Paths are UTF-8 on every platform.
Value read_text_file(const std::string& path);
Value write_text_file(const std::string& path, const std::string& text);

// The Result<String, IoError> of `read_stdin()` for the bytes read: Ok when they
// are UTF-8, Error(InvalidUtf8) when not, Error(Other) for nullopt (a read failure).
Value stdin_result(std::optional<std::string> bytes);

// `==` on dictionaries: the same keys with equal values, in any order.
bool dictionaries_equal(const Value& left, const Value& right);

}  // namespace vm_detail

}  // namespace azri
