#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "azri/typecheck_internal.hpp"

// The §4.6 tables: the built-in functions, the built-in method names, the Float64
// methods and the effect names. Moved out of typecheck_builtins.cpp, which checks the
// calls, by the 800-line limit (INT-2, STD-1).

namespace azri::typecheck_detail {

namespace {

constexpr EffectSet bit(Effect effect) { return static_cast<EffectSet>(effect); }

constexpr std::array<std::string_view, 67> method_list{
    "to_string", "length",    "slice",     "byte_at",    "concat",   "clone",
    "to_int32",  "to_int64",  "to_uint64", "to_int256",  "to_uint256", "to_float64",
    "pop",       "is_some",   "is_none",   "is_ok",      "is_error", "ok_or",
    "map_error", "name",      "raw",       "split",      "join",     "contains",
    "starts_with", "ends_with", "find",    "trim",       "insert",   "remove_at",
    "clear",     "index_of",  "add",       "contains_key", "remove", "keys",
    "sqrt",      "floor",     "ceil",      "trunc",      "round",    "abs",
    "exp",       "ln",        "log10",     "log2",       "sin",      "cos",
    "tan",       "asin",      "acos",      "atan",       "pow",      "atan2",
    "rem",       "is_nan",    "is_infinite", "is_finite", "to_string_fixed",
    "to_string_exponent", "to_string_general", "code_points",
    "push",      "to_list",   "to_utf8",   "to_bytes",   // STD-2
    "to_bits"};                                          // STD-4

// The result type of a built-in function (§4.6).
enum class Shape : std::uint8_t {
    unit,
    boolean,
    int64,
    option_string,
    list_string,
    result_string,
    result_unit,
    result_list,
    bytes,         // STD-2
    result_bytes,  // STD-2
};

Type list_of_strings() {
    std::vector<Type> items;
    items.push_back(make_type(TypeTag::string));
    return make_type(TypeTag::vector, std::move(items));
}

Type shape_type(Shape shape) {
    switch (shape) {
        case Shape::boolean:
            return make_type(TypeTag::boolean);
        case Shape::int64:
            return make_type(TypeTag::int64);
        case Shape::option_string:
            return option_of(make_type(TypeTag::string));
        case Shape::list_string:
            return list_of_strings();
        case Shape::result_string:
            return result_of(make_type(TypeTag::string), make_type(TypeTag::io_error));
        case Shape::result_unit:
            return result_of(make_type(TypeTag::unit), make_type(TypeTag::io_error));
        case Shape::result_list:
            return result_of(list_of_strings(), make_type(TypeTag::io_error));
        case Shape::bytes:
            return make_type(TypeTag::bytes);
        case Shape::result_bytes:
            return result_of(make_type(TypeTag::bytes), make_type(TypeTag::io_error));
        case Shape::unit:
            break;
    }
    return make_type(TypeTag::unit);
}

// One built-in function other than the integer generics: its parameter names (an
// empty name is no parameter), their type (but `data`, STD-2), its result and effects.
struct FunctionRow {
    std::string_view name;
    BuiltinOp op;
    std::array<std::string_view, 2> params;
    TypeTag param_type;
    Shape result;
    EffectSet effects;
};

constexpr EffectSet kFs = bit(Effect::io_fs);
constexpr EffectSet kProcess = bit(Effect::process);
constexpr TypeTag kText = TypeTag::string;

constexpr std::array<FunctionRow, 27> function_rows{{
    {"print", BuiltinOp::print, {"text", ""}, kText, Shape::unit, bit(Effect::io_stdout)},
    {"print_error", BuiltinOp::print_error, {"text", ""}, kText, Shape::unit,
     bit(Effect::io_stderr)},
    {"read_text_file", BuiltinOp::read_text_file, {"path", ""}, kText, Shape::result_string, kFs},
    {"write_text_file", BuiltinOp::write_text_file, {"path", "text"}, kText, Shape::result_unit,
     kFs},
    {"args", BuiltinOp::args, {"", ""}, kText, Shape::list_string, kProcess},
    {"read_stdin", BuiltinOp::read_stdin, {"", ""}, kText, Shape::result_string, kProcess},
    {"panic", BuiltinOp::panic, {"message", ""}, kText, Shape::unit, 0},
    {"exit", BuiltinOp::exit, {"code", ""}, TypeTag::int32, Shape::unit, kProcess},
    {"is_ascii_digit", BuiltinOp::is_ascii_digit, {"byte", ""}, TypeTag::int64, Shape::boolean, 0},
    {"is_ascii_letter", BuiltinOp::is_ascii_letter, {"byte", ""}, TypeTag::int64, Shape::boolean,
     0},
    {"is_ascii_space", BuiltinOp::is_ascii_space, {"byte", ""}, TypeTag::int64, Shape::boolean, 0},
    {"from_code_point", BuiltinOp::from_code_point, {"code", ""}, TypeTag::int64,
     Shape::option_string, 0},
    {"env_var", BuiltinOp::env_var, {"name", ""}, kText, Shape::option_string, kProcess},
    {"now_unix_millis", BuiltinOp::now_unix_millis, {"", ""}, kText, Shape::int64, kProcess},
    {"monotonic_nanos", BuiltinOp::monotonic_nanos, {"", ""}, kText, Shape::int64, kProcess},
    {"file_exists", BuiltinOp::file_exists, {"path", ""}, kText, Shape::boolean, kFs},
    {"remove_file", BuiltinOp::remove_file, {"path", ""}, kText, Shape::result_unit, kFs},
    {"rename_file", BuiltinOp::rename_file, {"from", "to"}, kText, Shape::result_unit, kFs},
    {"append_text_file", BuiltinOp::append_text_file, {"path", "text"}, kText, Shape::result_unit,
     kFs},
    {"create_dir", BuiltinOp::create_dir, {"path", ""}, kText, Shape::result_unit, kFs},
    {"list_dir", BuiltinOp::list_dir, {"path", ""}, kText, Shape::result_list, kFs},
    // STD-2: the byte I/O; a parameter named `data` is a Bytes (builtin_function).
    {"read_file_bytes", BuiltinOp::read_file_bytes, {"path", ""}, kText, Shape::result_bytes,
     kFs},
    {"write_file_bytes", BuiltinOp::write_file_bytes, {"path", "data"}, kText,
     Shape::result_unit, kFs},
    {"append_file_bytes", BuiltinOp::append_file_bytes, {"path", "data"}, kText,
     Shape::result_unit, kFs},
    {"read_stdin_bytes", BuiltinOp::read_stdin_bytes, {"", ""}, kText, Shape::bytes, kProcess},
    {"write_stdout", BuiltinOp::write_stdout, {"data", ""}, kText, Shape::unit,
     bit(Effect::io_stdout)},
    {"write_stderr", BuiltinOp::write_stderr, {"data", ""}, kText, Shape::unit,
     bit(Effect::io_stderr)},
}};

// One Float64 method (STD-1): its one parameter (empty name: none) and result.
struct FloatRow {
    std::string_view name;
    BuiltinOp op;
    std::string_view parameter;
    TypeTag parameter_type;
    TypeTag result;
};

constexpr TypeTag kReal = TypeTag::float64;

constexpr std::array<FloatRow, 26> float_rows{{
    {"sqrt", BuiltinOp::float_sqrt, "", kReal, kReal},
    {"floor", BuiltinOp::float_floor, "", kReal, kReal},
    {"ceil", BuiltinOp::float_ceil, "", kReal, kReal},
    {"trunc", BuiltinOp::float_trunc, "", kReal, kReal},
    {"round", BuiltinOp::float_round, "", kReal, kReal},
    {"abs", BuiltinOp::float_abs, "", kReal, kReal},
    {"exp", BuiltinOp::float_exp, "", kReal, kReal},
    {"ln", BuiltinOp::float_ln, "", kReal, kReal},
    {"log10", BuiltinOp::float_log10, "", kReal, kReal},
    {"log2", BuiltinOp::float_log2, "", kReal, kReal},
    {"sin", BuiltinOp::float_sin, "", kReal, kReal},
    {"cos", BuiltinOp::float_cos, "", kReal, kReal},
    {"tan", BuiltinOp::float_tan, "", kReal, kReal},
    {"asin", BuiltinOp::float_asin, "", kReal, kReal},
    {"acos", BuiltinOp::float_acos, "", kReal, kReal},
    {"atan", BuiltinOp::float_atan, "", kReal, kReal},
    {"pow", BuiltinOp::float_pow, "y", kReal, kReal},
    {"atan2", BuiltinOp::float_atan2, "x", kReal, kReal},
    {"rem", BuiltinOp::float_rem, "y", kReal, kReal},
    {"is_nan", BuiltinOp::float_is_nan, "", kReal, TypeTag::boolean},
    {"is_infinite", BuiltinOp::float_is_infinite, "", kReal, TypeTag::boolean},
    {"is_finite", BuiltinOp::float_is_finite, "", kReal, TypeTag::boolean},
    {"to_string_fixed", BuiltinOp::float_to_string_fixed, "digits", TypeTag::int64, kText},
    {"to_string_exponent", BuiltinOp::float_to_string_exponent, "digits", TypeTag::int64, kText},
    {"to_string_general", BuiltinOp::float_to_string_general, "precision", TypeTag::int64, kText},
    {"to_bits", BuiltinOp::float_to_bits, "", kReal, TypeTag::uint64},  // STD-4
}};

// STD-3: `run_process(program: String, args: List<String>, input: Bytes)
// -> Result<ProcessResult, IoError>`, the one built-in with the effect `process.spawn`.
BuiltinFunction run_process_function() {
    BuiltinFunction out;
    out.op = BuiltinOp::run_process;
    out.params = {"program", "args", "input"};
    out.param_types.push_back(make_type(TypeTag::string));
    out.param_types.push_back(list_of_strings());
    out.param_types.push_back(make_type(TypeTag::bytes));
    out.result = result_of(make_type(TypeTag::process_result), make_type(TypeTag::io_error));
    out.effects = bit(Effect::process_spawn);
    return out;
}

}  // namespace

std::optional<BuiltinFunction> builtin_function(std::string_view name) {
    struct Generic {
        std::string_view name;
        BuiltinOp op;
        bool binary;
    };
    constexpr std::array<Generic, 10> generics{{
        {"checked_add", BuiltinOp::checked_add, true},
        {"checked_sub", BuiltinOp::checked_sub, true},
        {"checked_mul", BuiltinOp::checked_mul, true},
        {"checked_div", BuiltinOp::checked_div, true},
        {"checked_rem", BuiltinOp::checked_rem, true},
        {"checked_neg", BuiltinOp::checked_neg, false},
        {"wrapping_add", BuiltinOp::wrapping_add, true},
        {"wrapping_sub", BuiltinOp::wrapping_sub, true},
        {"wrapping_mul", BuiltinOp::wrapping_mul, true},
        {"wrapping_neg", BuiltinOp::wrapping_neg, false},
    }};
    for (const Generic& row : generics) {
        if (row.name == name) {
            BuiltinFunction out;
            out.op = row.op;
            out.params = row.binary ? std::vector<std::string>{"a", "b"}
                                    : std::vector<std::string>{"a"};
            out.integer_generic = true;
            return out;
        }
    }
    if (name == "run_process") {
        return run_process_function();  // STD-3: three parameters, one a List<String>
    }
    for (const FunctionRow& row : function_rows) {
        if (row.name != name) {
            continue;
        }
        BuiltinFunction out;
        out.op = row.op;
        for (const std::string_view entry : row.params) {
            if (!entry.empty()) {
                out.params.emplace_back(entry);
                // STD-2: `data` is the one parameter of another type than the row's.
                out.param_types.push_back(make_type(entry == "data" ? TypeTag::bytes : row.param_type));
            }
        }
        out.result = shape_type(row.result);
        out.effects = row.effects;
        return out;
    }
    return std::nullopt;
}

std::optional<Signature> float_method(const Type& receiver, std::string_view name) {
    for (const FloatRow& row : float_rows) {
        if (row.name != name) {
            continue;
        }
        Signature out;
        out.op = row.op;
        out.receiver = receiver;
        out.result = make_type(row.result);
        if (!row.parameter.empty()) {
            out.params.push_back(param(std::string(row.parameter), make_type(row.parameter_type)));
        }
        return out;
    }
    return std::nullopt;
}

bool is_builtin_method_name(std::string_view name) {
    for (const std::string_view entry : method_list) {
        if (entry == name) {
            return true;
        }
    }
    return false;
}

std::optional<Effect> parse_effect(std::string_view name) {
    if (name == "io.stdout") {
        return Effect::io_stdout;
    }
    if (name == "io.stderr") {
        return Effect::io_stderr;
    }
    if (name == "io.fs") {
        return Effect::io_fs;
    }
    if (name == "process") {
        return Effect::process;
    }
    if (name == "process.spawn") {  // STD-3: starting programs, not implied by `process`
        return Effect::process_spawn;
    }
    return std::nullopt;
}

std::vector<std::string> method_names(const TypedProgram& typed, const Type& receiver) {
    std::vector<std::string> out;
    for (const std::string_view name : method_list) {
        if (method_on(typed, receiver, name)) {
            out.emplace_back(name);
        }
    }
    return out;
}

}  // namespace azri::typecheck_detail

