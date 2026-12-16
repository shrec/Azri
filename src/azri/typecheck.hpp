#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/resolve.hpp"
#include "azri/source.hpp"

// The type, effect and contract checker of reference §4, §5.2-§5.4 and §5.7.
// It consumes the accepted tree and its ResolvedProgram (names are never walked
// again) and produces a TypedProgram: the stable input of the ownership checker
// (P1-08) and of lowering (P1-10), which never infer a type themselves.
//
// Division of the checker codes between stages. This stage reports:
// - §4 and §5.2: AZ-E0104, AZ-E0301 to AZ-E0320 and AZ-E0321 (the `for`
//   collection type, needed to type the loop variable; P1-08 must not report
//   it again);
// - the §2 and §5.1 codes that ast.hpp and resolve.hpp hand to this stage:
//   AZ-E0107, AZ-E0108, AZ-E0109 (they need the callee or struct declaration),
//   AZ-E0201 for `.field` and `.method` after a receiver, and AZ-E0206;
// - AZ-E0322 (DIAG-1) for an integer free function called as a method of an
//   integer receiver; its type-qualified form is the resolver's;
// - §5.3 and §5.4: AZ-E0102, AZ-E0501 to AZ-E0504;
// - §5.7: AZ-E0701 (more than one entry; `report_missing_entry` gives the
//   `run`-only case), AZ-E0703, AZ-E0704, AZ-E0705 and warning AZ-W0001.
// Every AZ-E06xx code, the match scrutinee's AZ-E0602 included, belongs to the
// ownership checker (P1-08).
//
// Interpretations fixed here, where the reference leaves the order open:
// - A call's argument form (AZ-E0107) is checked first, then the count
//   (AZ-E0308), then the names (AZ-E0108); one code per call.
// - AZ-E0501 is reported once per function and effect, at the first use.
// - AZ-E0705 counts the occurrences of the §2 `stmt` production: statements of
//   a block or a case body, nested blocks included. An `else if` and a match
//   arm's single statement are not `stmt` occurrences.
// - AZ-W0001's fix (delete the item) is offered only when no other item calls,
//   converts with or tests the function, so applying it leaves no new error.
//
// Literal nodes keep only their span, so their value lives in the source
// bytes. The overload without a SourceFile (the plan signature) skips the
// checks that need those bytes: the range check AZ-E0305 and the constants;
// the decimal-only fix of AZ-E0307 and the semantic `S.from` fix of an integer
// literal (AZ-E0301); the reorder fixes of AZ-E0108 and AZ-E0109; and the
// line limit AZ-E0704. The driver must call the overload with the SourceFile.
//
// Keys below are node addresses of the checked `ast::File`: a TypedProgram is
// valid only while that File and its ResolvedProgram are alive and unchanged.
namespace azri {

enum class TypeTag : std::uint8_t {
    error,  // a type that could not be computed; its diagnostic is already reported
    int32,
    int64,
    uint64,
    int256,   // INT-2
    uint256,
    float64,
    boolean,
    string,
    unit,
    exit_code,
    io_error,
    option,
    result,
    vector,
    dictionary,
    own,
    shared,
    ref,
    mut,
    structure,
    enumeration,
    semantic,
    bytes,  // STD-2: a byte sequence without an encoding invariant
    process_result,  // STD-3: the built-in struct run_process returns
};

// A computed type (§4.1). `name` is the spelling (`Int64`, `Option`, or the
// user type name); `item` is the declaring struct, enum or type item of a user
// type; `args` are the type arguments of the generic built-ins.
struct Type {
    TypeTag tag = TypeTag::error;
    std::string name;
    const ast::Item* item = nullptr;
    std::vector<Type> args;
};

// §4.2: same name and identical arguments. The error type is identical to
// nothing.
bool identical(const Type& a, const Type& b);
bool is_integer(const Type& type);
// `Ref<T>`, `Mut<T>`, `Own<T>` and `Shared<T>`: the receivers that dereference
// one level for fields, methods and indexing (§4.4).
bool is_handle(const Type& type);
// The canonical spelling, as a fix writes it: `Result<Unit, IoError>`.
std::string type_text(const Type& type);

// §5.3 effects as a bit set; canonical order is the bit order. process_spawn (STD-3,
// `process.spawn`) starts other programs; `process` does not imply it.
enum class Effect : std::uint8_t {
    io_stdout = 1,
    io_stderr = 2,
    io_fs = 4,
    process = 8,
    process_spawn = 16,
};
using EffectSet = std::uint8_t;
// `none`, or the effects in canonical order joined by `, `.
std::string effects_text(EffectSet effects);

// The built-in operations of §4.6; `none` marks a user function.
enum class BuiltinOp : std::uint8_t {
    none,
    to_string,
    int64_from,
    float64_from,
    wide_from,  // Int256.from, UInt256.from
    semantic_from,
    semantic_raw,
    checked_from,
    round_from,
    wrapping_from,  // STD-4: I.wrapping_from(x)
    checked_add,
    checked_sub,
    checked_mul,
    checked_div,
    checked_rem,
    checked_neg,
    wrapping_add,
    wrapping_sub,
    wrapping_mul,
    wrapping_neg,
    is_ascii_digit,
    is_ascii_letter,
    is_ascii_space,
    string_length,
    string_slice,
    string_byte_at,
    string_concat,
    string_clone,
    string_to_int32,
    string_to_int64,
    string_to_uint64,
    string_to_int256,
    string_to_uint256,
    string_to_float64,
    string_split,
    string_contains,
    string_starts_with,
    string_ends_with,
    string_find,
    string_trim,
    vector_empty,
    vector_length,
    vector_push,
    vector_pop,
    vector_join,
    vector_insert,
    vector_remove_at,
    vector_clear,
    vector_contains,
    vector_index_of,
    dictionary_empty,
    dictionary_length,
    dictionary_add,
    dictionary_contains_key,
    dictionary_remove,
    dictionary_keys,
    dictionary_clear,
    is_some,
    is_none,
    is_ok,
    is_error,
    ok_or,
    map_error,
    enum_name,
    own_create,
    shared_create,
    shared_clone,
    collection_clone,  // STD-5: `v.clone()` on a List, `d.clone()` on a Dictionary
    print,
    print_error,
    read_text_file,
    write_text_file,
    args,
    panic,
    exit,
    read_stdin,
    // STD-1: Float64 methods, formatting, code points, process and io.fs built-ins.
    float_sqrt,
    float_floor,
    float_ceil,
    float_trunc,
    float_round,
    float_abs,
    float_exp,
    float_ln,
    float_log10,
    float_log2,
    float_sin,
    float_cos,
    float_tan,
    float_asin,
    float_acos,
    float_atan,
    float_pow,
    float_atan2,
    float_rem,
    float_is_nan,
    float_is_infinite,
    float_is_finite,
    float_to_string_fixed,
    float_to_string_exponent,
    float_to_string_general,
    float_to_bits,    // STD-4: x.to_bits()
    float_from_bits,  // STD-4: Float64.from_bits(bits:)
    from_code_point,
    string_code_points,
    env_var,
    now_unix_millis,
    monotonic_nanos,
    file_exists,
    remove_file,
    rename_file,
    append_text_file,
    create_dir,
    list_dir,
    // STD-2: Bytes (its other methods are the String ones' ops) and the byte I/O.
    bytes_empty,
    bytes_from_list,
    bytes_push,
    bytes_to_list,
    bytes_to_utf8,
    string_to_bytes,
    read_file_bytes,
    write_file_bytes,
    append_file_bytes,
    read_stdin_bytes,
    write_stdout,
    write_stderr,
    run_process,  // STD-3
};

// §5.5: the built-ins that only read their arguments, never keep them: the
// `String` and `Bytes` operations, the file, stream, environment and process (STD-3:
// `run_process`) built-ins, and the `contains`, `index_of` and `contains_key` lookups.
constexpr bool reads_arguments(BuiltinOp op) {
    switch (op) {
    case BuiltinOp::print:
    case BuiltinOp::print_error:
    case BuiltinOp::panic:
    case BuiltinOp::read_text_file:
    case BuiltinOp::write_text_file:
    case BuiltinOp::env_var:
    case BuiltinOp::file_exists:
    case BuiltinOp::remove_file:
    case BuiltinOp::rename_file:
    case BuiltinOp::append_text_file:
    case BuiltinOp::create_dir:
    case BuiltinOp::list_dir:
    case BuiltinOp::bytes_from_list:
    case BuiltinOp::read_file_bytes:
    case BuiltinOp::write_file_bytes:
    case BuiltinOp::append_file_bytes:
    case BuiltinOp::write_stdout:
    case BuiltinOp::write_stderr:
    case BuiltinOp::run_process:
    case BuiltinOp::string_concat:
    case BuiltinOp::string_split:
    case BuiltinOp::string_contains:
    case BuiltinOp::string_starts_with:
    case BuiltinOp::string_ends_with:
    case BuiltinOp::string_find:
    case BuiltinOp::vector_join:
    case BuiltinOp::vector_contains:
    case BuiltinOp::vector_index_of:
    case BuiltinOp::dictionary_contains_key:
        return true;
    default:
        return false;
    }
}

struct ParamSig {
    std::string name;
    Type type;
};

// STD-3: the fields of the built-in struct `ProcessResult` in declaration order, its
// runtime field order (vm_process.cpp builds it so): `exit_code: Option<Int64>`,
// `signal: Option<Int64>`, `stdout: Bytes`, `stderr: Bytes`. In typecheck.cpp.
std::vector<ParamSig> process_result_fields();

// The resolved signature of one call: a CallExpr, a MethodCallExpr or a
// StaticCallExpr. Once the call checked without an error, its arguments are
// written in `params` order. For a method, `receiver` is the type the method
// applies to; `receiver_derefs` is true when the receiver expression had a
// handle type and was dereferenced one level to reach it (§4.4).
struct Signature {
    BuiltinOp op = BuiltinOp::none;
    const ast::Item* function = nullptr;  // the user function; null for a built-in
    std::vector<ParamSig> params;
    Type result;
    EffectSet effects = 0;
    bool named = false;              // takes named arguments (user functions, `create`)
    bool mutating = false;           // `add`, `pop`: needs a mutable receiver (§5.5)
    bool consumes_receiver = false;  // `ok_or`, `map_error` (§5.5)
    Type receiver;
    bool receiver_derefs = false;
};

// The argument of `map_error` (§4.6): an `Enum.Variant` or a function name.
struct Converter {
    const ast::Item* function = nullptr;  // set for a function converter
    const ast::Item* enum_item = nullptr; // set for a variant converter
    std::uint32_t variant = 0;            // the variant index inside its enum
    Type from;
    Type to;
};

// A FieldExpr: `derefs` when the base was a handle; `referent` for `.value` on a
// handle (§4.4), else `index` is the field's position in its struct.
struct FieldAccess {
    bool derefs = false;
    bool referent = false;
    std::uint32_t index = 0;
};

// The value of an INT or FLOAT literal, or of a negative INT constant (§1.4,
// keyed by its UnaryExpr). Integers are two's complement bits (an Int32 is sign
// extended): `bits` the low 64, `wide` all 256, least significant limb first (an
// Int256 or UInt256 reads `wide`, INT-2); `real` holds a Float64.
struct Constant {
    std::uint64_t bits = 0;
    std::array<std::uint64_t, 4> wide{};
    double real = 0.0;
};

// A MatchStmt: `scrutinee` is the matched enum, Option or Result type; `by_ref`
// when the scrutinee is `ref x` and every binder is `Ref<P>` (§5.2).
struct MatchInfo {
    Type scrutinee;
    bool by_ref = false;
};

// A fn or entry item: parameter and return types, and its effect set (the
// declared one, or the computed one when the clause is missing).
struct FunctionInfo {
    std::vector<ParamSig> params;
    Type result;
    EffectSet effects = 0;
};

struct TypedProgram {
    // Every expression's type, except a converter reference (see `converters`).
    std::unordered_map<const ast::Expr*, Type> expr_types;
    std::unordered_map<const ast::Expr*, Signature> calls;
    // Keyed by the `map_error` argument expression.
    std::unordered_map<const ast::Expr*, Converter> converters;
    std::unordered_map<const ast::Expr*, FieldAccess> fields;
    // IndexExpr whose base was a handle, dereferenced one level.
    std::unordered_set<const ast::Expr*> index_derefs;
    // STD-2: IndexExpr `b[i]` on a `Bytes` (or a handle of one): it reads the byte as an
    // `Int64` and is never a place with an address (assignment, `ref` and `mut` are
    // AZ-E0303).
    std::unordered_set<const ast::Expr*> byte_indexes;
    std::unordered_map<const ast::Expr*, Constant> constants;
    std::unordered_map<const ast::MatchStmt*, MatchInfo> matches;
    std::unordered_map<const ast::Item*, FunctionInfo> functions;
    // Every TypeExpr of the file that denotes a valid type.
    std::unordered_map<const ast::TypeExpr*, Type> type_exprs;
    // Struct items: field types in declaration order. Enum items: payload types
    // in variant order (empty for a payload-less variant). Semantic items: the
    // base type.
    std::unordered_map<const ast::Item*, std::vector<std::optional<Type>>> members;
    // Indexed like ResolvedProgram::locals: parameters, lets, `for` variables
    // and pattern binders.
    std::vector<Type> local_types;
    const ast::Item* entry = nullptr;  // the first `entry main`, if any

