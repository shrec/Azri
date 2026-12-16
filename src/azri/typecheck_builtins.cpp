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

Type option_of(Type inner) { return make_type(TypeTag::option, {std::move(inner)}); }

Type result_of(Type ok, Type error) {
    return make_type(TypeTag::result, {std::move(ok), std::move(error)});
}

// `contains`, `starts_with`, `ends_with` and `find` (§4.6), byte-wise on a String, or on a
// Bytes (STD-2): `part` is the receiver's own type.
std::optional<Signature> search_method(const Type& receiver, std::string_view name,
                                       const Type& part) {
    if (name == "find") {
        return method(BuiltinOp::string_find, receiver, option_of(make_type(TypeTag::int64)),
                      {param("part", part)});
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
                          {param(std::string(test.parameter), part)});
        }
    }
    return std::nullopt;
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
    return search_method(receiver, name, string);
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
    if (name == "to_int256") {
        return method(BuiltinOp::string_to_int256, receiver, option_of(make_type(TypeTag::int256)));
    }
    if (name == "to_uint256") {
        return method(BuiltinOp::string_to_uint256, receiver,
                      option_of(make_type(TypeTag::uint256)));
    }
    if (name == "to_float64") {
        return method(BuiltinOp::string_to_float64, receiver,
                      option_of(make_type(TypeTag::float64)));
    }
    if (name == "code_points") {  // STD-1
        std::vector<Type> scalars;
        scalars.push_back(int64);
        return method(BuiltinOp::string_code_points, receiver,
                      make_type(TypeTag::vector, std::move(scalars)));
    }
    if (name == "to_bytes") {  // STD-2: the UTF-8 bytes of s
        return method(BuiltinOp::string_to_bytes, receiver, make_type(TypeTag::bytes));
    }
    return text_method(receiver, name);
}

// STD-2: the `Bytes` methods. Those String has keep its names, parameter names and
// operations (`string_*`), with `Bytes` for `String` and no UTF-8 rule; `push` mutates.
std::optional<Signature> bytes_method(const Type& receiver, std::string_view name) {
    const Type int64 = make_type(TypeTag::int64);
    const Type bytes = make_type(TypeTag::bytes);
    if (name == "length") {
        return method(BuiltinOp::string_length, receiver, int64);
    }
    if (name == "slice") {
        return method(BuiltinOp::string_slice, receiver, bytes,
                      {param("start", int64), param("end", int64)});
    }
    if (name == "concat") {
        return method(BuiltinOp::string_concat, receiver, bytes, {param("other", bytes)});
    }
    if (name == "clone") {
        return method(BuiltinOp::string_clone, receiver, bytes);
    }
    if (name == "to_list") {
        std::vector<Type> items;
        items.push_back(int64);
        return method(BuiltinOp::bytes_to_list, receiver,
                      make_type(TypeTag::vector, std::move(items)));
    }
    if (name == "to_utf8") {
        return method(BuiltinOp::bytes_to_utf8, receiver, option_of(make_type(TypeTag::string)));
    }
    if (name == "push") {
        Signature out = method(BuiltinOp::bytes_push, receiver, make_type(TypeTag::unit),
                               {param("byte", int64)});
        out.mutating = true;
        return out;
    }
    return search_method(receiver, name, bytes);
}

// The `List<T>` methods that only read the list (C2). `contains` and
// `index_of` need `==` on `T`; method_call reports AZ-E0318 without it.
std::optional<Signature> vector_reader(const Type& receiver, std::string_view name) {
    const Type& item = receiver.args.front();
    const Type int64 = make_type(TypeTag::int64);
    if (name == "join" && item.tag == TypeTag::string) {
        return method(BuiltinOp::vector_join, receiver, item, {param("separator", item)});
    }
    if (name == "length") {
        return method(BuiltinOp::vector_length, receiver, int64);
    }
    if (name == "contains") {
        return method(BuiltinOp::vector_contains, receiver, make_type(TypeTag::boolean),
                      {param("item", item)});
    }
    if (name == "index_of") {
        return method(BuiltinOp::vector_index_of, receiver, option_of(int64),
                      {param("item", item)});
    }
    if (name == "clone") {  // STD-5; method_call reports AZ-E0303 when T holds an Own
        return method(BuiltinOp::collection_clone, receiver, receiver);
    }
    return std::nullopt;
}

