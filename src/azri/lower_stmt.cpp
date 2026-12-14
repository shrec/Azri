#include <cstdint>
#include <limits>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

#include "azri/lower_internal.hpp"

// Statements (reference §2, §6.1), runtime contracts (§6.4) and return sites
// (§6.5). Every block is a scope; a `return` leaves every open scope at once
// because `ret` destroys every live local of the function.
namespace azri::lower_detail {

using ir::Op;

namespace {

constexpr std::uint32_t kUnset = std::numeric_limits<std::uint32_t>::max();

// True when the statement itself emits a bind_local into the enclosing scope:
// a `let` with a name. Nested blocks bind into their own scopes.
bool binds_local(const ast::Stmt& stmt) {
    const auto* let = std::get_if<ast::LetStmt>(&stmt.node);
    return let != nullptr && static_cast<bool>(let->name);
}

bool binds_local(const std::vector<ast::StmtPtr>& stmts) {
    for (const ast::StmtPtr& each : stmts) {
        if (binds_local(*each)) {
            return true;
        }
    }
    return false;
}

}  // namespace

void FunctionLowerer::contracts(const ast::Clauses& clauses) {
    clauses_ = &clauses;
    for (const ast::ContractClause& clause : clauses.requires_clauses) {
        value(*clause.condition);
        emit(ir::make(Op::require, clause.condition->span));
    }
}

void FunctionLowerer::statements(const std::vector<ast::StmtPtr>& stmts) {
    for (const ast::StmtPtr& each : stmts) {
        stmt(*each);
    }
}

void FunctionLowerer::finish_body() {
    emit(ir::make(Op::push_unit));
    if (result_.tag == TypeTag::unit) {
        emit_return();
        return;
    }
    // A non-Unit body returns on every path (AZ-E0312), so control never gets
    // here; the instruction keeps every forward jump target inside the code.
    emit(ir::make(Op::ret));
}

void FunctionLowerer::emit_return() {
    if (clauses_ == nullptr || clauses_->ensures_clauses.empty()) {
        emit(ir::make(Op::ret));
        return;
    }
    const std::uint32_t result = result_slot();
    emit(ir::make_operand(Op::bind_local, result));
    for (const ast::ContractClause& clause : clauses_->ensures_clauses) {
        value(*clause.condition);
        emit(ir::make(Op::ensure, clause.condition->span));
    }
    emit(ir::make_operand(Op::move_local, result));
    emit(ir::make(Op::ret));
}

void FunctionLowerer::stmt(const ast::Stmt& stmt) {
    std::visit([&](const auto& node) { stmt_node(node, stmt); }, stmt.node);
}

// A scope only matters to the locals bound directly in it: scope_end destroys
// what was bound since scope_begin, so a block without a named `let` needs no
// pair. Locals of nested blocks belong to the nested block's own scope.
void FunctionLowerer::block(const ast::Block& block) {
    const bool scoped = binds_local(block.stmts);
    if (scoped) {
        emit(ir::make(Op::scope_begin));
    }
    statements(block.stmts);
    if (scoped) {
        emit(ir::make(Op::scope_end));
    }
}

void FunctionLowerer::stmt_node(const ast::LetStmt& node, const ast::Stmt&) {
    value(*node.value);
    if (!node.name) {
        emit(ir::make(Op::pop));  // `let _`: the value goes at the end of the statement
        return;
    }
    emit(ir::make_operand(Op::bind_local, declare(local_index(cx_.resolved.local(node)))));
}

// §6.1: the target's index and field subexpressions, the right side, then the
// store, which replaces (destroys) the old value.
void FunctionLowerer::stmt_node(const ast::AssignStmt& node, const ast::Stmt&) {
    if (std::holds_alternative<ast::NameExpr>(node.target->node)) {
        const std::uint32_t target = local_slot(*node.target);
        value(*node.value);
        emit(ir::make_operand(Op::store_local, target));
        return;
    }
    if (assign_entry(node)) {
        return;
    }
    address(*node.target);
    value(*node.value);
    emit(ir::make(Op::store));
}

// C3 `d[key] = v` inserts or replaces: a missing key has no address, so the
// store goes through dictionary_set, in the same §6.1 order.
bool FunctionLowerer::assign_entry(const ast::AssignStmt& node) {
    const auto* index = std::get_if<ast::IndexExpr>(&node.target->node);
    if (index == nullptr) {
        return false;
    }
    const bool derefs = cx_.typed.index_derefs.contains(node.target.get());
    const Type& base = cx_.type_of(*index->base);
    if ((derefs ? base.args.at(0) : base).tag != TypeTag::dictionary) {
        return false;
    }
    address(*index->base);
    if (derefs) {
        emit(ir::make(Op::deref));
    }
    value(*index->index);
    value(*node.value);
    emit(ir::make_builtin(ir::Builtin::dictionary_set, node.target->span));
    emit(ir::make(Op::pop));
    return true;
}

void FunctionLowerer::stmt_node(const ast::IfStmt& node, const ast::Stmt&) {
    value(*node.condition);
    const std::uint32_t skip_then = emit(ir::make(Op::jump_if_false));
    block(node.then_block);
    if (!node.else_if && !node.else_block) {
        patch(skip_then, next());
        return;
    }
    const std::uint32_t skip_else = emit(ir::make(Op::jump));
    patch(skip_then, next());
    if (node.else_if) {
        stmt(*node.else_if);
    } else {
        block(*node.else_block);
    }
    patch(skip_else, next());
}

void FunctionLowerer::stmt_node(const ast::WhileStmt& node, const ast::Stmt&) {
    const std::uint32_t top = next();
    value(*node.condition);
    const std::uint32_t exit = emit(ir::make(Op::jump_if_false));
    block(node.body);
    emit(ir::make_operand(Op::jump, top));
    patch(exit, next());
}

// `for key: Ref<K> in d` (C5): the hidden index runs over entry positions,
// dictionary_next skips removed entries, and dictionary_key_at addresses the key
// in place. The body cannot change `d` (AZ-E0607), so the positions stay valid.
void FunctionLowerer::for_keys(const ast::ForStmt& node, const Type& dictionary) {
    const Span at = node.collection->span;
    const std::uint32_t items =
        hidden("for.collection", ir::make_type(ir::TypeKind::ref, {cx_.ir_type(dictionary)}));
    emit(ir::make_operand(Op::store_local, items));
    const std::uint32_t index = hidden("for.index", ir::make_type(ir::TypeKind::int64));
    emit(ir::push_int(ir::Num::int64, 0));
    emit(ir::make_operand(Op::store_local, index));
    const std::uint32_t top = next();
    emit(ir::make_operand(Op::load_local, items));
    emit(ir::make_operand(Op::load_local, index));
    emit(ir::make_builtin(ir::Builtin::dictionary_next, at));
    emit(ir::make_operand(Op::store_local, index));
    emit(ir::make_operand(Op::load_local, index));
    emit(ir::push_int(ir::Num::int64, 0));
    emit(ir::make(Op::ge));
    const std::uint32_t exit = emit(ir::make(Op::jump_if_false));
    emit(ir::make(Op::scope_begin));
    emit(ir::make_operand(Op::load_local, items));
    emit(ir::make_operand(Op::load_local, index));
    emit(ir::make_builtin(ir::Builtin::dictionary_key_at, at));
    emit(ir::make_operand(Op::bind_local, declare(local_index(cx_.resolved.local(node)))));
    statements(node.body.stmts);
    emit(ir::make(Op::scope_end));
    emit(ir::make_operand(Op::load_local, index));
    emit(ir::push_int(ir::Num::int64, 1));
    emit(ir::make(Op::add, at));
    emit(ir::make_operand(Op::store_local, index));
    emit(ir::make_operand(Op::jump, top));
    patch(exit, next());
}

// `for x: Ref<T> in c`: the address of the vector and the index live in hidden
// slots; each iteration binds a fresh `x` to the address of element i.
void FunctionLowerer::stmt_node(const ast::ForStmt& node, const ast::Stmt&) {
    const Type& collection = cx_.type_of(*node.collection);
    const bool handle = is_reference(collection);
    const Type& vector = handle ? collection.args.at(0) : collection;
    address(*node.collection);
    if (handle) {
        emit(ir::make(Op::deref));
    }
    if (vector.tag == TypeTag::dictionary) {
        for_keys(node, vector);
        return;
    }
    const std::uint32_t items =
        hidden("for.collection", ir::make_type(ir::TypeKind::ref, {cx_.ir_type(vector)}));
    emit(ir::make_operand(Op::store_local, items));
    const std::uint32_t index = hidden("for.index", ir::make_type(ir::TypeKind::int64));
    emit(ir::push_int(ir::Num::int64, 0));
    emit(ir::make_operand(Op::store_local, index));
    const std::uint32_t top = next();
    emit(ir::make_operand(Op::load_local, index));
    emit(ir::make_operand(Op::load_local, items));
    emit(ir::make_builtin(ir::Builtin::vector_length));
    emit(ir::make(Op::lt));
    const std::uint32_t exit = emit(ir::make(Op::jump_if_false));
    emit(ir::make(Op::scope_begin));
    emit(ir::make_operand(Op::load_local, items));
    emit(ir::make_operand(Op::load_local, index));
    emit(ir::make(Op::addr_index, node.collection->span));
    emit(ir::make_operand(Op::bind_local, declare(local_index(cx_.resolved.local(node)))));
    statements(node.body.stmts);
    emit(ir::make(Op::scope_end));
    emit(ir::make_operand(Op::load_local, index));
    emit(ir::push_int(ir::Num::int64, 1));
    emit(ir::make(Op::add, node.collection->span));
    emit(ir::make_operand(Op::store_local, index));
    emit(ir::make_operand(Op::jump, top));
    patch(exit, next());
}

// branch_tag on the scrutinee (a value, or an address for `match ref x`);
// each arm takes the payload or drops the scrutinee, in its own scope.
void FunctionLowerer::stmt_node(const ast::MatchStmt& node, const ast::Stmt&) {
    value(*node.scrutinee);
    const std::uint32_t branch = emit(ir::make(Op::branch_tag, node.scrutinee->span));
    std::vector<std::uint32_t> targets;
    std::vector<std::uint32_t> exits;
    for (const ast::MatchArm& each : node.arms) {
        const VariantBinding* binding = cx_.resolved.variant(each.pattern);
        if (binding == nullptr) {
            internal_error("a match arm without a resolved variant");
        }
        const std::uint32_t tag = variant_tag(*binding);
        if (targets.size() <= tag) {
            targets.resize(tag + 1, kUnset);
        }
        targets[tag] = next();
        arm(each);
        exits.push_back(emit(ir::make(Op::jump)));
    }
    const std::uint32_t end = next();
    for (const std::uint32_t exit : exits) {
        patch(exit, end);
    }
    for (std::uint32_t& target : targets) {
        if (target == kUnset) {
            target = end;  // no arm names it: the match is exhaustive (AZ-E0309)
        }
    }
    set_targets(branch, std::move(targets));
}

void FunctionLowerer::arm(const ast::MatchArm& each) {
    const std::optional<ast::Binder>& binder = each.pattern.binder;
    const bool binds_payload = binder && binder->name;
    const auto* body = std::get_if<ast::Block>(&each.body);
    const bool scoped =
        binds_payload || (body != nullptr ? binds_local(body->stmts)
                                          : binds_local(*std::get<ast::StmtPtr>(each.body)));
    if (scoped) {
        emit(ir::make(Op::scope_begin));
    }
    if (binds_payload) {
        emit(ir::make(Op::unwrap_payload));
        emit(ir::make_operand(Op::bind_local, declare(local_index(cx_.resolved.local(*binder)))));
    } else {
        emit(ir::make(Op::pop));
    }
    if (body != nullptr) {
        statements(body->stmts);
    } else {
        stmt(*std::get<ast::StmtPtr>(each.body));
    }
    if (scoped) {
        emit(ir::make(Op::scope_end));
    }
}

// `return name` of a whole non-copy local moves it (§5.5).
bool FunctionLowerer::moves_implicitly(const ast::Expr& value) const {
    if (!std::holds_alternative<ast::NameExpr>(value.node)) {
        return false;
    }
    const ValueBinding* binding = cx_.resolved.value(value);
    if (binding == nullptr || binding->kind != ValueKind::local) {
        return false;
    }
    const Type* type = cx_.typed.local_type(binding->local);
    return type != nullptr && !cx_.typed.is_copy(*type);
}

void FunctionLowerer::stmt_node(const ast::ReturnStmt& node, const ast::Stmt&) {
    if (!node.value) {
        emit(ir::make(Op::push_unit));
    } else if (moves_implicitly(*node.value)) {
        emit(ir::make_operand(Op::move_local, local_slot(*node.value)));
    } else {
        value(*node.value);
    }
    emit_return();
}

void FunctionLowerer::stmt_node(const ast::ExpectStmt& node, const ast::Stmt& stmt) {
    value(*node.condition);
    emit(ir::make(Op::expect, stmt.span));
}

void FunctionLowerer::stmt_node(const ast::ExprStmt& node, const ast::Stmt&) {
    value(*node.expr);
    emit(ir::make(Op::pop));
}

}  // namespace azri::lower_detail
