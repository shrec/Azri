#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "azri/diag.hpp"
#include "azri/ir.hpp"
#include "azri/source.hpp"
#include "azri/vm_value.hpp"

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

// The instruction-flow counter (RunHooks::flow; the counts behind `AZRI_VM_FLOW`,
// see vm_flow.hpp): which opcode sequences a program makes the VM execute.
// - steps: instructions executed, exactly what RunHooks::step_limit counts.
// - ops / builtins: executions per ir::Op / ir::Builtin (a call_builtin counts in
//   both); pairs / triples: adjacent opcodes executed in one frame, indexed
//   [a * kOpCount + b] and [(a * kOpCount + b) * kOpCount + c]. A call or ret
//   boundary starts a new sequence: the callee's first instruction and the
//   caller's instruction after the call are paired with nothing from the other
//   frame (`x, call` and `y, ret` pair; `call, first` and `ret, next` do not).
// - calls: frames entered per function name, the entry function once; max_depth:
//   the deepest frame count reached.
// Counting is out of line (VmFlow::record) and runs only when the hook is set.
struct VmFlow {
    VmFlow();

    // One instruction about to run: `function` is its frame's function, `depth` the
    // number of frames including it.
    void record(const ir::Function& function, std::size_t depth, const ir::Instruction& in);

