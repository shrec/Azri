#include <array>
#include <cstddef>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "azri/typecheck_internal.hpp"

// The built-in operations of reference §4.6, calls of user and built-in
// functions, methods and type-qualified operations, and argument lists
// (AZ-E0107, AZ-E0108, AZ-E0308). Struct literals (AZ-E0109) and `map_error`
// converters (AZ-E0319) are in typecheck_expr.cpp.

namespace azri::typecheck_detail {

constexpr std::size_t no_skip = std::numeric_limits<std::size_t>::max();

constexpr EffectSet bit(Effect effect) { return static_cast<EffectSet>(effect); }

constexpr std::array<std::string_view, 27> method_list{
    "to_string", "length",   "slice",    "byte_at",  "concat", "clone",  "to_int32",
    "to_int64",  "to_uint64", "to_float64", "push",   "pop",    "is_some", "is_none",
    "is_ok",     "is_error", "ok_or",    "map_error", "name",  "raw",     "split",
    "join",      "contains", "starts_with", "ends_with", "find", "trim"};

ParamSig param(std::string name, Type type) {
    ParamSig out;
    out.name = std::move(name);
    out.type = std::move(type);
    return out;
}

Signature method(BuiltinOp op, const Type& receiver, Type result,
                 std::vector<ParamSig> params = {}) {
    Signature out;
    out.op = op;
    out.receiver = receiver;
    out.result = std::move(result);
    out.params = std::move(params);
    return out;
}

Type option_of(Type inner) {
    std::vector<Type> args;
    args.push_back(std::move(inner));
    return make_type(TypeTag::option, std::move(args));
}

Type result_of(Type ok, Type error) {
    std::vector<Type> args;
    args.push_back(std::move(ok));
    args.push_back(std::move(error));
    return make_type(TypeTag::result, std::move(args));
}

// `split`, `contains`, `starts_with`, `ends_with`, `find` and `trim` (§4.6).
std::optional<Signature> text_method(const Type& receiver, std::string_view name) {
    const Type string = make_type(TypeTag::string);
    if (name == "trim") {
        return method(BuiltinOp::string_trim, receiver, string);
    }
    if (name == "split") {
        std::vector<Type> pieces;
        pieces.push_back(string);
        return method(BuiltinOp::string_split, receiver,
                      make_type(TypeTag::vector, std::move(pieces)), {param("separator", string)});
    }
    if (name == "find") {
        return method(BuiltinOp::string_find, receiver, option_of(make_type(TypeTag::int64)),
                      {param("part", string)});
    }
    struct Test {
        std::string_view name;
        BuiltinOp op;
        std::string_view parameter;
    };
    constexpr std::array<Test, 3> tests{{{"contains", BuiltinOp::string_contains, "part"},
                                         {"starts_with", BuiltinOp::string_starts_with, "prefix"},
                                         {"ends_with", BuiltinOp::string_ends_with, "suffix"}}};
    for (const Test& test : tests) {
        if (test.name == name) {
            return method(test.op, receiver, make_type(TypeTag::boolean),
                          {param(std::string(test.parameter), string)});
        }
    }
    return std::nullopt;
}

std::optional<Signature> string_method(const Type& receiver, std::string_view name) {
    const Type int64 = make_type(TypeTag::int64);
    const Type string = make_type(TypeTag::string);
    if (name == "length") {
        return method(BuiltinOp::string_length, receiver, int64);
    }
    if (name == "slice") {
        return method(BuiltinOp::string_slice, receiver, string,
                      {param("start", int64), param("end", int64)});
    }
    if (name == "byte_at") {
        return method(BuiltinOp::string_byte_at, receiver, int64, {param("index", int64)});
    }
    if (name == "concat") {
        return method(BuiltinOp::string_concat, receiver, string, {param("other", string)});
    }
    if (name == "clone") {
        return method(BuiltinOp::string_clone, receiver, string);
    }
    if (name == "to_int32") {
        return method(BuiltinOp::string_to_int32, receiver, option_of(make_type(TypeTag::int32)));
    }
    if (name == "to_int64") {
        return method(BuiltinOp::string_to_int64, receiver, option_of(int64));
    }
    if (name == "to_uint64") {
        return method(BuiltinOp::string_to_uint64, receiver, option_of(make_type(TypeTag::uint64)));
    }
    if (name == "to_float64") {
        return method(BuiltinOp::string_to_float64, receiver,
                      option_of(make_type(TypeTag::float64)));
    }
    return text_method(receiver, name);
}

std::optional<Signature> container_method(const Type& receiver, std::string_view name) {
    const Type boolean = make_type(TypeTag::boolean);
    const Type& inner = receiver.args.front();
    if (receiver.tag == TypeTag::vector) {
        if (name == "join" && inner.tag == TypeTag::string) {  // read-only, not mutating
            return method(BuiltinOp::vector_join, receiver, inner, {param("separator", inner)});
        }
        std::optional<Signature> out;
        if (name == "length") {
            out = method(BuiltinOp::vector_length, receiver, make_type(TypeTag::int64));
        } else if (name == "push") {
            out = method(BuiltinOp::vector_push, receiver, make_type(TypeTag::unit),
                         {param("x", inner)});
        } else if (name == "pop") {
            out = method(BuiltinOp::vector_pop, receiver, option_of(inner));
        }
        if (out && name != "length") {
            out->mutating = true;
        }
        return out;
    }
    std::optional<Signature> out;
    if (receiver.tag == TypeTag::option) {
        if (name == "is_some") {
            out = method(BuiltinOp::is_some, receiver, boolean);
        } else if (name == "is_none") {
            out = method(BuiltinOp::is_none, receiver, boolean);
        } else if (name == "ok_or") {
            out = method(BuiltinOp::ok_or, receiver, result_of(inner, error_type()),
                         {param("e", error_type())});
            out->consumes_receiver = true;
        }
    } else if (receiver.tag == TypeTag::result && receiver.args.size() == 2) {
        if (name == "is_ok") {
            out = method(BuiltinOp::is_ok, receiver, boolean);
        } else if (name == "is_error") {
            out = method(BuiltinOp::is_error, receiver, boolean);
        } else if (name == "map_error") {
            out = method(BuiltinOp::map_error, receiver, result_of(inner, error_type()),
                         {param("c", error_type())});
            out->consumes_receiver = true;
        }
    } else if (receiver.tag == TypeTag::shared && name == "clone") {
        out = method(BuiltinOp::shared_clone, receiver, receiver);
    }
    return out;
}

std::string name_list(const std::vector<ParamSig>& params) {
    std::string out;
    for (const ParamSig& entry : params) {
        if (!out.empty()) {
            out += ", ";
        }
        out += "`" + entry.name + "`";
    }
    return out.empty() ? "no names" : out;
}

// ---------------------------------------------------------------------------
// §4.6 tables.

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
    if (name == "panic") {
        return make(BuiltinOp::panic, {"message"}, 0, false);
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

std::optional<Signature> method_on(const TypedProgram& typed, const Type& receiver,
                                   std::string_view name) {
    const TypeTag tag = receiver.tag;
    if (name == "to_string" && (is_integer(receiver) || tag == TypeTag::float64 ||
                                tag == TypeTag::boolean)) {
        return method(BuiltinOp::to_string, receiver, make_type(TypeTag::string));
    }
    if (tag == TypeTag::string) {
        return string_method(receiver, name);
    }
    if ((tag == TypeTag::vector || tag == TypeTag::option || tag == TypeTag::result ||
         tag == TypeTag::shared) &&
        !receiver.args.empty()) {
        return container_method(receiver, name);
    }
    if ((tag == TypeTag::enumeration || tag == TypeTag::exit_code || tag == TypeTag::io_error) &&
        name == "name") {
        return method(BuiltinOp::enum_name, receiver, make_type(TypeTag::string));
    }
    if (tag == TypeTag::semantic && name == "raw") {
        if (const Type* base = typed.semantic_base(receiver)) {
            return method(BuiltinOp::semantic_raw, receiver, *base);
        }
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

// ---------------------------------------------------------------------------
// Calls of user and built-in functions.

void Checker::record_site(const ast::Expr& call, const ast::Item* callee, EffectSet effects,
                          const std::string& name, bool converter) {
    CallSite site;
    site.caller = item_;
    site.test_case = test_case_;
    site.expr = &call;
    site.callee = callee;
    site.builtin_effects = effects;
    site.name = name;
    site.span = call.span;
    site.context = context_;
    site.converter = converter;
    sites_.push_back(std::move(site));
}

Type Checker::node(const ast::CallExpr& n, const ast::Expr& e, const Type*) {
    const ValueBinding* binding = program_.value(e);
    if (binding != nullptr && binding->kind == ValueKind::function && binding->function != nullptr) {
        return user_call(n, e, *binding->function);
    }
    if (binding != nullptr && binding->kind == ValueKind::builtin_function) {
        return builtin_call(n, e, binding->name);
    }
    if (binding != nullptr && binding->kind == ValueKind::local) {
        const Type* local = out_.local_type(binding->local);
        report("AZ-E0303",
               "operator or method not defined for the operand type: `" + n.callee.name +
                   "` is a local of type `" + (local != nullptr ? type_text(*local) : "?") +
                   "`, not a function",
               n.callee.span);
    }
    check_arg_values(n.args, {}, false, no_skip);
    return error_;
}

Type Checker::user_call(const ast::CallExpr& n, const ast::Expr& e, const ast::Item& function) {
    const auto found = out_.functions.find(&function);
    if (found == out_.functions.end()) {
        check_arg_values(n.args, {}, false, no_skip);
        return error_;
    }
    const std::vector<ParamSig> params = found->second.params;
    const Type result = found->second.result;
    check_args(n.args, params, true, e, n.callee.name);
    Signature signature;
    signature.function = &function;
    signature.params = params;
    signature.result = result;
    signature.named = true;
    out_.calls[&e] = std::move(signature);
    record_site(e, &function, 0, n.callee.name, false);
    return result;
}

Type Checker::builtin_call(const ast::CallExpr& n, const ast::Expr& e, std::string_view name) {
    const std::optional<BuiltinFunction> builtin = builtin_function(name);
    if (!builtin) {
        check_arg_values(n.args, {}, false, no_skip);
        return error_;
    }
    if (builtin->integer_generic) {
        return generic_integer_call(n, e, *builtin);
    }
    const bool byte = !builtin->params.empty() && builtin->params.front() == "byte";
    std::vector<ParamSig> params;
    for (const std::string& entry : builtin->params) {
        params.push_back(param(entry, make_type(byte ? TypeTag::int64 : TypeTag::string)));
    }
    check_args(n.args, params, false, e, std::string(name));
    Signature signature;
    signature.op = builtin->op;
    signature.params = std::move(params);
    signature.effects = builtin->effects;
    switch (builtin->op) {
    case BuiltinOp::read_text_file:
        signature.result = result_of(make_type(TypeTag::string), make_type(TypeTag::io_error));
        break;
    case BuiltinOp::write_text_file:
        signature.result = result_of(make_type(TypeTag::unit), make_type(TypeTag::io_error));
        break;
    case BuiltinOp::args: {
        std::vector<Type> args;
        args.push_back(make_type(TypeTag::string));
        signature.result = make_type(TypeTag::vector, std::move(args));
        break;
    }
    default:
        signature.result = make_type(byte ? TypeTag::boolean : TypeTag::unit);
        break;
    }
    Type result = signature.result;
    out_.calls[&e] = std::move(signature);
    record_site(e, nullptr, builtin->effects, std::string(name), false);
    return result;
}

// `checked_*` and `wrapping_*` (§4.6): `I` is the type of the first argument
// whose type is determinable without context (§5.2).
Type Checker::generic_integer_call(const ast::CallExpr& n, const ast::Expr& e,
                                   const BuiltinFunction& builtin) {
    std::size_t chosen = no_skip;
    Type integer = error_;
    for (std::size_t i = 0; i < n.args.size(); ++i) {
        if (n.args[i].value && !needs_context(*n.args[i].value)) {
            chosen = i;
            break;
        }
    }
    if (chosen == no_skip && !n.args.empty() && n.args.front().value) {
        chosen = 0;
    }
    if (chosen != no_skip) {
        integer = expr(*n.args[chosen].value, nullptr);
        if (!is_error(integer) && !is_integer(integer)) {
            report("AZ-E0301",
                   "type mismatch: expected an integer type (`Int32`, `Int64` or `UInt64`), found `" +
                       type_text(integer) + "`",
                   n.args[chosen].value->span);
            integer = error_;
        }
    }
    std::vector<ParamSig> params;
    for (const std::string& entry : builtin.params) {
        params.push_back(param(entry, integer));
    }
    const bool shape_ok = check_arg_shape(n.args, params, false, e, n.callee.name);
    check_arg_values(n.args, params, shape_ok, chosen);
    const bool checked = builtin.op == BuiltinOp::checked_add || builtin.op == BuiltinOp::checked_sub ||
                         builtin.op == BuiltinOp::checked_mul || builtin.op == BuiltinOp::checked_div ||
                         builtin.op == BuiltinOp::checked_rem || builtin.op == BuiltinOp::checked_neg;
    Signature signature;
    signature.op = builtin.op;
    signature.params = std::move(params);
    signature.result = checked ? option_of(integer) : integer;
    Type result = signature.result;
    out_.calls[&e] = std::move(signature);
    record_site(e, nullptr, 0, n.callee.name, false);
    return result;
}

// ---------------------------------------------------------------------------
// Argument lists: form (AZ-E0107), then count (AZ-E0308), then names
// (AZ-E0108); one code per call.

bool Checker::check_arg_shape(const std::vector<ast::Arg>& args,
                              const std::vector<ParamSig>& params, bool named,
                              const ast::Expr& call, const std::string& callee) {
    const ast::Arg* wrong = nullptr;
    for (const ast::Arg& arg : args) {
        if (arg.name.has_value() != named) {
            wrong = &arg;
            break;
        }
    }
    if (wrong != nullptr) {
        std::optional<Fix> fix;
        if (named && args.size() == params.size()) {
            Fix add{"add the parameter names", {}};
            bool fits = true;
            for (std::size_t i = 0; i < args.size(); ++i) {
                if (args[i].name) {
                    fits = fits && args[i].name->name == params[i].name;
                } else if (args[i].value) {
                    const std::uint32_t at = args[i].value->span.start;
                    add.edits.push_back(TextEdit{Span{at, at}, params[i].name + ": "});
                }
            }
            if (fits) {
                fix = std::move(add);
            }
        } else if (!named) {
            Fix remove{"delete the argument names", {}};
            for (const ast::Arg& arg : args) {
                if (arg.name && arg.value) {
                    remove.edits.push_back(
                        TextEdit{Span{arg.name->span.start, arg.value->span.start}, ""});
                }
            }
            fix = std::move(remove);
        }
        report("AZ-E0107",
               "positional argument where named ones are required, or the reverse: `" + callee +
                   (named ? "` takes named arguments" : "` takes positional arguments"),
               wrong->span, std::move(fix));
        return false;
    }
    if (args.size() != params.size()) {
        report("AZ-E0308",
               "wrong number of arguments: `" + callee + "` takes " +
                   std::to_string(params.size()) + ", found " + std::to_string(args.size()),
               call.span);
        return false;
    }
    if (!named) {
        return true;
    }
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i].name->name != params[i].name) {
            std::vector<Span> spans;
            std::vector<std::string> names;
            for (const ast::Arg& arg : args) {
                spans.push_back(arg.span);
                names.push_back(arg.name->name);
            }
            report("AZ-E0108",
                   "named arguments missing, unknown, duplicated or out of order: `" + callee +
                       "` expects " + name_list(params),
                   args[i].name->span, reorder_fix(spans, names, params));
            return false;
        }
    }
    return true;
}

void Checker::check_arg_values(const std::vector<ast::Arg>& args,
                               const std::vector<ParamSig>& params, bool shape_ok,
                               std::size_t skip) {
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (i == skip) {
            continue;
        }
        const ast::Arg& arg = args[i];
        const ParamSig* target = nullptr;
        if (shape_ok && i < params.size()) {
            target = &params[i];
        } else if (arg.name) {
            for (const ParamSig& candidate : params) {
                if (candidate.name == arg.name->name) {
                    target = &candidate;
                    break;
                }
            }
        } else if (i < params.size()) {
            target = &params[i];
        }
        if (target != nullptr) {
            check_value(arg.value, target->type);
        } else {
            expr_ptr(arg.value, &error_);
        }
    }
}

