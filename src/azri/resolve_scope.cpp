#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "azri/resolve.hpp"

// Scopes, statements, expressions and patterns of the resolver (reference
// §5.1): a local is visible from its declaration to the end of its block, a
// binder inside its arm, and no declaration may shadow a visible one.

namespace azri::detail {
namespace {

// The type-qualified operations of §1.3 and §4.6; which type offers which is
// the type checker's question (§4.5: a wrong type is AZ-E0303). STD-4 added
// `wrapping_from` and `from_bits`.
constexpr std::array<std::string_view, 7> static_operations{
    "from", "checked_from", "round_from", "wrapping_from", "from_bits", "empty", "create"};

// DIAG-1: the integer free functions of §4.6, which models from other languages
// write as methods (`x.wrapping_sub(b: y)`) or type-qualified (`Int64.wrapping_add(..)`).
constexpr std::array<std::string_view, 10> integer_free_functions{
    "checked_add",  "checked_sub",  "checked_mul",  "checked_div",  "checked_rem",
    "checked_neg",  "wrapping_add", "wrapping_sub", "wrapping_mul", "wrapping_neg"};

// A bare `Int32`, `Int64`, `UInt64`, `Int256` or `UInt256` (a user type cannot take
// these names: AZ-E0202).
bool is_integer_type_name(const ast::TypeExpr& type) {
    constexpr std::array<std::string_view, 5> integers{"Int32", "Int64", "UInt64", "Int256",
                                                       "UInt256"};
    return type.args.empty() &&
           std::find(integers.begin(), integers.end(), type.name.name) != integers.end();
}

}  // namespace

std::optional<std::size_t> integer_free_function_arity(std::string_view name) {
    if (std::find(integer_free_functions.begin(), integer_free_functions.end(), name) ==
        integer_free_functions.end()) {
        return std::nullopt;
    }
    return name.ends_with("_neg") ? std::size_t{1} : std::size_t{2};
}

std::string free_function_message(std::string_view name) {
    const std::string call(name);
    const bool unary = integer_free_function_arity(name) == std::size_t{1};
    return "`" + call + "` is a free function: write `" + call +
           (unary ? "(a: ...)`" : "(a: ..., b: ...)`");
}

std::optional<Fix> free_function_fix(std::string_view name, Span call,
                                     const std::vector<std::string>& operands) {
    if (integer_free_function_arity(name) != operands.size()) {
        return std::nullopt;
    }
    std::string replacement = std::string(name) + "(";
    for (std::size_t i = 0; i < operands.size(); ++i) {
        if (operands[i].empty()) {
            return std::nullopt;
        }
        replacement += (i == 0 ? "a: " : ", b: ") + operands[i];
    }
    replacement += ")";
    std::string title = "call the free function `" + std::string(name) + "`";
    return Fix{std::move(title), {TextEdit{call, std::move(replacement)}}};
}

// ---------------------------------------------------------------------------
// Callables and tests.

void Resolver::walk_callable(const ast::Item& item, const std::vector<ast::Param>& params,
                             const ast::TypeExpr& return_type, const ast::Clauses& clauses,
                             const ast::Block& body) {
    owner_ = &item;
    current_ = no_index;
    open_scope(item.span);
    walk_params(params);
    resolve_type(return_type);
    walk_clauses(clauses);
    walk_block(body);
    close_scope();
}

void Resolver::walk_params(const std::vector<ast::Param>& params) {
    std::vector<const ast::Param*> seen;
    for (const ast::Param& param : params) {
        resolve_type(param.type);
        const ast::Param* first = nullptr;
        for (const ast::Param* earlier : seen) {
            if (earlier->name.name == param.name.name) {
                first = earlier;
                break;
            }
        }
        if (first != nullptr) {
            note_name(param.name, false);
            report_duplicate(param.name.name, param.name.span, first->name.span, "parameter");
            continue;
        }
        seen.push_back(&param);
        declare_local(param.name, LocalKind::parameter, false, &param.type, &param);
    }
}

void Resolver::walk_clauses(const ast::Clauses& clauses) {
    for (const ast::ContractClause& clause : clauses.requires_clauses) {
        walk_ptr(clause.condition);
    }
    for (const ast::ContractClause& clause : clauses.ensures_clauses) {
        walk_ptr(clause.condition);
    }
}

// Each case body is its own scope (§5.7).
void Resolver::walk_test_case(const ast::Item& item, const ast::TestCase& test_case) {
    owner_ = &item;
    current_ = no_index;
    open_scope(test_case.span);
    for (const ast::StmtPtr& stmt : test_case.body) {
        walk_stmt_ptr(stmt);
    }
    close_scope();
}

// ---------------------------------------------------------------------------
// Scopes and locals.

std::uint32_t Resolver::open_scope(Span span) {
    const auto index = static_cast<std::uint32_t>(result_.scopes.size());
    result_.scopes.push_back(Scope{current_, span, owner_, {}});
    current_ = index;
    return index;
}

void Resolver::close_scope() { current_ = result_.scopes[current_].parent; }

void Resolver::declare_local(const ast::Identifier& name, LocalKind kind, bool is_mut,
                             const ast::TypeExpr* type, const void* node) {
    note_name(name, false);
    check_shadowing(name);
    const auto index = static_cast<std::uint32_t>(result_.locals.size());
    result_.locals.push_back(Local{name.name, kind, name.span, is_mut, type, current_});
    result_.scopes[current_].locals.push_back(index);
    result_.declared_locals[node] = index;
}

// No shadowing (§5.1): a visible local, a top-level function or a built-in
// function. `entry main` is not a value, so it never collides.
void Resolver::check_shadowing(const ast::Identifier& name) {
    for (std::uint32_t scope = current_; scope != no_index; scope = result_.scopes[scope].parent) {
        for (const std::uint32_t id : result_.scopes[scope].locals) {
            const Local& earlier = result_.locals[id];
            if (earlier.name == name.name) {
                error("AZ-E0203",
                      "`" + name.name + "` shadows a visible local, parameter or binder",
                      name.span, std::nullopt, {Note{"previous declaration", earlier.span}});
                return;
            }
        }
    }
    if (const auto function = result_.functions.find(name.name);
        function != result_.functions.end()) {
        error("AZ-E0203", "`" + name.name + "` shadows a top-level function", name.span,
              std::nullopt,
              {Note{"function declared here", function->second.function->span}});
    } else if (is_builtin_function(name.name)) {
        error("AZ-E0203", "`" + name.name + "` shadows a built-in function", name.span);
    }
}

std::optional<ValueBinding> Resolver::lookup_value(std::string_view name) const {
    for (std::uint32_t scope = current_; scope != no_index; scope = result_.scopes[scope].parent) {
        const std::vector<std::uint32_t>& ids = result_.scopes[scope].locals;
        for (auto id = ids.rbegin(); id != ids.rend(); ++id) {
            const Local& local = result_.locals[*id];
            if (local.name == name) {
                return ValueBinding{ValueKind::local, local.name, nullptr, *id};
            }
        }
    }
    if (const auto function = result_.functions.find(name); function != result_.functions.end()) {
        return function->second;
    }
    if (is_builtin_function(name)) {
        return ValueBinding{ValueKind::builtin_function, std::string(name), nullptr, no_index};
    }
    return std::nullopt;
}

Candidates Resolver::visible_value_names() const {
    Candidates names;
    for (std::uint32_t scope = current_; scope != no_index; scope = result_.scopes[scope].parent) {
        for (const std::uint32_t id : result_.scopes[scope].locals) {
            add_plain(names, result_.locals[id].name);
        }
    }
    for (const auto& entry : result_.functions) {
        add_plain(names, entry.first);
    }
    for (const std::string_view builtin : builtin_function_names()) {
        add_plain(names, std::string(builtin));
    }
    return names;
}

// ---------------------------------------------------------------------------
// Statements.

void Resolver::walk_block(const ast::Block& block) {
    open_scope(block.span);
    for (const ast::StmtPtr& stmt : block.stmts) {
        walk_stmt_ptr(stmt);
    }
    close_scope();
}

void Resolver::walk_stmt_ptr(const ast::StmtPtr& stmt) {
    if (stmt) {
        walk_stmt(*stmt);
    }
}

void Resolver::walk_stmt(const ast::Stmt& stmt) {
    std::visit([this, &stmt](const auto& node) { stmt_node(node, stmt); }, stmt.node);
}

// The initializer is resolved before the name is declared, so a `let` never
// sees itself.
void Resolver::stmt_node(const ast::LetStmt& node, const ast::Stmt&) {
    walk_ptr(node.value);
    if (node.type) {
        resolve_type(*node.type);
    }
    if (node.name) {
        const ast::TypeExpr* type = node.type.has_value() ? &*node.type : nullptr;
        declare_local(*node.name, LocalKind::let, node.is_mut, type, &node);
    }
}

void Resolver::stmt_node(const ast::AssignStmt& node, const ast::Stmt&) {
    walk_ptr(node.target);
    walk_ptr(node.value);
}

void Resolver::stmt_node(const ast::IfStmt& node, const ast::Stmt&) {
    walk_ptr(node.condition);
    walk_block(node.then_block);
    if (node.else_if) {
        walk_stmt(*node.else_if);
    }
    if (node.else_block) {
        walk_block(*node.else_block);
    }
}

void Resolver::stmt_node(const ast::WhileStmt& node, const ast::Stmt&) {
    walk_ptr(node.condition);
    walk_block(node.body);
}

// The collection is resolved outside the loop variable's scope.
void Resolver::stmt_node(const ast::ForStmt& node, const ast::Stmt& stmt) {
    walk_ptr(node.collection);
    resolve_type(node.type);
    open_scope(stmt.span);
    declare_local(node.variable, LocalKind::for_variable, false, &node.type, &node);
    walk_block(node.body);
    close_scope();
}

void Resolver::stmt_node(const ast::MatchStmt& node, const ast::Stmt&) {
    walk_ptr(node.scrutinee);
    for (const ast::MatchArm& arm : node.arms) {
        walk_arm(arm);
    }
}

void Resolver::stmt_node(const ast::ReturnStmt& node, const ast::Stmt&) { walk_ptr(node.value); }

void Resolver::stmt_node(const ast::ExpectStmt& node, const ast::Stmt&) {
    walk_ptr(node.condition);
}

void Resolver::stmt_node(const ast::ExprStmt& node, const ast::Stmt&) { walk_ptr(node.expr); }

// A binder is visible inside its arm only.
void Resolver::walk_arm(const ast::MatchArm& arm) {
    open_scope(arm.span);
    walk_pattern(arm.pattern);
    if (arm.pattern.binder && arm.pattern.binder->name) {
        declare_local(*arm.pattern.binder->name, LocalKind::pattern_binder, false, nullptr,
                      &*arm.pattern.binder);
    }
    if (const auto* block = std::get_if<ast::Block>(&arm.body)) {
        walk_block(*block);
    } else if (const auto* stmt = std::get_if<ast::StmtPtr>(&arm.body)) {
        walk_stmt_ptr(*stmt);
    }
    close_scope();
}

// ---------------------------------------------------------------------------
// Patterns and variants.

void Resolver::walk_pattern(const ast::Pattern& pattern) {
    note_name(pattern.variant, true);
    std::optional<VariantBinding> variant;
    if (pattern.enum_name) {
        note_name(*pattern.enum_name, true);
        const auto type = result_.types.find(pattern.enum_name->name);
        if (type == result_.types.end()) {
            report_unresolved_type_name(*pattern.enum_name);
        } else {
            variant = find_qualified(type->second, pattern.variant);
        }
    } else {
        variant = find_unqualified(pattern.variant);
    }
    if (variant) {
        result_.pattern_variants[&pattern] = *variant;
    }
}

// A bare type name slot (a struct literal, the enum of a pattern). `M.T` is
// AZ-E0208 or AZ-E0201 (report_qualified); an unqualified name that exactly one
// used module declares `pub` gets the fix that qualifies it (M1).
void Resolver::report_unresolved_type_name(const ast::Identifier& name) {
    if (name.name.find('.') != std::string::npos) {
        report_qualified(name, true);
        return;
    }
    std::optional<Fix> fix = qualify_fix(name, true);
    if (!fix) {
        Candidates names;
        for (const auto& entry : result_.types) {
            add_plain(names, entry.first);
        }
        if (const auto candidate = single_candidate(name.name, names)) {
            fix = replace_fix(name.span, name.name, *candidate);
        }
    }
    error("AZ-E0201", "unresolved name `" + name.name + "`", name.span, std::move(fix));
}

// `Enum.Variant` against a user enum, ExitCode or IoError (Option and Result
// variants are never qualified). An unknown variant is AZ-E0201.
std::optional<VariantBinding> Resolver::find_qualified(const TypeBinding& type,
                                                       const ast::Identifier& variant) {
    Candidates names;
    const ast::EnumDecl* decl = nullptr;
    if (type.kind == TypeKind::enumeration && type.item != nullptr) {
        decl = std::get_if<ast::EnumDecl>(&type.item->node);
    }
    if (decl != nullptr) {
        std::uint32_t index = 0;
        for (const ast::VariantDecl& entry : decl->variants) {
            if (entry.name.name == variant.name) {
                return VariantBinding{type.name, entry.name.name, type.item,
                                      &entry,    index,           entry.payload.has_value()};
            }
            add_plain(names, entry.name.name);
            ++index;
        }
    } else if (type.kind == TypeKind::builtin && (type.name == "ExitCode" || type.name == "IoError")) {
        if (std::optional<VariantBinding> found = builtin_variant(type.name, variant.name)) {
            return found;
        }
        for (const std::string& name : builtin_variant_names(type.name)) {
            add_plain(names, name);
        }
    }
    std::optional<Fix> fix;
    if (const auto candidate = single_candidate(variant.name, names)) {
        fix = replace_fix(variant.span, variant.name, *candidate);
    }
    error("AZ-E0201", "`" + type.name + "` has no variant `" + variant.name + "`", variant.span,
          std::move(fix));
    return std::nullopt;
}

// A variant written without its enum: `Some`, `None`, `Ok` and `Error` are
// the built-in constructors; any other is AZ-E0205 when an enum declares it
// and AZ-E0201 when none does.
std::optional<VariantBinding> Resolver::find_unqualified(const ast::Identifier& variant) {
    if (std::optional<VariantBinding> builtin = builtin_constructor(variant.name)) {
        return builtin;
    }
    std::vector<VariantBinding> declaring;
    Candidates names;
    for (const auto& [type_name, type] : result_.types) {
        const ast::EnumDecl* decl = nullptr;
        if (type.kind == TypeKind::enumeration && type.item != nullptr) {
            decl = std::get_if<ast::EnumDecl>(&type.item->node);
        }
        if (decl == nullptr) {
            continue;
        }
        std::uint32_t index = 0;
        bool found = false;
        for (const ast::VariantDecl& entry : decl->variants) {
            if (entry.name.name == variant.name && !found) {
                found = true;
                declaring.push_back(VariantBinding{type_name, entry.name.name, type.item, &entry,
                                                   index, entry.payload.has_value()});
            }
            names.emplace_back(entry.name.name, type_name + "." + entry.name.name);
            ++index;
        }
    }
    if (declaring.size() == 1) {
        const VariantBinding& only = declaring.front();
        const std::string qualified = only.enum_name + "." + only.name;
        const Span at{variant.span.start, variant.span.start};
        error("AZ-E0205", "user enum variant `" + only.name + "` must be written `" + qualified + "`",
              variant.span, Fix{"qualify as `" + qualified + "`", {TextEdit{at, only.enum_name + "."}}});
        return only;
    }
    if (declaring.size() > 1) {
        error("AZ-E0205",
              "user enum variant `" + variant.name + "` is declared by several enums; write `Enum." +
                  variant.name + "`",
              variant.span);
        return std::nullopt;
    }
    for (const std::string_view constructor : {"Some", "None", "Ok", "Error"}) {
        add_plain(names, std::string(constructor));
    }
    std::optional<Fix> fix;
    if (const auto candidate = single_candidate(variant.name, names)) {
        fix = replace_fix(variant.span, variant.name, *candidate);
    }
    error("AZ-E0201", "unresolved variant `" + variant.name + "`", variant.span, std::move(fix));
    return std::nullopt;
}

// ---------------------------------------------------------------------------
// Expressions.

void Resolver::walk_ptr(const ast::ExprPtr& expr) {
    if (expr) {
        walk_expr(*expr);
    }
}

void Resolver::walk_expr(const ast::Expr& expr) {
    std::visit([this, &expr](const auto& node) { expr_node(node, expr); }, expr.node);
}

void Resolver::walk_args(const std::vector<ast::Arg>& args) {
    for (const ast::Arg& arg : args) {
        if (arg.name) {
            note_name(*arg.name, false);
        }
        walk_ptr(arg.value);
    }
}

void Resolver::resolve_value(const ast::Expr& expr, const ast::Identifier& name) {
    if (const std::optional<ValueBinding> binding = lookup_value(name.name)) {
        result_.values[&expr] = *binding;
        return;
    }
    if (name.name == "main") {
        error("AZ-E0201", "`main` is the entry point, not a value, and cannot be named or called",
              name.span);
        return;
    }
    // M1: `M.x` is AZ-E0208 or AZ-E0201 (report_qualified); an unqualified name
    // that exactly one used module declares `pub` gets the fix that qualifies it.
    if (name.name.find('.') != std::string::npos) {
        report_qualified(name, false);
        return;
    }
    std::optional<Fix> fix = qualify_fix(name, false);
    if (!fix) {
        if (const auto candidate = single_candidate(name.name, visible_value_names())) {
            fix = replace_fix(name.span, name.name, *candidate);
        }
    }
    error("AZ-E0201", "unresolved name `" + name.name + "`", name.span, std::move(fix));
}

void Resolver::check_static_op(const ast::Identifier& method) {
    Candidates names;
    for (const std::string_view operation : static_operations) {
        if (operation == method.name) {
            return;
        }
        add_plain(names, std::string(operation));
    }
    std::optional<Fix> fix;
    if (const auto candidate = single_candidate(method.name, names)) {
        fix = replace_fix(method.span, method.name, *candidate);
    }
    error("AZ-E0201", "unresolved type-qualified operation `" + method.name + "`", method.span,
          std::move(fix));
}

void Resolver::expr_node(const ast::IntLiteral&, const ast::Expr&) {}
void Resolver::expr_node(const ast::FloatLiteral&, const ast::Expr&) {}
void Resolver::expr_node(const ast::StringLiteral&, const ast::Expr&) {}
void Resolver::expr_node(const ast::BoolLiteral&, const ast::Expr&) {}
void Resolver::expr_node(const ast::UnitLiteral&, const ast::Expr&) {}
void Resolver::expr_node(const ast::ResultExpr&, const ast::Expr&) {}

void Resolver::expr_node(const ast::NameExpr& node, const ast::Expr& expr) {
    note_name(node.name, false);
    resolve_value(expr, node.name);
}

void Resolver::expr_node(const ast::CallExpr& node, const ast::Expr& expr) {
    note_name(node.callee, false);
    resolve_value(expr, node.callee);
    walk_args(node.args);
}

void Resolver::expr_node(const ast::VariantExpr& node, const ast::Expr& expr) {
    note_name(node.variant, true);
    std::optional<VariantBinding> variant;
    if (node.enum_type) {
        resolve_type(*node.enum_type);
        if (const TypeBinding* type = result_.type(*node.enum_type)) {
            variant = find_qualified(*type, node.variant);
        }
    } else {
        variant = find_unqualified(node.variant);
    }
    if (variant) {
        result_.expr_variants[&expr] = *variant;
    }
    walk_ptr(node.payload);
}

void Resolver::expr_node(const ast::StaticCallExpr& node, const ast::Expr& expr) {
    resolve_type(node.type);
    note_name(node.method, false);
    if (is_integer_type_name(node.type) && integer_free_function_arity(node.method.name)) {
        // DIAG-1: `Int64.wrapping_add(a: x, b: y)` is AZ-E0322; the fix drops the type
        // prefix and names the arguments `a:` and `b:` in order.
        std::optional<Fix> fix;
        if (source_ != nullptr) {
            std::vector<std::string> operands;
            for (const ast::Arg& arg : node.args) {
                // The fix names the operands by place: a label naming another place would
                // swap them in a call that still checks, so it gets no fix (an empty operand).
                const bool placed = !arg.name || arg.name->name == (operands.empty() ? "a" : "b");
                operands.push_back(arg.value && placed ? std::string(source_->slice(arg.value->span))
                                                       : std::string());
            }
            fix = free_function_fix(node.method.name, expr.span, operands);
        }
        error("AZ-E0322", free_function_message(node.method.name), node.method.span, std::move(fix));
    } else if (node.method.name != "from_list" || node.type.name.name != "Bytes") {
        // STD-2: `from_list` is a type-qualified operation of `Bytes` alone.
        check_static_op(node.method);
    }
    walk_args(node.args);
}

void Resolver::expr_node(const ast::StructLiteralExpr& node, const ast::Expr& expr) {
    note_name(node.type_name, true);
    const auto type = result_.types.find(node.type_name.name);
    if (type != result_.types.end()) {
        result_.struct_literals[&expr] = type->second;
    } else {
        report_unresolved_type_name(node.type_name);
    }
    for (const ast::FieldInit& field : node.fields) {
        note_name(field.name, false);
        walk_ptr(field.value);
    }
}

void Resolver::expr_node(const ast::ParenExpr& node, const ast::Expr&) { walk_ptr(node.inner); }

// `.field` and `.method` need the receiver's type; their names are the type
// checker's (see resolve.hpp).
void Resolver::expr_node(const ast::FieldExpr& node, const ast::Expr&) {
    walk_ptr(node.base);
    note_name(node.field, false);
}

void Resolver::expr_node(const ast::MethodCallExpr& node, const ast::Expr&) {
    walk_ptr(node.receiver);
    note_name(node.method, false);
    walk_args(node.args);
}

void Resolver::expr_node(const ast::IndexExpr& node, const ast::Expr&) {
    walk_ptr(node.base);
    walk_ptr(node.index);
}

void Resolver::expr_node(const ast::UnaryExpr& node, const ast::Expr&) { walk_ptr(node.operand); }

void Resolver::expr_node(const ast::BinaryExpr& node, const ast::Expr&) {
    walk_ptr(node.lhs);
    walk_ptr(node.rhs);
}

void Resolver::expr_node(const ast::PlaceOpExpr& node, const ast::Expr&) {
    walk_ptr(node.operand);
}

void Resolver::expr_node(const ast::TryExpr& node, const ast::Expr&) { walk_ptr(node.operand); }

// §5.2: a hole lists the locals visible at it, in declaration order. Locals get
// indices as they are declared, so the sorted indices are that order; of two
// locals with one name only the innermost (the later declared) is kept.
void Resolver::expr_node(const ast::HoleExpr&, const ast::Expr& expr) {
    std::vector<std::uint32_t> visible;
    for (std::uint32_t scope = current_; scope != no_index; scope = result_.scopes[scope].parent) {
        const std::vector<std::uint32_t>& ids = result_.scopes[scope].locals;
        visible.insert(visible.end(), ids.begin(), ids.end());
    }
    std::sort(visible.begin(), visible.end());
    std::vector<std::uint32_t> kept;
    for (auto id = visible.rbegin(); id != visible.rend(); ++id) {
        const bool shadowed = std::any_of(kept.begin(), kept.end(), [&](std::uint32_t other) {
            return result_.locals[other].name == result_.locals[*id].name;
        });
        if (!shadowed) {
            kept.push_back(*id);
        }
    }
    std::reverse(kept.begin(), kept.end());
    result_.holes.push_back(HoleSite{&expr, owner_, std::move(kept)});
}

}  // namespace azri::detail