    std::uint64_t steps = 0;
    std::vector<std::uint64_t> ops;       // ir::kOpCount entries
    std::vector<std::uint64_t> builtins;  // ir::kBuiltinCount entries
    std::vector<std::uint64_t> pairs;     // ir::kOpCount ^ 2 entries
    std::vector<std::uint64_t> triples;   // ir::kOpCount ^ 3 entries
    std::map<std::string, std::uint64_t> calls;
    std::size_t max_depth = 0;

private:
    std::size_t depth_ = 0;       // depth of the previous instruction
    std::size_t seen_ = 0;        // instructions of the current sequence, at most 2 kept
    std::size_t before_last_ = 0;
    std::size_t last_ = 0;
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
// flow: when set, the VM counts every instruction it executes into this VmFlow
// (VM-2). A run with a step_limit or a flow decodes every ir instruction as itself
// and checks the limit and records the flow before each one, so both count ir
// instructions exactly as before; a run with neither (the default) fuses the hot
// sequences of vm_decode.hpp and its loop tests neither (VM-5).
struct RunHooks {
    std::function<void(const DestroyEvent&)> on_destroy;
    bool json_panic = false;
    std::uint64_t step_limit = 0;
    std::function<std::optional<std::string>()> read_stdin;
    VmFlow* flow = nullptr;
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

// Shared by the vm*.cpp files; not part of the public contract. Value, its
// make_* constructors and fault() are in vm_value.hpp.
namespace vm_detail {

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

// A value passed as an address is read through it.
const Value& view(const Value& value);

bool values_equal(const Value& left, const Value& right);

// Ordering of integers, Float64 and String (bytewise); see ir::Op::lt.
bool values_less(const Value& left, const Value& right);

// Plain operators of reference §6.2; integer failures panic. Operands are read where
// they lie and never copied, except an Int256 or UInt256 `left`, which the lvalue form
// copies (one more reference) for wide_binary. A caller that owns its left operand or
// its unary operand (popped) hands it over with std::move: an Int256 or UInt256 one
// that then owns its cell alone gets the result written into that cell.
Value apply_binary(const ir::Instruction& instruction, const Value& left, const Value& right);
Value apply_binary(const ir::Instruction& instruction, Value&& left, const Value& right);
Value apply_unary(const ir::Instruction& instruction, Value&& operand);

// Int256 and UInt256 (INT-2), in vm_wide.cpp, through src/azri/wide_int.hpp. The
// operators, with the §6.2 panics of Int64 and UInt64 at the instruction's span: the
// result goes into `left`'s (`operand`'s) cell when no other value shares it (refs 1),
// else into a recycled cell (acquire_wide_cell); a shared cell is never written.
Value wide_binary(const ir::Instruction& instruction, Value left, const Value& right);
Value wide_unary(const ir::Instruction& instruction, Value operand);
// `target` = left OP right for a store into a local (vm_decode.cpp op_into_local), the
// result computed before anything is written: into target's own cell when it is of
// the result's kind and unshared, else a recycled one. False, nothing done, unless
// `left` is an Int256 or UInt256.
bool wide_into(const ir::Instruction& instruction, Value& target, const Value& left,
               const Value& right);
// The numeric built-ins (to_string to wrapping_neg) the lowering marked
// ir::kWideOperands, which builtin_in_place hands here, and wide_from, which
// Machine::host_builtin does.
Value wide_builtin(const ir::Instruction& instruction, const Value* operands);
// s.to_int256() and s.to_uint256(): -?[0-9]+ (no `-` for UInt256), else None.
Value parse_wide(ir::Num target, const std::string& text);
// ==, < and the Dictionary key hash of two Int256 or two UInt256.
bool wide_equal(const Value& left, const Value& right);
bool wide_less(const Value& left, const Value& right);
std::uint64_t wide_hash(const Value& key);

// Reference §4.6 Float64.to_string.
std::string float_to_string(double value);

// Value-level built-ins (everything before ir::Builtin::print) read their operands
// where they lie (VM-15): `operands` points at the first of them, written order, as
// many as vm_internal.hpp builtin_operands counts. A built-in that changes a receiver
// in place (concat, slice, trim, ok_or) moves it out of its slot, leaving unit and
// changing no reference count; the others read through const references. The caller
// then destroys the operands and keeps the returned result: Machine::value_builtin on
// the operand stack, run_builtin on a vector. In vm_builtins.cpp.
Value builtin_in_place(const ir::Instruction& instruction, Value* operands,
                       const ir::Module& module);

// builtin_in_place on the top operands of `stack` (pushed in written order), which it
// then pops, pushing the result; for tests and tools, never the run loops. Faults as
// the built-in's own family words a missing operand. In vm_frames.cpp.
void run_builtin(const ir::Instruction& instruction, std::vector<Value>& stack,
                 const ir::Module& module);

// The text operations of reference §4.6 (split, contains, starts_with, ends_with,
// find, trim, join), in vm_text.cpp: on its operands in place, as builtin_in_place.
Value text_builtin(const ir::Instruction& instruction, Value* operands);

// The list methods insert, remove_at, clear, contains, index_of and every
// Dictionary operation (vector_insert to dictionary_key_at), in
// vm_collections.cpp: on its operands in place, as builtin_in_place. The vector form
// pops its operands from `stack` and returns the result (in vm_frames.cpp).
Value collection_builtin(const ir::Instruction& instruction, Value* operands);
Value collection_builtin(const ir::Instruction& instruction, std::vector<Value>& stack);

// `d[key]` as a place: the value stored under `key` (a key or the address of
// one); AZ-P0013 at `span` when there is none. The const overload is the read
// path (`d[key]` as a value), the other the write path (an address into `d`).
Value& dictionary_entry(Value& dictionary, const Value& key, Span span);
const Value& dictionary_entry(const Value& dictionary, const Value& key, Span span);

// The host file built-ins of reference §4.6, in vm_files.cpp: the
// Result<String, IoError> of reading `path` and the Result<Unit, IoError> of
// writing `text` to it. Paths are UTF-8 on every platform. read_file_bytes (STD-2) is
// read_text_file's reader without the UTF-8 check: a Result<Bytes, IoError>.
Value read_text_file(const std::string& path);
Value read_file_bytes(const std::string& path);
Value write_text_file(const std::string& path, const std::string& text);

// The Result<String, IoError> of `read_stdin()` for the bytes read: Ok when they
// are UTF-8, Error(InvalidUtf8) when not, Error(Other) for nullopt (a read failure).
Value stdin_result(std::optional<std::string> bytes);

// Whether `text` is UTF-8 (shortest forms, scalars only), as read_text_file checks it.
bool valid_utf8(std::string_view text);

// The STD-1 built-ins (ir::Builtin float_sqrt to list_dir, reference §4.6), which
// Machine::host_builtin runs, outside the fused loop, after popping their
// builtin_operands into `operands` (written order; a receiver may be an address).
// stdlib_builtin (vm_stdlib.cpp) runs the Float64, code point, env_var and clock ones,
// hands the io.fs ones to file_builtin (vm_files.cpp), the Bytes ones (STD-2:
// bytes_push to bytes_to_utf8) to bytes_builtin (vm_bytes.cpp), before any path check,
// and run_process (STD-3) to process_builtin (vm_process.cpp).
Value stdlib_builtin(const ir::Instruction& instruction, Value* operands);
Value file_builtin(const ir::Instruction& instruction, Value* operands);
Value bytes_builtin(const ir::Instruction& instruction, Value* operands);

// STD-3 (reference §4.6), in vm_process.cpp. process_builtin unpacks the one operand of
// ir::Builtin::run_process, the struct of program, args and input (a value or its
// address), and calls run_process: `program` (found on PATH when it holds no path
// separator) runs with `args`, no shell between, `input` written to its standard input,
// which is then closed; its stdout and stderr are read whole, without deadlock, while
// it runs. The result is Ok(ProcessResult) once it ran, Error(NotFound) when `program`
// does not exist, Error(Other) when it cannot start for another reason or when
// `program` or an argument holds a NUL (checked before any system call).
Value process_builtin(const Value& arguments);
Value run_process(const std::string& program, const std::vector<std::string>& args,
                  const std::string& input);

// `value` through C snprintf with "%.*f" ('f'), "%.*e" ('e') or "%.*g" (any other
// `conversion`) and `precision`: to_string_fixed, to_string_exponent, to_string_general.
std::string format_float(char conversion, int precision, double value);

// The UTF-8 bytes of the Unicode scalar `code`; nullopt for a negative `code`, a
// surrogate (D800-DFFF) or one above 10FFFF (from_code_point).
std::optional<std::string> encode_code_point(std::int64_t code);

// The IoError tag of a failed filesystem call: NotFound for a missing file or parent,
// PermissionDenied for denied access, else Other. std::errc compares the POSIX errno and
// the Windows error codes alike.
std::uint32_t io_error_tag_of(std::error_code error);

// Error(IoError) with the variant `tag` (ir::kIoNotFoundTag ...), as the host built-ins
// answer a failure; in vm_files.cpp.
Value io_error_result(std::uint32_t tag);

// `==` on dictionaries: the same keys with equal values, in any order.
bool dictionaries_equal(const Value& left, const Value& right);

// The kernels of the VM-17 codes of the uncounted loop (vm_decode.hpp): the whole work of
// one built-in or instruction, which its generic path (builtin_in_place, aggregate_op)
// calls too, so each has one implementation. Out of line and never inlined (VM-15): the
// cell work behind the inline tests of the run loop. In vm_frames.cpp:
// s.concat(other): a receiver this call owns alone (Value::text_alone) is appended to in
// place; else the joined text in one new cell, or the other side shared when one is empty.
[[gnu::noinline]] Value concat_text(Value receiver, const Value& other);
// to_string of an Int32 or Int64: its decimal digits written straight into the cell.
[[gnu::noinline]] Value integer_text(std::int64_t value);
// vector_push: `item` moved onto the end of `vector`, unshared first (items_mut).
[[gnu::noinline]] void push_item(Value& vector, Value&& item);
// make_struct and make_variant with a payload: the fields (the payload) moved into a cell.
[[gnu::noinline]] Value struct_of(Value* fields, std::uint32_t count);
[[gnu::noinline]] Value variant_of(std::uint32_t tag, Value&& payload);
// unwrap_payload of an owned value: its payload over it (moved out when it owns its cell
// alone, else copied); false, nothing changed, unless it is an aggregate with a payload.
[[gnu::noinline]] bool unwrap_owned(Value& operand);
// In vm_collections.cpp, on the operands where they lie (builtin_in_place's layout):
// contains_key, `d[key] = v` and add (put_entry, AZ-P0012 for add) and remove.
[[gnu::noinline]] Value contains_key_of(const Value* operands);
[[gnu::noinline]] Value put_entry(const ir::Instruction& instruction, Value* operands);
[[gnu::noinline]] Value remove_key(Value* operands);

}  // namespace vm_detail

}  // namespace azri