bool Checker::check_args(const std::vector<ast::Arg>& args, const std::vector<ParamSig>& params,
                         bool named, const ast::Expr& call, const std::string& callee) {
    const bool shape_ok = check_arg_shape(args, params, named, call, callee);
    check_arg_values(args, params, shape_ok, no_skip);
    return shape_ok;
}

// Reorders the written items into declaration order when the name set matches
// exactly (AZ-E0108, AZ-E0109); needs the source bytes.
std::optional<Fix> Checker::reorder_fix(const std::vector<Span>& spans,
                                        const std::vector<std::string>& names,
                                        const std::vector<ParamSig>& params) const {
    if (source_ == nullptr || names.size() != params.size() || spans.size() != names.size()) {
        return std::nullopt;
    }
    std::vector<std::size_t> written(params.size(), no_skip);
    for (std::size_t i = 0; i < names.size(); ++i) {
        std::size_t slot = no_skip;
        for (std::size_t j = 0; j < params.size(); ++j) {
            if (params[j].name == names[i]) {
                slot = j;
                break;
            }
        }
        if (slot == no_skip || written[slot] != no_skip) {
            return std::nullopt;
        }
        written[slot] = i;
    }
    Fix fix{"reorder to declaration order", {}};
    for (std::size_t j = 0; j < params.size(); ++j) {
        if (written[j] != j) {
            fix.edits.push_back(TextEdit{spans[j], text_of(spans[written[j]])});
        }
    }
    if (fix.edits.empty()) {
        return std::nullopt;
    }
    return fix;
}