    const Type* type_of(const ast::Expr& expr) const;
    const Signature* call(const ast::Expr& expr) const;
    const Type* local_type(std::uint32_t local) const;

    // §4.3 capabilities. The error type has every capability, so a reported
    // error never causes a second one.
    bool is_copy(const Type& type) const;
    bool has_equality(const Type& type) const;
    static bool is_orderable(const Type& type);
    // The base `B` of a semantic type; null for any other type.
    const Type* semantic_base(const Type& type) const;
};

// STD-5: the first `Own<...>` that `type` is or holds, in a type argument, a struct
// field, an enum payload or a semantic base, transitively; nullopt when it holds none.
// The search stops at a `Shared<T>`: a copy of that handle shares its read-only
// referent, as `p.clone()` does. `v.clone()` on a `List<T>` and `d.clone()` on a
// `Dictionary<K, V>` need nullopt for the element types (AZ-E0303 otherwise), and the
// AZ-E0602 `.clone()` fix is offered on those places only then. In typecheck_tables.cpp.
std::optional<Type> held_own(const TypedProgram& typed, const Type& type);

// Checks `file` per reference §4, §5.2-§5.4 and §5.7; see the stage split
// above. Without a SourceFile the source-byte checks listed above are skipped.
TypedProgram check_types(const ast::File& file, const ResolvedProgram& program,
                         DiagnosticSink& sink);
TypedProgram check_types(const SourceFile& source, const ast::File& file,
                         const ResolvedProgram& program, DiagnosticSink& sink);

// Modules (M1): what the checker of one module of a program takes from the
// modules checked before it (dependencies first). Every type is spelled as the
// checked module writes it (`Ledger.Journal`), so a call is checked against the
// callee's `pub` signature exactly as within one file.
struct ModuleTypes {
    // The functions and member types of the items of the other modules.
    std::unordered_map<const ast::Item*, FunctionInfo> functions;
    std::unordered_map<const ast::Item*, std::vector<std::optional<Type>>> members;
    // `path:line` of every item of the other modules: a diagnostic of a call to
    // one of them names the definition beside the use site (D10).
    std::unordered_map<const ast::Item*, std::string> locations;
    // False for a module another module uses: its `pub` functions are reachable
    // from those modules, so AZ-W0001 never reports them.
    bool is_root = true;
};

// check_types of one module of a program. The seeded functions and members are
// copied into the result, so it also answers for the items it uses. With empty
// imports and `is_root` set it reports exactly what check_types reports.
TypedProgram check_module_types(const SourceFile& source, const ast::File& file,
                                const ResolvedProgram& program, const ModuleTypes& imports,
                                DiagnosticSink& sink);

// §5.7: `azri run` needs an `entry main`; reports AZ-E0701 when `typed` has
// none. `check` and `test` never call it.
void report_missing_entry(const ast::File& file, const TypedProgram& typed, DiagnosticSink& sink);

}  // namespace azri
