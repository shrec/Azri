#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "azri/typecheck_internal.hpp"

// The §4.6 tables: the built-in functions, the built-in method names and the effect
// names. Moved out of typecheck_builtins.cpp, which checks the calls, by the 800-line
// limit (INT-2).

namespace azri::typecheck_detail {

namespace {

constexpr EffectSet bit(Effect effect) { return static_cast<EffectSet>(effect); }

constexpr std::array<std::string_view, 36> method_list{
    "to_string", "length",    "slice",     "byte_at",    "concat",   "clone",
    "to_int32",  "to_int64",  "to_uint64", "to_int256",  "to_uint256", "to_float64",
    "pop",       "is_some",   "is_none",   "is_ok",      "is_error", "ok_or",
    "map_error", "name",      "raw",       "split",      "join",     "contains",
    "starts_with", "ends_with", "find",    "trim",       "insert",   "remove_at",
    "clear",     "index_of",  "add",       "contains_key", "remove", "keys"};

}  // namespace

std::optional<BuiltinFunction> builtin_function(std::string_view name) {
    const auto make = [](BuiltinOp op, std::vector<std::string> params, EffectSet effects,
                         bool generic) {
        BuiltinFunction out;
        out.op = op;
        out.params = std::move(params);
        out.effects = effects;
        out.integer_generic = generic;
        return out;
    };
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
            return make(row.op, row.binary ? std::vector<std::string>{"a", "b"}
                                           : std::vector<std::string>{"a"},
                        0, true);
        }
    }
    if (name == "print") {
        return make(BuiltinOp::print, {"text"}, bit(Effect::io_stdout), false);
    }
    if (name == "print_error") {
        return make(BuiltinOp::print_error, {"text"}, bit(Effect::io_stderr), false);
    }
    if (name == "read_text_file") {
        return make(BuiltinOp::read_text_file, {"path"}, bit(Effect::io_fs), false);
    }
    if (name == "write_text_file") {
        return make(BuiltinOp::write_text_file, {"path", "text"}, bit(Effect::io_fs), false);
    }
    if (name == "args") {
        return make(BuiltinOp::args, {}, bit(Effect::process), false);
    }
    if (name == "read_stdin") {
        return make(BuiltinOp::read_stdin, {}, bit(Effect::process), false);
    }
    if (name == "panic") {
        return make(BuiltinOp::panic, {"message"}, 0, false);
    }
    if (name == "exit") {
        return make(BuiltinOp::exit, {"code"}, bit(Effect::process), false);
    }
    if (name == "is_ascii_digit") return make(BuiltinOp::is_ascii_digit, {"byte"}, 0, false);
    if (name == "is_ascii_letter") return make(BuiltinOp::is_ascii_letter, {"byte"}, 0, false);
    if (name == "is_ascii_space") return make(BuiltinOp::is_ascii_space, {"byte"}, 0, false);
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