// ---------------------------------------------------------------------------
// Methods (§4.4 auto-dereference, §4.6 rows).

Type Checker::node(const ast::MethodCallExpr& n, const ast::Expr& e, const Type*) {
    return method_call(n, e);
}

Type Checker::method_call(const ast::MethodCallExpr& n, const ast::Expr& e) {
    const Type receiver = expr_ptr(n.receiver, nullptr);
    if (is_error(receiver)) {
        check_arg_values(n.args, {}, false, no_skip);
        // §5.2: `to_string()` on an untyped literal receiver is still a String.
        if (n.method.name == "to_string" && n.args.empty()) {
            return make_type(TypeTag::string);
        }
        return error_;
    }
    std::optional<Signature> signature = method_on(out_, receiver, n.method.name);
    bool derefs = false;
    if (!signature && is_handle(receiver)) {
        signature = method_on(out_, receiver.args.front(), n.method.name);
        derefs = signature.has_value();
    }
    if (!signature) {
        unknown_method(n, receiver);
        check_arg_values(n.args, {}, false, no_skip);
        return error_;
    }
    signature->receiver_derefs = derefs;
    if (signature->op == BuiltinOp::ok_or) {
        return ok_or_call(n, e, std::move(*signature));
    }
    if (signature->op == BuiltinOp::map_error) {
        return map_error_call(n, e, std::move(*signature));
    }
    check_args(n.args, signature->params, false, e, n.method.name);
    Type result = signature->result;
    out_.calls[&e] = std::move(*signature);
    return result;
}