std::optional<Signature> vector_method(const Type& receiver, std::string_view name) {
    if (std::optional<Signature> read = vector_reader(receiver, name)) {
        return read;
    }
    const Type& item = receiver.args.front();
    const Type unit = make_type(TypeTag::unit);
    std::optional<Signature> out;
    if (name == "add") {
        out = method(BuiltinOp::vector_push, receiver, unit, {param("item", item)});
    } else if (name == "pop") {
        out = method(BuiltinOp::vector_pop, receiver, option_of(item));
    } else if (name == "insert") {
        out = method(BuiltinOp::vector_insert, receiver, unit,
                     {param("index", make_type(TypeTag::int64)), param("item", item)});
    } else if (name == "remove_at") {
        out = method(BuiltinOp::vector_remove_at, receiver, item,
                     {param("index", make_type(TypeTag::int64))});
    } else if (name == "clear") {
        out = method(BuiltinOp::vector_clear, receiver, unit);
    }
    if (out) {
        out->mutating = true;
    }
    return out;
}

// C3: `Dictionary<K, V>`; `add`, `remove` and `clear` mutate.
std::optional<Signature> dictionary_method(const Type& receiver, std::string_view name) {
    const Type& key = receiver.args.front();
    const Type& value = receiver.args.back();
    const Type unit = make_type(TypeTag::unit);
    if (name == "length") {
        return method(BuiltinOp::dictionary_length, receiver, make_type(TypeTag::int64));
    }
    if (name == "clone") {  // STD-5; method_call reports AZ-E0303 when K or V holds an Own
        return method(BuiltinOp::collection_clone, receiver, receiver);
    }
    if (name == "contains_key") {
        return method(BuiltinOp::dictionary_contains_key, receiver, make_type(TypeTag::boolean),
                      {param("key", key)});
    }
    if (name == "keys") {
        std::vector<Type> keys;
        keys.push_back(key);
        return method(BuiltinOp::dictionary_keys, receiver,
                      make_type(TypeTag::vector, std::move(keys)));
    }
    std::optional<Signature> out;
    if (name == "add") {
        out = method(BuiltinOp::dictionary_add, receiver, unit,
                     {param("key", key), param("value", value)});
    } else if (name == "remove") {
        out = method(BuiltinOp::dictionary_remove, receiver, option_of(value), {param("key", key)});
    } else if (name == "clear") {
        out = method(BuiltinOp::dictionary_clear, receiver, unit);
    }
    if (out) {
        out->mutating = true;
    }
    return out;
}

