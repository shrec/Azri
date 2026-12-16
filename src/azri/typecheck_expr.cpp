#include <cstdint>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "azri/typecheck_internal.hpp"

// Expressions other than calls (reference §1.4 literal typing, §4.2 equality,
// §4.4 fields through handles, §5.2 operand rules, §5.6 `ref`/`mut` types).
// Every expression is typed bottom-up; `hint` is the §5.2 expected type, used
// only by INT literals and the Some/None/Ok/Error constructors. A hint of the
// error type silences them, so one error never yields a second code.

namespace azri::typecheck_detail {

Type Checker::expr(const ast::Expr& e, const Type* hint) {
    Type type = std::visit([this, &e, hint](const auto& n) { return node(n, e, hint); }, e.node);
    out_.expr_types[&e] = type;
    return type;
}

Type Checker::expr_ptr(const ast::ExprPtr& e, const Type* hint) {
    return e ? expr(*e, hint) : error_;
}

// §5.2: an expression whose type is not determinable without context.
bool Checker::needs_context(const ast::Expr& e) const {
    if (std::holds_alternative<ast::IntLiteral>(e.node) ||
        std::holds_alternative<ast::HoleExpr>(e.node)) {
        return true;
    }
    if (const auto* variant = std::get_if<ast::VariantExpr>(&e.node)) {
        const VariantBinding* binding = program_.variant(e);
        if (binding == nullptr) {
            return !variant->enum_type.has_value();
        }
        return binding->enum_name == "Option" || binding->enum_name == "Result";
    }
    if (const auto* paren = std::get_if<ast::ParenExpr>(&e.node)) {
        return paren->inner && needs_context(*paren->inner);
    }
    if (const auto* unary = std::get_if<ast::UnaryExpr>(&e.node)) {
        return unary->op != ast::UnaryOp::logical_not && unary->operand &&
               needs_context(*unary->operand);
    }
    if (const auto* binary = std::get_if<ast::BinaryExpr>(&e.node)) {
        const ast::OperatorFamily family = ast::family(binary->op);
        if (family == ast::OperatorFamily::comparison || family == ast::OperatorFamily::logic) {
            return false;
        }
        return binary->lhs && binary->rhs && needs_context(*binary->lhs) &&
               needs_context(*binary->rhs);
    }
    return false;
}

// §5.2 `Bool` only: conditions, contracts, `expect`, and logic operands.
void Checker::condition(const ast::ExprPtr& e) {
    if (!e) {
        return;
    }
    if (std::holds_alternative<ast::HoleExpr>(e->node)) {
        const Type boolean = make_type(TypeTag::boolean);
        expr(*e, &boolean);
        return;
    }
    if (needs_context(*e)) {
        expr(*e, &error_);
        report("AZ-E0302",
               "non-`Bool` condition or logic operand: found an untyped literal or constructor",
               e->span);
        return;
    }
    const Type type = expr(*e, nullptr);
    if (!is_error(type) && type.tag != TypeTag::boolean) {
        report("AZ-E0302",
               "non-`Bool` condition or logic operand: found `" + type_text(type) + "`",
               e->span);
    }
}

void Checker::converter_out_of_place(const ast::Expr& e, const std::string& what) {
    report("AZ-E0319",
           "invalid converter or converter reference: `" + what +
               "` is a converter reference, legal only as the argument of `map_error`",
           e.span);
}

// ---------------------------------------------------------------------------
// Literals and names.

Type Checker::node(const ast::IntLiteral&, const ast::Expr& e, const Type* hint) {
    return int_literal(e, e, false, hint);
}

Type Checker::node(const ast::FloatLiteral&, const ast::Expr& e, const Type*) {
    return float_literal(e);
}

Type Checker::node(const ast::StringLiteral&, const ast::Expr&, const Type*) {
    return make_type(TypeTag::string);
}

Type Checker::node(const ast::BoolLiteral&, const ast::Expr&, const Type*) {
    return make_type(TypeTag::boolean);
}

Type Checker::node(const ast::UnitLiteral&, const ast::Expr&, const Type*) {
    return make_type(TypeTag::unit);
}

Type Checker::node(const ast::NameExpr&, const ast::Expr& e, const Type*) {
    const ValueBinding* binding = program_.value(e);
    if (binding == nullptr) {
        return error_;
    }
    if (binding->kind == ValueKind::local) {
        const Type* local = out_.local_type(binding->local);
        return local != nullptr ? *local : error_;
    }
    converter_out_of_place(e, binding->name);
    return error_;
}

// §5.4: the parser makes `result` a ResultExpr only inside `requires`/`ensures`;
// it is the return value in `ensures` of a non-Unit function.
Type Checker::node(const ast::ResultExpr&, const ast::Expr& e, const Type*) {
    if (!in_ensures_ || !return_type_ || return_type_->tag == TypeTag::unit) {
        report("AZ-E0320", "`result` in `requires`, or in `ensures` of a `Unit` function", e.span);
        return error_;
    }
    return *return_type_;
}

// §5.2: a hole takes its expected type, whatever it is, like a literal; without
// one it is AZ-E0306. A hint of the error type silences it. The AZ-H0001 task
// is made from the recorded type once the whole program checked clean.
Type Checker::node(const ast::HoleExpr&, const ast::Expr& e, const Type* hint) {
    if (hint == nullptr) {
        report("AZ-E0306",
               "type of a literal or constructor cannot be determined: `hole` has no expected type",
               e.span);
        return error_;
    }
    return *hint;
}

// ---------------------------------------------------------------------------
// Variants and constructors (§1.4, §2).

Type Checker::node(const ast::VariantExpr& n, const ast::Expr& e, const Type* hint) {
    if (n.enum_type) {
        resolve_type(*n.enum_type);
    }
    const VariantBinding* binding = program_.variant(e);
    if (binding == nullptr) {
        expr_ptr(n.payload, &error_);
        return error_;
    }
    if (binding->enum_name == "Option" || binding->enum_name == "Result") {
        return constructor(n, *binding, e, hint);
    }
    const std::string spelled = binding->enum_name + "." + binding->name;
    const Type type = named_type(binding->enum_name);
    if (binding->has_payload && !n.payload) {
        converter_out_of_place(e, spelled);
        return error_;
    }
    if (!binding->has_payload && n.payload) {
        report("AZ-E0308", "wrong number of arguments: `" + spelled + "` carries no payload",
               e.span);
        expr_ptr(n.payload, &error_);
        return type;
    }
    if (n.payload) {
        std::optional<Type> payload;
        if (const auto members = out_.members.find(binding->enum_item);
            members != out_.members.end() && binding->index < members->second.size()) {
            payload = members->second[binding->index];
        }
        if (payload) {
            check_value(n.payload, *payload);
        } else {
            expr_ptr(n.payload, &error_);
        }
    }
    return type;
}

// `Some(x)`, `None`, `Ok(x)`, `Error(x)` take their full type from the hint.
Type Checker::constructor(const ast::VariantExpr& n, const VariantBinding& binding,
                          const ast::Expr& e, const Type* hint) {
    const TypeTag kind = binding.enum_name == "Option" ? TypeTag::option : TypeTag::result;
    if (hint == nullptr) {
        report("AZ-E0306",
               "type of a literal or constructor cannot be determined: `" + binding.name +
                   "` has no expected type",
               e.span);
        expr_ptr(n.payload, &error_);
        return error_;
    }
    if (is_error(*hint)) {
        expr_ptr(n.payload, &error_);
        return error_;
    }
    if (hint->tag != kind || hint->args.empty()) {
        report("AZ-E0301",
               "type mismatch: expected `" + type_text(*hint) + "`, found a `" + binding.name +
                   "` constructor",
               e.span);
        expr_ptr(n.payload, &error_);
        return error_;
    }
    const Type expected = *hint;
    if (n.payload && !binding.has_payload) {
        report("AZ-E0308", "wrong number of arguments: `" + binding.name + "` carries no payload",
               e.span);
        expr_ptr(n.payload, &error_);
    } else if (n.payload) {
        const Type payload = binding.name == "Error" ? expected.args.back() : expected.args.front();
        check_value(n.payload, payload);
    } else if (binding.has_payload) {
        converter_out_of_place(e, binding.name);
        return error_;
    }
    return expected;
}

// ---------------------------------------------------------------------------
// Places: fields, indexing, `ref`/`mut`/`move`.

Type Checker::node(const ast::ParenExpr& n, const ast::Expr&, const Type* hint) {
    return expr_ptr(n.inner, hint);
}

Type Checker::node(const ast::FieldExpr& n, const ast::Expr& e, const Type*) {
    const Type base = expr_ptr(n.base, nullptr);
    if (is_error(base)) {
        return error_;
    }
    FieldAccess access;
    Type target = base;
    if (is_handle(base)) {
        access.derefs = true;
        target = base.args.front();
        if (n.field.name == "value") {
            access.referent = true;
            out_.fields[&e] = access;
            return target;
        }
    }
    if (target.tag == TypeTag::structure || target.tag == TypeTag::process_result) {  // STD-3
        const std::vector<ParamSig> fields = struct_params(target);
        detail::Candidates candidates;
        for (std::size_t i = 0; i < fields.size(); ++i) {
            if (fields[i].name == n.field.name) {
                access.index = static_cast<std::uint32_t>(i);
                out_.fields[&e] = access;
                return fields[i].type;
            }
            detail::add_plain(candidates, fields[i].name);
        }
        std::optional<Fix> fix;
        if (const auto candidate = detail::single_candidate(n.field.name, candidates)) {
            fix = detail::replace_fix(n.field.span, n.field.name, *candidate);
        }
        report("AZ-E0201", "unresolved field `" + n.field.name + "` on `" + type_text(base) + "`",
               n.field.span, std::move(fix));
        return error_;
    }
    report("AZ-E0201", "unresolved field `" + n.field.name + "` on `" + type_text(base) + "`",
           n.field.span);
    return error_;
}

// `v[i]` takes an `Int64`; `d[key]` (C3) takes a `K`, or the `Ref<K>` of a
// `for` over the dictionary (C5).
Type Checker::node(const ast::IndexExpr& n, const ast::Expr& e, const Type*) {
    const Type base = expr_ptr(n.base, nullptr);
    const bool derefs = !is_error(base) && is_handle(base);
    const Type target = derefs ? base.args.front() : base;
    if (target.tag == TypeTag::dictionary && target.args.size() == 2 && n.index) {
        const Type& key = target.args.front();
        const Type found = expr(*n.index, &key);
        const bool by_ref = found.tag == TypeTag::ref && found.args.size() == 1 &&
                            identical(found.args.front(), key);
        if (!is_error(found) && !identical(found, key) && !by_ref) {
            mismatch(*n.index, found, key);
        }
    } else {
        check_value(n.index, make_type(TypeTag::int64));
    }
    if (is_error(base)) {
        return error_;
    }
    if (target.tag == TypeTag::bytes) {
        // STD-2: `b[i]` reads the byte at `i` as an Int64 0..255; no place (byte_place).
        if (derefs) {
            out_.index_derefs.insert(&e);
        }
        out_.byte_indexes.insert(&e);
        return make_type(TypeTag::int64);
    }
    if ((target.tag != TypeTag::vector && target.tag != TypeTag::dictionary) ||
        target.args.empty()) {
        report("AZ-E0303",
               "operator or method not defined for the operand type: indexing `" +
                   type_text(base) + "`",
               e.span);
        return error_;
    }
    if (derefs) {
        out_.index_derefs.insert(&e);
    }
    return target.args.back();
}

// STD-2: a byte of a `Bytes` is read, never written or borrowed, so `b[i] = v`, `ref b[i]`
// and `mut b[i]` are AZ-E0303, the code indexing a String gets; `push` appends a byte.
void Checker::byte_place(const ast::Expr& index) {
    report("AZ-E0303",
           "operator or method not defined for the operand type: indexing `Bytes` as a place; "
           "`b[i]` only reads a byte",
           index.span);
}

// §5.6: `ref place` is `Ref<T>`, `mut place` is `Mut<T>`; on a whole `Ref<U>` or
// `Mut<U>` variable they reborrow its `U`.
Type Checker::node(const ast::PlaceOpExpr& n, const ast::Expr&, const Type* hint) {
    if (!n.operand) {
        return error_;
    }
    const bool place = ast::is_place(*n.operand);
    if (n.kind == ast::PlaceOpKind::move) {
        return expr(*n.operand, place ? hint : &error_);
    }
    const Type operand = expr(*n.operand, place ? nullptr : &error_);
    if (is_error(operand)) {
        return error_;
    }
    if (out_.byte_indexes.contains(n.operand.get())) {
        byte_place(*n.operand);
        return error_;
    }
    Type inner = operand;
    if (std::holds_alternative<ast::NameExpr>(n.operand->node) &&
        (operand.tag == TypeTag::ref || operand.tag == TypeTag::mut) && operand.args.size() == 1) {
        inner = operand.args.front();
    }
    std::vector<Type> args;
    args.push_back(std::move(inner));
    return make_type(n.kind == ast::PlaceOpKind::ref ? TypeTag::ref : TypeTag::mut,
                     std::move(args));
}

// ---------------------------------------------------------------------------
// Operators (§3.1 families, §4.2, §5.2).

// `-L.m(...)` with a literal `L`: AZ-E0303's fix `(-L).m(...)` (§1.4).
std::optional<Fix> Checker::negated_literal_fix(const ast::UnaryExpr& n) const {
    const ast::Expr* inner = n.operand.get();
    while (inner != nullptr) {
        if (const auto* method = std::get_if<ast::MethodCallExpr>(&inner->node)) {
            inner = method->receiver.get();
        } else if (const auto* field = std::get_if<ast::FieldExpr>(&inner->node)) {
            inner = field->base.get();
        } else if (const auto* index = std::get_if<ast::IndexExpr>(&inner->node)) {
            inner = index->base.get();
        } else {
            break;
        }
    }
    if (inner == nullptr || inner == n.operand.get()) {
        return std::nullopt;
    }
    if (!std::holds_alternative<ast::IntLiteral>(inner->node) &&
        !std::holds_alternative<ast::FloatLiteral>(inner->node)) {
        return std::nullopt;
    }
    return insertion_fix("parenthesize the negated literal",
                         {{n.op_span.start, "("}, {inner->span.end, ")"}});
}

Type Checker::node(const ast::UnaryExpr& n, const ast::Expr& e, const Type* hint) {
    if (!n.operand) {
        return error_;
    }
    if (n.op == ast::UnaryOp::logical_not) {
        condition(n.operand);
        return make_type(TypeTag::boolean);
    }
    if (n.op == ast::UnaryOp::negate && std::holds_alternative<ast::IntLiteral>(n.operand->node)) {
        // §1.4: `-` with a bare INT operand is one negative constant.
        Type type = int_literal(*n.operand, e, true, hint);
        out_.expr_types[n.operand.get()] = type;
        return type;
    }
    const Type operand = expr(*n.operand, hint);
    if (is_error(operand)) {
        return error_;
    }
    if (n.op == ast::UnaryOp::negate) {
        if (operand.tag == TypeTag::int32 || operand.tag == TypeTag::int64 ||
            operand.tag == TypeTag::int256 || operand.tag == TypeTag::float64) {
            return operand;
        }
        report("AZ-E0303",
               "operator or method not defined for the operand type: `-` on `" +
                   type_text(operand) + "`",
               e.span, negated_literal_fix(n));
        return error_;
    }
    if (is_integer(operand)) {  // `~` flips the two's complement bits of any integer
        return operand;
    }
    report("AZ-E0303",
           "operator or method not defined for the operand type: `~` on `" + type_text(operand) +
               "`",
           e.span);
    return error_;
}

// `&`, `|` and `^` take two operands of one integer type, signed ones by their two's
// complement bits; shifts take UInt64 or UInt256 only. arithmetic() wants both operands
// identical, so a shift amount has the shifted value's type.
bool Checker::operand_fits(const Type& type, ast::BinaryOp op) const {
    switch (ast::family(op)) {
    case ast::OperatorFamily::arithmetic:
        return op == ast::BinaryOp::rem ? is_integer(type)
                                        : is_integer(type) || type.tag == TypeTag::float64;
    case ast::OperatorFamily::bitwise:
        return is_integer(type);
    case ast::OperatorFamily::shift:
        return type.tag == TypeTag::uint64 || type.tag == TypeTag::uint256;
    case ast::OperatorFamily::comparison:
    case ast::OperatorFamily::logic:
        return true;
    }
    return false;
}

// §5.2: an operand's expected type is the other operand's type when that one
// is determinable without context, else the whole expression's expected type.
Type Checker::node(const ast::BinaryExpr& n, const ast::Expr& e, const Type* hint) {
    if (!n.lhs || !n.rhs) {
        expr_ptr(n.lhs, &error_);
        expr_ptr(n.rhs, &error_);
        return error_;
    }
    const ast::OperatorFamily family = ast::family(n.op);
    if (family == ast::OperatorFamily::logic) {
        condition(n.lhs);
        condition(n.rhs);
        return make_type(TypeTag::boolean);
    }
    const bool compare = family == ast::OperatorFamily::comparison;
    // `typed` takes `other` as its expected type. A type the operator does not take
    // is reported here when `typed` needs context: error_ as a hint means "already
    // reported", so a literal would stay silent and untyped and lowering would fail.
    // Without context `typed` has its own type and arithmetic() reports the pair.
    const auto from_other = [this, compare, &n, &e](const Type& other,
                                                    const ast::Expr& typed) -> const Type* {
        if (is_error(other)) {
            return &error_;
        }
        if (!compare && !operand_fits(other, n.op)) {
            if (needs_context(typed)) {
                arithmetic(n, e, other, other);
            }
            return &error_;
        }
        return &other;
    };
    Type lhs;
    Type rhs;
    if (!needs_context(*n.lhs)) {
        lhs = expr(*n.lhs, nullptr);
        rhs = expr(*n.rhs, from_other(lhs, *n.rhs));
    } else if (!needs_context(*n.rhs)) {
        rhs = expr(*n.rhs, nullptr);
        lhs = expr(*n.lhs, from_other(rhs, *n.lhs));
    } else {
        lhs = expr(*n.lhs, compare ? nullptr : hint);
        rhs = expr(*n.rhs, from_other(lhs, *n.rhs));
    }
    if (is_error(lhs) || is_error(rhs)) {
        return compare ? make_type(TypeTag::boolean) : error_;
    }
    return compare ? comparison(n, e, lhs, rhs) : arithmetic(n, e, lhs, rhs);
}

Type Checker::arithmetic(const ast::BinaryExpr& n, const ast::Expr& e, const Type& lhs,
                         const Type& rhs) {
    if (operand_fits(lhs, n.op) && identical(lhs, rhs)) {
        return lhs;
    }
    // A signed `>>` is arithmetic in C and Java, logical in Lua, so shifts stay unsigned;
    // the note names the conversion. Converting back is the writer's choice: no fix.
    std::vector<Note> notes;
    if (ast::family(n.op) == ast::OperatorFamily::shift && is_integer(lhs) &&
        !operand_fits(lhs, n.op)) {
        const std::string wide = lhs.tag == TypeTag::int256 ? "UInt256" : "UInt64";
        notes.push_back(Note{"shifts take `UInt64` or `UInt256`: shift `" + wide +
                                 ".wrapping_from(x: v)` and convert the result back",
                             e.span});
    }
    report("AZ-E0303",
           "operator or method not defined for the operand type: `" +
               std::string(ast::spelling(n.op)) + "` on `" + type_text(lhs) + "` and `" +
               type_text(rhs) + "`",
           e.span, std::nullopt, std::move(notes));
    return error_;
}

Type Checker::comparison(const ast::BinaryExpr& n, const ast::Expr& e, const Type& lhs,
                         const Type& rhs) {
    const std::string op(ast::spelling(n.op));
    if (!identical(lhs, rhs)) {
        report("AZ-E0304",
               "`" + op + "` between different types: `" + type_text(lhs) + "` and `" +
                   type_text(rhs) + "`",
               e.span);
        return make_type(TypeTag::boolean);
    }
    const bool equality = n.op == ast::BinaryOp::eq || n.op == ast::BinaryOp::ne;
    const bool supported = equality ? out_.has_equality(lhs) : TypedProgram::is_orderable(lhs);
    if (!supported) {
        report("AZ-E0318",
               "equality or ordering on a type that lacks it: `" + op + "` on `" +
                   type_text(lhs) + "`",
               e.span);
    }
    return make_type(TypeTag::boolean);
}

// ---------------------------------------------------------------------------
// Struct literals (§2: every field once, in declaration order, AZ-E0109).

std::vector<ParamSig> Checker::struct_params(const Type& structure) const {
    if (structure.tag == TypeTag::process_result) {
        return process_result_fields();  // STD-3: a built-in struct (typecheck.cpp)
    }
    std::vector<ParamSig> out;
    if (structure.tag != TypeTag::structure || structure.item == nullptr) {
        return out;
    }
    const auto* decl = std::get_if<ast::StructDecl>(&structure.item->node);
    const auto members = out_.members.find(structure.item);
    if (decl == nullptr || members == out_.members.end()) {
        return out;
    }
    for (std::size_t i = 0; i < decl->fields.size(); ++i) {
        std::optional<Type> member;
        if (i < members->second.size()) {
            member = members->second[i];
        }
        out.push_back(param(decl->fields[i].name.name, member ? *member : error_));
    }
    return out;
}

Type Checker::node(const ast::StructLiteralExpr& n, const ast::Expr& e, const Type*) {
    const TypeBinding* binding = program_.struct_literal(e);
    const auto silent_fields = [&]() {
        for (const ast::FieldInit& field : n.fields) {
            expr_ptr(field.value, &error_);
        }
    };
    if (binding == nullptr) {
        silent_fields();
        return error_;
    }
    // STD-3: the built-in struct `ProcessResult` is written like a user struct.
    const bool builtin_struct =
        binding->kind == TypeKind::builtin && builtin_tag(binding->name) == TypeTag::process_result;
    if (binding->kind != TypeKind::structure && !builtin_struct) {
        report("AZ-E0201", "unresolved name: `" + n.type_name.name + "` is not a struct",
               n.type_name.span);
        silent_fields();
        return error_;
    }
    const Type type = binding_type(*binding);
    const std::vector<ParamSig> params = struct_params(type);
    bool in_order = n.fields.size() == params.size();
    for (std::size_t i = 0; in_order && i < n.fields.size(); ++i) {
        in_order = n.fields[i].name.name == params[i].name;
    }
    if (!in_order) {
        std::vector<Span> spans;
        std::vector<std::string> names;
        for (const ast::FieldInit& field : n.fields) {
            spans.push_back(field.span);
            names.push_back(field.name.name);
        }
        report("AZ-E0109",
               "struct literal fields missing, unknown, duplicated or out of order: `" +
                   n.type_name.name + "` expects " + name_list(params),
               n.type_name.span, reorder_fix(spans, names, params));
    }
    for (const ast::FieldInit& field : n.fields) {
        const ParamSig* target = nullptr;
        for (const ParamSig& candidate : params) {
            if (candidate.name == field.name.name) {
                target = &candidate;
                break;
            }
        }
        if (target != nullptr) {
            check_value(field.value, target->type);
        } else {
            expr_ptr(field.value, &error_);
        }
    }
    return type;
}

// ---------------------------------------------------------------------------
// §4.6 `map_error(c)`: an `Enum.Variant` whose payload type is exactly `E`, or
// the name of a function with one parameter of type `E` and `effects: none`.

std::optional<Converter> Checker::converter(const ast::Expr& argument, const Type& from) {
    const auto* variant = std::get_if<ast::VariantExpr>(&argument.node);
    if (variant != nullptr && variant->enum_type && !variant->payload) {
        resolve_type(*variant->enum_type);
        const VariantBinding* binding = program_.variant(argument);
        if (binding == nullptr) {
            return std::nullopt;
        }
        const std::string spelled = binding->enum_name + "." + binding->name;
        std::optional<Type> payload;
        if (const auto members = out_.members.find(binding->enum_item);
            members != out_.members.end() && binding->index < members->second.size()) {
            payload = members->second[binding->index];
        }
        if (binding->has_payload && binding->enum_item != nullptr && !payload) {
            return std::nullopt;
        }
        if (payload && identical(*payload, from)) {
            Converter out;
            out.enum_item = binding->enum_item;
            out.variant = binding->index;
            out.from = from;
            out.to = named_type(binding->enum_name);
            return out;
        }
        report("AZ-E0319",
               "invalid converter or converter reference: `" + spelled + "` must carry a `" +
                   type_text(from) + "` payload",
               argument.span);
        return std::nullopt;
    }
    if (std::holds_alternative<ast::NameExpr>(argument.node)) {
        const ValueBinding* binding = program_.value(argument);
        if (binding == nullptr) {
            return std::nullopt;
        }
        if (binding->kind == ValueKind::function && binding->function != nullptr) {
            const auto info = out_.functions.find(binding->function);
            const auto* fn = std::get_if<ast::FnDecl>(&binding->function->node);
            const bool effect_free =
                fn != nullptr && (!fn->clauses.effects || declared_effects(fn->clauses) == 0);
            if (info != out_.functions.end() && effect_free && info->second.params.size() == 1 &&
                identical(info->second.params.front().type, from) &&
                !is_error(info->second.result)) {
                Converter out;
                out.function = binding->function;
                out.from = from;
                out.to = info->second.result;
                record_site(argument, binding->function, 0, binding->name, true);
                return out;
            }
            report("AZ-E0319",
                   "invalid converter or converter reference: `" + binding->name +
                       "` must take one `" + type_text(from) +
                       "` parameter and declare `effects: none`",
                   argument.span);
            return std::nullopt;
        }
    }
    if (!std::holds_alternative<ast::NameExpr>(argument.node)) {
        expr(argument, &error_);
    } else if (const ValueBinding* name = program_.value(argument);
               name != nullptr && name->kind == ValueKind::local) {
        // Only a local is typed here: a function or built-in function name would
        // report AZ-E0319 itself (converter_out_of_place), doubling the code.
        expr(argument, nullptr);
    }
    report("AZ-E0319",
           "invalid converter or converter reference: `map_error` takes an `Enum.Variant` or "
           "the name of a function",
           argument.span);
    return std::nullopt;
}

}  // namespace azri::typecheck_detail