// A known method name on a type without it is AZ-E0303 (§4.5); any other name
// is AZ-E0201 with the single near candidate among the receiver's methods.
void Checker::unknown_method(const ast::MethodCallExpr& n, const Type& receiver) {
    const std::string& name = n.method.name;
    if (is_builtin_method_name(name)) {
        report("AZ-E0303",
               "operator or method not defined for the operand type: method `" + name +
                   "` on `" + type_text(receiver) + "`",
               n.method.span);
        return;
    }
    detail::Candidates candidates;
    for (const std::string& entry : method_names(out_, receiver)) {
        detail::add_plain(candidates, entry);
    }
    if (is_handle(receiver)) {
        for (const std::string& entry : method_names(out_, receiver.args.front())) {
            detail::add_plain(candidates, entry);
        }
    }
    std::optional<Fix> fix;
    if (const auto candidate = detail::single_candidate(name, candidates)) {
        fix = detail::replace_fix(n.method.span, name, *candidate);
    }
    report("AZ-E0201", "unresolved method `" + name + "` on `" + type_text(receiver) + "`",
           n.method.span, std::move(fix));
}

// `o.ok_or(e)`: `E` is the argument's own type; §5.2 lists no expected type.
Type Checker::ok_or_call(const ast::MethodCallExpr& n, const ast::Expr& e, Signature signature) {
    Type error = error_;
    if (check_arg_shape(n.args, signature.params, false, e, n.method.name)) {
        error = expr_ptr(n.args.front().value, nullptr);
    } else {
        check_arg_values(n.args, {}, false, no_skip);
    }
    signature.params.front().type = error;
    signature.result = result_of(signature.receiver.args.front(), error);
    Type result = signature.result;
    out_.calls[&e] = std::move(signature);
    return result;
}