namespace azri {

namespace {

// held_own's walk. `visiting` holds the user types on the current path, so a type
// that reaches itself (through a List field, say) is walked once.
std::optional<Type> own_in(const TypedProgram& typed, const Type& type,
                           std::vector<const ast::Item*>& visiting) {
    if (type.tag == TypeTag::own) {
        return type;
    }
    if (type.tag == TypeTag::shared) {
        return std::nullopt;
    }
    if (type.tag == TypeTag::structure || type.tag == TypeTag::enumeration ||
        type.tag == TypeTag::semantic) {
        for (const ast::Item* item : visiting) {
            if (item == type.item) {
                return std::nullopt;
            }
        }
        const auto found = typed.members.find(type.item);
        if (found == typed.members.end()) {
            return std::nullopt;
        }
        visiting.push_back(type.item);
        std::optional<Type> out;
        for (const std::optional<Type>& member : found->second) {
            if (member) {
                out = own_in(typed, *member, visiting);
            }
            if (out) {
                break;
            }
        }
        visiting.pop_back();
        return out;
    }
    for (const Type& arg : type.args) {
        if (std::optional<Type> out = own_in(typed, arg, visiting)) {
            return out;
        }
    }
    return std::nullopt;
}

}  // namespace

std::optional<Type> held_own(const TypedProgram& typed, const Type& type) {
    std::vector<const ast::Item*> visiting;
    return own_in(typed, type, visiting);
}

}  // namespace azri