std::optional<Signature> container_method(const Type& receiver, std::string_view name) {
    const Type boolean = make_type(TypeTag::boolean);
    const Type& inner = receiver.args.front();
    if (receiver.tag == TypeTag::vector) {
        return vector_method(receiver, name);
    }
    if (receiver.tag == TypeTag::dictionary) {
        return receiver.args.size() == 2 ? dictionary_method(receiver, name) : std::nullopt;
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
// §4.6 methods. The tables (builtin_function, the method names, parse_effect) are
// in typecheck_tables.cpp.

std::optional<Signature> method_on(const TypedProgram& typed, const Type& receiver,
                                   std::string_view name) {
    const TypeTag tag = receiver.tag;
    if (name == "to_string" && (is_integer(receiver) || tag == TypeTag::float64 ||
                                tag == TypeTag::boolean)) {
        return method(BuiltinOp::to_string, receiver, make_type(TypeTag::string));
    }
    if (tag == TypeTag::float64) {
        return float_method(receiver, name);
    }
    if (tag == TypeTag::string) {
        return string_method(receiver, name);
    }
    if (tag == TypeTag::bytes) {
        return bytes_method(receiver, name);
    }
    if ((tag == TypeTag::vector || tag == TypeTag::dictionary || tag == TypeTag::option ||
         tag == TypeTag::result || tag == TypeTag::shared) &&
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
    // D10 (M1): the arguments of a call into another module are checked against
    // its `pub` signature; their diagnostics also name the definition.
    std::optional<ForeignCall> outer = std::move(foreign_call_);
    foreign_call_.reset();
    if (imports_ != nullptr) {
        if (const auto location = imports_->locations.find(&function);
            location != imports_->locations.end()) {
            ForeignCall call{n.callee.name, location->second, {e.span}};
            for (const ast::Arg& arg : n.args) {
                call.spans.push_back(arg.span);
                if (arg.value) {
                    call.spans.push_back(arg.value->span);
                }
            }
            foreign_call_ = std::move(call);
        }
    }
    check_args(n.args, params, e, n.callee.name);
    foreign_call_ = std::move(outer);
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
    // Every parameter has its row's type (typecheck_tables.cpp): `String`, the `Int32`
    // of `exit`, the `Int64` of `byte` and `code`, the `Bytes` of `data` (STD-2), or the
    // `List<String>` and `Bytes` of `run_process` (STD-3).
    std::vector<ParamSig> params;
    for (std::size_t i = 0; i < builtin->params.size(); ++i) {
        params.push_back(param(builtin->params[i], builtin->param_types.at(i)));
    }
    check_args(n.args, params, e, std::string(name));
    Signature signature;
    signature.op = builtin->op;
    signature.params = std::move(params);
    signature.effects = builtin->effects;
    signature.result = builtin->result;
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
                   "type mismatch: expected an integer type (`Int32`, `Int64`, `UInt64`, "
                   "`Int256` or `UInt256`), found `" +
                       type_text(integer) + "`",
                   n.args[chosen].value->span);
            integer = error_;
        }
    }
    std::vector<ParamSig> params;
    for (const std::string& entry : builtin.params) {
        params.push_back(param(entry, integer));
    }
    const bool shape_ok = check_arg_shape(n.args, params, e, n.callee.name);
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
// Argument lists (AZ-E0107, AZ-E0308, AZ-E0108) are checked in typecheck_args.cpp.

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
    const bool list_receiver =
        receiver.tag == TypeTag::vector ||
        (is_handle(receiver) && receiver.args.front().tag == TypeTag::vector);
    if (n.method.name == "push" && list_receiver) {
        // COL1 C1: the list method is `add(item:)`, with no alias. The fix is one
        // edit from the method name to the label, so the bytes between stay.
        std::optional<Fix> fix;
        if (source_ != nullptr && n.args.size() == 1 && n.args.front().name &&
            n.args.front().name->name == "x") {
            const Span label = n.args.front().name->span;
            const std::string between = text_of(Span{n.method.span.end, label.start});
            fix = Fix{"replace `push(x:` with `add(item:`",
                      {TextEdit{Span{n.method.span.start, label.end}, "add" + between + "item"}}};
        }
        report("AZ-E0201",
               "unresolved method `push` on `" + type_text(receiver) +
                   "`: the list method is `add(item:)`",
               n.method.span, std::move(fix));
        check_arg_values(n.args, {}, false, no_skip);
        return error_;
    }
    std::optional<Signature> signature = method_on(out_, receiver, n.method.name);
    bool derefs = false;
    if (!signature && is_handle(receiver)) {
        signature = method_on(out_, receiver.args.front(), n.method.name);
        derefs = signature.has_value();
    }
    if (!signature && is_integer(receiver) && detail::integer_free_function_arity(n.method.name)) {
        // DIAG-1: AZ-E0322; the fix writes the free call, the receiver as `a:`.
        std::optional<Fix> fix;
        if (source_ != nullptr && n.receiver) {
            std::vector<std::string> operands{text_of(n.receiver->span)};
            for (const ast::Arg& arg : n.args) {
                // The receiver is `a:`; another label than `b:` would swap the operands: no fix.
                const bool placed = !arg.name || arg.name->name == "b";
                operands.push_back(arg.value && placed ? text_of(arg.value->span) : std::string());
            }
            fix = detail::free_function_fix(n.method.name, e.span, operands);
        }
        report("AZ-E0322", detail::free_function_message(n.method.name), n.method.span, std::move(fix));
    } else if (!signature) {
        unknown_method(n, receiver);
    }
    if (!signature) {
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
    check_args(n.args, signature->params, e, n.method.name);
    // C2: `contains` and `index_of` compare items with `==`.
    if ((signature->op == BuiltinOp::vector_contains ||
         signature->op == BuiltinOp::vector_index_of) &&
        !out_.has_equality(signature->receiver.args.front())) {
        report("AZ-E0318",
               "equality or ordering on a type that lacks it: `" + n.method.name +
                   "` needs `==` on `" + type_text(signature->receiver.args.front()) + "`",
               n.method.span);
    }
    // STD-5: a clone of an `Own<...>` would be its second owner.
    if (signature->op == BuiltinOp::collection_clone) {
        for (const Type& element : signature->receiver.args) {
            const std::optional<Type> own = held_own(out_, element);
            if (!own) {
                continue;
            }
            const std::string why = element.tag == TypeTag::own
                                        ? "`" + type_text(*own) + "` has one owner"
                                        : "`" + type_text(element) + "` holds `" +
                                              type_text(*own) + "`, which has one owner";
            report("AZ-E0303",
                   "operator or method not defined for the operand type: method `clone` on `" +
                       type_text(signature->receiver) + "`: " + why,
                   n.method.span);
            return error_;
        }
    }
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
    if (check_arg_shape(n.args, signature.params, e, n.method.name)) {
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
    if (check_arg_shape(n.args, signature.params, e, n.method.name)) {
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
// Type-qualified operations: `from`, `checked_from`, `round_from`, `wrapping_from`,
// `from_bits`, `empty`, `create` (§4.4-§4.6).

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
    // The argument's own type decides (§5.2 gives it no expected type) where several
    // are accepted: checked_from, round_from, wrapping_from and Int256.from.
    const bool own_type = op == BuiltinOp::checked_from || op == BuiltinOp::round_from ||
                          op == BuiltinOp::wrapping_from ||
                          (op == BuiltinOp::wide_from && type.tag == TypeTag::int256);
    if (own_type) {
        if (!check_arg_shape(n.args, signature->params, e, n.method.name)) {
            check_arg_values(n.args, {}, false, no_skip);
        } else {
            const Type found = expr_ptr(n.args.front().value, nullptr);
            const TypeTag tag = found.tag;
            bool accepted = tag == TypeTag::int32 || tag == TypeTag::int64 || tag == TypeTag::uint64;
            std::string expected = "`Int32`, `Int64` or `UInt64`";
            if (op == BuiltinOp::checked_from) {
                accepted = (is_integer(found) || tag == TypeTag::float64) && !identical(found, type);
                expected = "another integer type or `Float64`";
            } else if (op == BuiltinOp::wrapping_from) {  // STD-4: checked_from's rule, no Float64
                accepted = is_integer(found) && !identical(found, type);
                expected = "another integer type";
            } else if (op == BuiltinOp::round_from) {
                accepted = tag == TypeTag::int64 || tag == TypeTag::uint64 ||
                           tag == TypeTag::int256 || tag == TypeTag::uint256;
                expected = "`Int64`, `UInt64`, `Int256` or `UInt256`";
            }
            if (!is_error(found) && !accepted) {
                report("AZ-E0301",
                       "type mismatch: expected " + expected + ", found `" + type_text(found) + "`",
                       n.args.front().span);
            }
            signature->params.front().type = found;
        }
    } else {
        check_args(n.args, signature->params, e, n.method.name);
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
        // INT-2: Int256.from(x) from Int32, Int64 or UInt64 (static_call reads x's own
        // type), UInt256.from(x: UInt64); both lossless.
        if (type.tag == TypeTag::int256 || type.tag == TypeTag::uint256) {
            out.op = BuiltinOp::wide_from;
            out.params.push_back(
                param("x", type.tag == TypeTag::int256 ? error_ : make_type(TypeTag::uint64)));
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
    } else if (name == "wrapping_from" && is_integer(type)) {  // STD-4: x modulo 2^bits of I
        out.op = BuiltinOp::wrapping_from;
        out.params.push_back(param("x", error_));
        return out;
    } else if (name == "from_bits" && type.tag == TypeTag::float64) {  // STD-4
        out.op = BuiltinOp::float_from_bits;
        out.params.push_back(param("bits", make_type(TypeTag::uint64)));
        return out;
    } else if (name == "empty" &&
               (type.tag == TypeTag::vector || type.tag == TypeTag::dictionary)) {
        out.op = type.tag == TypeTag::vector ? BuiltinOp::vector_empty
                                             : BuiltinOp::dictionary_empty;
        return out;
    } else if (type.tag == TypeTag::bytes && (name == "empty" || name == "from_list")) {
        // STD-2: `Bytes.empty()`; `Bytes.from_list(items: List<Int64>) -> Option<Bytes>`.
        out.op = name == "empty" ? BuiltinOp::bytes_empty : BuiltinOp::bytes_from_list;
        if (out.op == BuiltinOp::bytes_from_list) {
            std::vector<Type> items;
            items.push_back(make_type(TypeTag::int64));
            out.params.push_back(param("items", make_type(TypeTag::vector, std::move(items))));
            out.result = option_of(type);
        }
        return out;
    } else if (name == "create" && (type.tag == TypeTag::own || type.tag == TypeTag::shared)) {
        out.op = type.tag == TypeTag::own ? BuiltinOp::own_create : BuiltinOp::shared_create;
        out.params = struct_params(type.args.front());
        out.named = true;
        return out;
    } else if (name != "checked_from" && name != "round_from" && name != "wrapping_from" &&
               name != "from_bits" && name != "empty" && name != "create") {
        return std::nullopt;  // not a type-qualified operation: the resolver's AZ-E0201
    }
    report("AZ-E0303",
           "operator or method not defined for the operand type: operation `" + name +
               "` on `" + type_text(type) + "`",
           n.method.span);
    return std::nullopt;
}

}  // namespace azri::typecheck_detail