Type Checker::map_error_call(const ast::MethodCallExpr& n, const ast::Expr& e,
                             Signature signature) {
    const Type from = signature.receiver.args.back();
    Type to = error_;
    if (check_arg_shape(n.args, signature.params, false, e, n.method.name)) {
        if (n.args.front().value) {
            const ast::Expr& argument = *n.args.front().value;
            if (std::optional<Converter> found = converter(argument, from)) {
                to = found->to;
                out_.converters[&argument] = std::move(*found);
            }
        }
    } else {
        check_arg_values(n.args, {}, false, no_skip);
    }
    signature.params.front().type = from;
    signature.result = result_of(signature.receiver.args.front(), to);
    Type result = signature.result;
    out_.calls[&e] = std::move(signature);
    return result;
}

// ---------------------------------------------------------------------------
// Type-qualified operations: `from`, `checked_from`, `round_from`, `empty`,
// `create` (§4.4-§4.6).

Type Checker::node(const ast::StaticCallExpr& n, const ast::Expr& e, const Type*) {
    return static_call(n, e);
}

Type Checker::static_call(const ast::StaticCallExpr& n, const ast::Expr& e) {
    const Type type = resolve_type(n.type);
    std::optional<Signature> signature;
    if (!is_error(type)) {
        signature = static_signature(n, type);
    }
    if (!signature) {
        check_arg_values(n.args, {}, false, no_skip);
        return error_;
    }
    const BuiltinOp op = signature->op;
    if (op == BuiltinOp::checked_from || op == BuiltinOp::round_from) {
        if (!check_arg_shape(n.args, signature->params, false, e, n.method.name)) {
            check_arg_values(n.args, {}, false, no_skip);
        } else {
            const Type found = expr_ptr(n.args.front().value, nullptr);
            const bool accepted =
                op == BuiltinOp::checked_from
                    ? (is_integer(found) || found.tag == TypeTag::float64) && !identical(found, type)
                    : found.tag == TypeTag::int64 || found.tag == TypeTag::uint64;
            if (!is_error(found) && !accepted) {
                report("AZ-E0301",
                       std::string("type mismatch: expected ") +
                           (op == BuiltinOp::checked_from
                                ? "another integer type or `Float64`"
                                : "`Int64` or `UInt64`") +
                           ", found `" + type_text(found) + "`",
                       n.args.front().span);
            }
            signature->params.front().type = found;
        }
    } else {
        check_args(n.args, signature->params, signature->named, e, n.method.name);
    }
    Type result = signature->result;
    out_.calls[&e] = std::move(*signature);
    return result;
}

