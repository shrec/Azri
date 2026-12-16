#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "azri/source.hpp"

// Typed IR plus stack bytecode, the input of the VM (reference §6).
//
// The lowering pass produces an ir::Module from the checked AST; the VM and the
// later JIT and native back ends consume it. This header depends on no parser
// or AST header.
//
// Runtime representation (reference §4.1, §4.4):
// - Int32, Int64 and Int256 are signed (two's complement) integers, UInt64 and
//   UInt256 unsigned, Float64 is IEEE 754 binary64; Bool, String (UTF-8 bytes) and
//   Unit are plain values. A Bytes (STD-2) is a string of any bytes: TypeKind::string,
//   the checker alone tells it from a String.
// - A struct is an aggregate with tag 0 and its fields in declaration order.
// - An enum, Option, Result, ExitCode or IoError value is an aggregate whose tag
//   is the variant index and whose items hold its zero or one payload.
// - List<T> holds its elements in order.
// - Dictionary<K, V> holds its entries in insertion order with a hash index
//   (vm_collections.cpp); its keys are addressed by entry position, never by
//   `addr_index`, which looks a key up.
// - Own<T> and Shared<T> are heap boxes; copying a Shared handle (clone) adds a
//   reference, and the T is destroyed with the last one.
// - Ref<T> and Mut<T> are the address of a place.
// - A semantic type has the representation of its base: `S.from(x)` and
//   `s.raw()` lower to nothing.
namespace azri::ir {

// Static types (reference §4.1). `decl` indexes Module::structs, enums or
// semantics; `args` holds the generic arguments in written order.
enum class TypeKind : std::uint8_t {
    int32,
    int64,
    uint64,
    float64,
    boolean,
    string,
    unit,
    option,
    result,
    vector,
    own,
    shared,
    ref,
    mut,
    user_struct,
    user_enum,
    semantic,
    exit_code,
    io_error,
    dictionary,  // Dictionary<K, V>: args are K and V
    int256,      // INT-2, last so a compiled image's earlier kinds keep their numbers
    uint256,
};

struct Type {
    TypeKind kind = TypeKind::unit;
    std::uint32_t decl = 0;
    std::vector<Type> args;
};

Type make_type(TypeKind kind, std::vector<Type> args = {});
Type make_decl_type(TypeKind kind, std::uint32_t decl);

// Fixed variant tags of the built-in enums.
inline constexpr std::uint32_t kNoneTag = 0;
inline constexpr std::uint32_t kSomeTag = 1;
inline constexpr std::uint32_t kOkTag = 0;
inline constexpr std::uint32_t kErrorTag = 1;
inline constexpr std::uint32_t kExitSuccessTag = 0;
inline constexpr std::uint32_t kExitFailureTag = 1;
inline constexpr std::uint32_t kIoNotFoundTag = 0;
inline constexpr std::uint32_t kIoPermissionDeniedTag = 1;
inline constexpr std::uint32_t kIoInvalidUtf8Tag = 2;
inline constexpr std::uint32_t kIoOtherTag = 3;

// Numeric operand type of an arithmetic, comparison or constant instruction.
// int256 and uint256 (INT-2) come last, so a compiled image's earlier nums keep
// their numbers.
enum class Num : std::uint8_t { int32, int64, uint64, float64, int256, uint256 };

constexpr bool is_wide(Num num) {
    return num == Num::int256 || num == Num::uint256;
}

// Bytecode operations. Stack effects are written [before] -> [after], top of
// stack last. `a`, `b`, `num`, `builtin`, `targets` are Instruction fields. An
// "address" is the runtime value of Ref<T>/Mut<T>. Every instruction that can
// panic reports its own `span`.
enum class Op : std::uint8_t {
    push_unit,    // [] -> [()]
    push_bool,    // [] -> [integer != 0]
    push_int,     // [] -> [integer] as num int32/int64, or [natural] as uint64, or
                  // as int256/uint256 the decimal `text` (-?[0-9]+), which the VM
                  // turns into one constant cell when it decodes the function
    push_float,   // [] -> [real]
    push_string,  // [] -> [text]
    load_local,   // [] -> [copy of local a]
    move_local,   // [] -> [local a]; marks it moved, so destruction skips it
    bind_local,   // [x] -> []; `let`: initializes local a and makes it live in
                  // the current scope (or the function scope)
    store_local,  // [x] -> []; assignment to the whole local a: destroys the old
                  // value unless moved, stores x, clears the moved flag
    addr_local,   // [] -> [address of local a]
    addr_field,   // [address of struct] -> [address of field a]
    addr_index,   // [address of vector, Int64 i] -> [address of element i]; AZ-P0003.
                  // [address of dictionary, key] -> [address of its value]; AZ-P0013
    deref,        // [address of Ref/Mut/Own/Shared] -> [address of its referent]
    load,         // [address] -> [copy of the place]
    store,        // [address, x] -> []; replaces the place (old value destroyed)
    get_field,    // [struct or address] -> [field a]
    get_index,    // [vector or address, Int64 i] -> [element i]; AZ-P0003. A
                  // dictionary and a key give the value; AZ-P0013
    pop,          // [x] -> []; a discarded temporary
    dup,          // [x] -> [x, x]
    add,          // [l, r] -> [l + r]; integers AZ-P0001
    sub,          // [l, r] -> [l - r]; integers AZ-P0001
    mul,          // [l, r] -> [l * r]; integers AZ-P0001
    div,          // [l, r] -> [l / r]; integers AZ-P0002, AZ-P0001 (MIN / -1)
    rem,          // [l, r] -> [l % r]; AZ-P0002, AZ-P0001 (MIN % -1)
    neg,          // [x] -> [-x]; integers AZ-P0001 (-MIN)
    bit_and,      // [l, r] -> [l & r], one integer type, on two's complement bits
    bit_or,       // [l, r] -> [l | r], as bit_and
    bit_xor,      // [l, r] -> [l ^ r], as bit_and
    bit_not,      // [x] -> [~x], any integer type, as bit_and; never panics
    shl,          // [l, r] -> [l << r], UInt64 or UInt256 (r of l's type); AZ-P0008
    shr,          // [l, r] -> [l >> r], as shl, logical; AZ-P0008
    eq,           // [l, r] -> [l == r], deep (§4.2); NaN is unequal
    ne,           // [l, r] -> [l != r]
    lt,           // [l, r] -> [l < r]; integers, Float64, String (bytewise)
    le,           // [l, r] -> [l <= r]
    gt,           // [l, r] -> [l > r]
    ge,           // [l, r] -> [l >= r]
    logic_not,    // [Bool] -> [!x]
    jump,         // [] -> []; continues at a
    jump_if_false,  // [Bool] -> []; continues at a when false
    and_then,     // `&&`: [Bool] -> [false] and continues at a when false, else []
    or_else,      // `||`: [Bool] -> [true] and continues at a when true, else []
    make_struct,  // [f1 .. fa] -> [struct]
    make_variant,  // [payload if b == 1] -> [variant with tag a]
    make_box,     // [x] -> [Own/Shared box of x]; `T.create(...)` is make_struct
                  // followed by make_box
    branch_tag,   // [v or address] -> unchanged; continues at targets[tag of v]
                  // (`match` dispatch)
    unwrap_payload,  // [v] -> [payload of v]; [address of v] -> [address of the
                     // payload]. With branch_tag this lowers `match`, `try` and
                     // `map_error` (Error payload -> converter -> make_variant)
    scope_begin,  // starts a block: locals bound after it belong to the block
    scope_end,    // ends a block: destroys its live locals, newest first (§6.5)
    call,         // [arg1 .. argN] -> [result] of function a; AZ-P0009
    call_builtin,  // runs `builtin`, see Builtin
    ret,          // [x] -> returns x after destroying every live local of the
                  // function, newest first (§6.5)
    require,      // [Bool] -> []; false panics AZ-P0004 (§6.4)
    ensure,       // [Bool] -> []; false panics AZ-P0005 (§6.4)
    expect,       // [Bool] -> []; false fails the running test case at `span`
};

// Built-in operations of reference §4.6. A receiver may be passed as a value or
// as an address; the mutating ones (vector_push, vector_pop, vector_insert, ...,
// dictionary_add, ...) need an address. Every value-level built-in comes before
// `print`: the VM runs `print` and the ones after it as host built-ins. The one
// exception is wide_from (INT-2), appended last so that a compiled image keeps the
// number of every earlier built-in; the VM runs it with the host built-ins.
// collection_clone (STD-5) is value-level and runs in the fused loop, so it sits with
// the collection built-ins: every built-in after vector_index_of moved up by one.
// STD-4 inserts wrapping_from, float_to_bits and float_from_bits inside their families
// the same way. That is safe because a cached image carries the id of the build that
// wrote it (graph_cache.hpp) and another build never reads it.
enum class Builtin : std::uint8_t {
    to_string,           // [integer, Float64 or Bool] -> [String]
    int64_from_int32,    // [Int32] -> [Int64]
    float64_from_int32,  // [Int32] -> [Float64]
    checked_from,        // [integer or Float64] -> [Option<num>]
    round_from,          // [Int64, UInt64, Int256 or UInt256] -> [Float64]
    wrapping_from,       // [integer] -> [num], x modulo 2^bits of num, num an integer type (STD-4)
    checked_add,         // [a, b] -> [Option<I>]
    checked_sub,         // [a, b] -> [Option<I>]
    checked_mul,         // [a, b] -> [Option<I>]
    checked_div,         // [a, b] -> [Option<I>]
    checked_rem,         // [a, b] -> [Option<I>]
    checked_neg,         // [a] -> [Option<I>]
    wrapping_add,        // [a, b] -> [I]
    wrapping_sub,        // [a, b] -> [I]
    wrapping_mul,        // [a, b] -> [I]
    wrapping_neg,        // [a] -> [I]
    is_ascii_digit,      // [byte] -> [Bool]
    is_ascii_letter,     // [byte] -> [Bool]
    is_ascii_space,      // [byte] -> [Bool]
    string_length,       // [s] -> [Int64]
    string_slice,        // [s, start, end] -> [String]; AZ-P0007
    string_byte_at,      // [s, index] -> [Int64]; AZ-P0003
    string_concat,       // [s, other] -> [String]
    string_clone,        // [s] -> [String]
    string_to_int,       // [s] -> [Option<num>], num an integer type
    string_to_float64,   // [s] -> [Option<Float64>]
    string_split,        // [s, separator] -> [List<String>]; AZ-P0011
    string_contains,     // [s, part] -> [Bool]
    string_starts_with,  // [s, prefix] -> [Bool]
    string_ends_with,    // [s, suffix] -> [Bool]
    string_find,         // [s, part] -> [Option<Int64>]
    string_trim,         // [s] -> [String]
    vector_empty,        // [] -> [List<T>]
    vector_length,       // [v] -> [Int64]
    vector_push,         // [address of v, x] -> [()]
    vector_pop,          // [address of v] -> [Option<T>]
    vector_join,         // [v, separator] -> [String]; v is List<String>
    is_some,             // [o] -> [Bool]
    is_none,             // [o] -> [Bool]
    is_ok,               // [r] -> [Bool]
    is_error,            // [r] -> [Bool]
    ok_or,               // [o, e] -> [Result<T, E>]
    enum_name,           // [e] -> [String]; a indexes Module::enums
    shared_clone,        // [p] -> [Shared<T>], one more reference
    vector_insert,       // [address of v, index, x] -> [()]; AZ-P0003 unless 0 <= index <= length
    vector_remove_at,    // [address of v, index] -> [T]; AZ-P0003 unless 0 <= index < length
    vector_clear,        // [address of v] -> [()]
    vector_contains,     // [v, x] -> [Bool]
    vector_index_of,     // [v, x] -> [Option<Int64>], the first equal element
    collection_clone,    // [v or d] -> [List<T> or Dictionary<K, V>]: a copy that shares
                         // the cell until either side is written (STD-5)
    dictionary_empty,    // [] -> [Dictionary<K, V>]
    dictionary_length,   // [d] -> [Int64]
    dictionary_add,      // [address of d, key, value] -> [()]; AZ-P0012 if key is present
    dictionary_set,      // [address of d, key, value] -> [()]; `d[key] = value`
    dictionary_contains_key,  // [d, key] -> [Bool]
    dictionary_remove,   // [address of d, key] -> [Option<V>]
    dictionary_keys,     // [d] -> [List<K>], in iteration order
    dictionary_clear,    // [address of d] -> [()]
    dictionary_next,     // [d, Int64 i] -> [Int64], the first entry position >= i, or -1
    dictionary_key_at,   // [address of d, Int64 position] -> [address of that key]
    print,               // [String] -> [()], text and LF to stdout
    print_error,         // [String] -> [()], text and LF to stderr
    read_text_file,      // [path] -> [Result<String, IoError>]
    write_text_file,     // [path, text] -> [Result<Unit, IoError>]
    args,                // [] -> [List<String>]
    panic,               // [message] -> AZ-P0006 with that message
    exit,                // [Int32 code] -> ends the run with exit code `code` after
                         // flushing stdout and stderr; AZ-P0014 unless 0 <= code <= 255
    read_stdin,          // [] -> [Result<String, IoError>], the whole standard input with
                         // its bytes unchanged (RunHooks::read_stdin); Ok("") after the first call
    wide_from,           // [Int32, Int64 or UInt64] -> [num], num int256 or uint256:
                         // the lossless Int256.from and UInt256.from (INT-2)
    // STD-1, appended after wide_from for the image numbering, so the VM runs them
    // with the host built-ins (vm_stdlib.cpp, vm_files.cpp), outside the fused loop.
    // The Float64 ones take the receiver (a value or its address) first.
    float_sqrt,          // [x] -> [Float64], C sqrt
    float_floor,         // [x] -> [Float64], C floor
    float_ceil,          // [x] -> [Float64], C ceil
    float_trunc,         // [x] -> [Float64], C trunc
    float_round,         // [x] -> [Float64], C round: halves away from zero
    float_abs,           // [x] -> [Float64], C fabs
    float_exp,           // [x] -> [Float64], C exp
    float_ln,            // [x] -> [Float64], C log
    float_log10,         // [x] -> [Float64], C log10
    float_log2,          // [x] -> [Float64], C log2
    float_sin,           // [x] -> [Float64], C sin
    float_cos,           // [x] -> [Float64], C cos
    float_tan,           // [x] -> [Float64], C tan
    float_asin,          // [x] -> [Float64], C asin
    float_acos,          // [x] -> [Float64], C acos
    float_atan,          // [x] -> [Float64], C atan
    float_pow,           // [x, y] -> [Float64], C pow(x, y)
    float_atan2,         // [y, x] -> [Float64], C atan2(y, x)
    float_rem,           // [x, y] -> [Float64], C fmod(x, y)
    float_is_nan,        // [x] -> [Bool]
    float_is_infinite,   // [x] -> [Bool]
    float_is_finite,     // [x] -> [Bool]
    float_to_string_fixed,     // [x, Int64 digits] -> [String], %.*f; AZ-P0007 outside 0..1000
    float_to_string_exponent,  // [x, Int64 digits] -> [String], %.*e; AZ-P0007 outside 0..1000
    float_to_string_general,   // [x, Int64 precision] -> [String], %.*g; AZ-P0007 outside 0..1000
    float_to_bits,       // [x] -> [UInt64], the IEEE 754 binary64 bits of x, a NaN's payload kept (STD-4)
    float_from_bits,     // [UInt64 bits] -> [Float64] whose binary64 bits are exactly `bits` (STD-4)
    from_code_point,     // [Int64 code] -> [Option<String>], None off the Unicode scalars
    string_code_points,  // [s] -> [List<Int64>], the Unicode scalars of s
    env_var,             // [name] -> [Option<String>]
    now_unix_millis,     // [] -> [Int64], wall clock
    monotonic_nanos,     // [] -> [Int64], steady clock
    file_exists,         // [path] -> [Bool]
    remove_file,         // [path] -> [Result<Unit, IoError>]
    rename_file,         // [from, to] -> [Result<Unit, IoError>]
    append_text_file,    // [path, text] -> [Result<Unit, IoError>]
    create_dir,          // [path] -> [Result<Unit, IoError>]
    list_dir,            // [path] -> [Result<List<String>, IoError>], names sorted bytewise
    // STD-2, appended after list_dir for the image numbering: Bytes, a String cell that
    // may hold any bytes, and the byte I/O; host built-ins like STD-1's (vm_bytes.cpp,
    // Machine::host_builtin). None validates UTF-8 but bytes_to_utf8.
    bytes_push,          // [address of b, Int64 byte] -> [()]; AZ-P0001 outside 0..255
    bytes_from_list,     // [List<Int64>] -> [Option<Bytes>], None if an item is outside 0..255
    bytes_to_list,       // [b] -> [List<Int64>], one item 0..255 per byte
    bytes_to_utf8,       // [b] -> [Option<String>], None unless b is UTF-8
    read_file_bytes,     // [path] -> [Result<Bytes, IoError>]
    read_stdin_bytes,    // [] -> [Bytes], read_stdin's one read; a failed read is empty
    write_stdout,        // [data] -> [()], the bytes exactly to stdout, no LF
    write_stderr,        // [data] -> [()], the bytes exactly to stderr, no LF
    // STD-3, appended for the image numbering; a host built-in (vm_process.cpp). Its
    // three arguments arrive as one struct (the lowering's make_struct 3), so no host
    // built-in takes more than two operands. The result's ProcessResult is a struct of
    // exit_code: Option<Int64>, signal: Option<Int64>, stdout: Bytes, stderr: Bytes.
    run_process,         // [(program, args, input)] -> [Result<ProcessResult, IoError>]
};

// Enumerator counts, for tables indexed by Op or Builtin (VmFlow). They name the
// last enumerator of each enum: keep that one last, or move the name here.
// vm_flow.cpp static_asserts that every enumerator up to it has a name.
inline constexpr std::size_t kOpCount = static_cast<std::size_t>(Op::expect) + 1;
inline constexpr std::size_t kBuiltinCount = static_cast<std::size_t>(Builtin::run_process) + 1;

// Instruction::b of a call_builtin of the numeric family (to_string to wrapping_neg):
// kWideOperands when an operand or the result is an Int256 or UInt256, which the
// lowering knows from the checker's types. The VM sends exactly those to vm_wide.cpp,
// so a 64-bit one tests this field and never an operand's kind (INT-2).
inline constexpr std::uint32_t kWideOperands = 1;

// Instruction::b of a string_slice whose receiver is a Bytes (STD-2): no UTF-8 boundary
// check. Bytes reuse the String built-ins (length, slice, byte_at for `b[i]`, concat,
// clone, contains, starts_with, ends_with, find), and write_text_file and
// append_text_file, which never validate, write a Bytes as they write a String.
inline constexpr std::uint32_t kRawBytes = 2;

struct Instruction {
    Op op = Op::push_unit;
    Num num = Num::int64;
    Builtin builtin = Builtin::to_string;
    std::uint32_t a = 0;  // slot, field, count, tag, jump target, function or enum
    std::uint32_t b = 0;  // payload count of make_variant (0 or 1); kWideOperands
    std::int64_t integer = 0;
    std::uint64_t natural = 0;
    double real = 0.0;
    std::string text;
    std::vector<std::uint32_t> targets;  // branch_tag: target per variant tag
    Span span{};
};

struct Local {
    std::string name;
    Type type;
};

// The first `param_count` locals are the parameters, bound by `call` in order.
// Contracts are code: `requires` checks follow the entry, and each return site
// binds the value to a local named `result`, runs the `ensures` checks, then
// moves that local and returns it (§6.4).
struct Function {
    std::string name;
    std::uint32_t param_count = 0;
    std::vector<Local> locals;
    Type result;
    std::vector<Instruction> code;
    std::uint32_t file = 0;  // the source its spans index, see file_path
};

struct StructDecl {
    std::string name;
    std::vector<Local> fields;
};

struct EnumDecl {
    std::string name;
    std::vector<std::string> variants;
    std::vector<std::optional<Type>> payloads;  // one per variant
};

struct SemanticDecl {
    std::string name;
    Type base;
};

// One `case` of a test block, lowered to a function without parameters that
// returns Unit.
struct TestCase {
    std::string target;
    std::string label;
    std::uint32_t function = 0;
};

// The source of a module of a linked program other than the root.
struct SourceText {
    std::string path;
    std::string text;
};

struct Module {
    std::string path;  // the source path as given on the command line (§7.1)
    std::string text;  // the source text, for panic locations
    std::vector<StructDecl> structs;
    std::vector<EnumDecl> enums;
    std::vector<SemanticDecl> semantics;
    std::vector<Function> functions;
    std::optional<std::uint32_t> entry;  // `entry main`, no parameters
    std::vector<TestCase> tests;         // in source order
    // A program of several modules (modules M1-3) is linked into one Module:
    // `path` and `text` are the root's, `files` the other modules' in link order.
    std::vector<SourceText> files;
};

// The source of Function::file `file`: 0 is the root (`path`, `text`), n is
// `files[n - 1]`. Throws std::out_of_range for an index past `files`.
const std::string& file_path(const Module& module, std::uint32_t file);
const std::string& file_text(const Module& module, std::uint32_t file);

// Structural check of operand ranges: local slots, jump and branch targets,
// called functions, enum indexes, entry and test functions, source files.
// Returns the first problem found, or nothing when the module is well formed.
std::optional<std::string> verify(const Module& module);

// Instruction constructors.
Instruction make(Op op, Span span = {});
Instruction make_num(Op op, Num num, Span span = {});
Instruction make_operand(Op op, std::uint32_t a, Span span = {});
Instruction make_builtin(Builtin builtin, Span span = {});
Instruction make_builtin(Builtin builtin, Num num, Span span = {});
Instruction make_variant(std::uint32_t tag, bool has_payload);
Instruction make_branch(std::vector<std::uint32_t> targets);
Instruction push_int(Num num, std::int64_t value);
Instruction push_uint(std::uint64_t value);
// push_int of an Int256 or UInt256 (`num`) constant, its decimal text in `text`.
Instruction push_wide(Num num, std::string decimal);
Instruction push_float(double value);
Instruction push_bool(bool value);
Instruction push_string(std::string value);

// Builds one Function: parameters first, then locals, then code.
class FunctionBuilder {
public:
    FunctionBuilder(std::string name, Type result);

    // Parameters must be declared before any other local.
    std::uint32_t param(std::string name, Type type);
    std::uint32_t local(std::string name, Type type);

    // Appends `instruction` and returns its index.
    std::uint32_t emit(Instruction instruction);

    // Index of the next instruction, a jump target.
    std::uint32_t next() const;

    // Sets the target `a` of the jump at `index`.
    void patch(std::uint32_t index, std::uint32_t target);

    Function finish();

private:
    Function function_;
};

}  // namespace azri::ir