std::optional<Signature> Checker::static_signature(const ast::StaticCallExpr& n,
                                                   const Type& type) {
    const std::string& name = n.method.name;
    Signature out;
    out.receiver = type;
    out.result = type;
    if (name == "from") {
        if (type.tag == TypeTag::int64 || type.tag == TypeTag::float64) {
            out.op = type.tag == TypeTag::int64 ? BuiltinOp::int64_from : BuiltinOp::float64_from;
            out.params.push_back(param("x", make_type(TypeTag::int32)));
            return out;
        }
        if (const Type* base = out_.semantic_base(type)) {
            out.op = BuiltinOp::semantic_from;
            out.params.push_back(param("x", *base));
            return out;
        }
        if (type.tag == TypeTag::semantic) {
            return std::nullopt;
        }
    } else if (name == "checked_from" && is_integer(type)) {
        out.op = BuiltinOp::checked_from;
        out.params.push_back(param("x", error_));
        out.result = option_of(type);
        return out;
    } else if (name == "round_from" && type.tag == TypeTag::float64) {
        out.op = BuiltinOp::round_from;
        out.params.push_back(param("x", error_));
        return out;
    } else if (name == "empty" && type.tag == TypeTag::vector) {
        out.op = BuiltinOp::vector_empty;
        return out;
    } else if (name == "create" && (type.tag == TypeTag::own || type.tag == TypeTag::shared)) {
        out.op = type.tag == TypeTag::own ? BuiltinOp::own_create : BuiltinOp::shared_create;
        out.params = struct_params(type.args.front());
        out.named = true;
        return out;
    } else if (name != "checked_from" && name != "round_from" && name != "empty" &&
               name != "create") {
        return std::nullopt;  // not a type-qualified operation: the resolver's AZ-E0201
    }
    report("AZ-E0303",
           "operator or method not defined for the operand type: operation `" + name +
               "` on `" + type_text(type) + "`",
           n.method.span);
    return std::nullopt;
}

}  // namespace azri::typecheck_detail
