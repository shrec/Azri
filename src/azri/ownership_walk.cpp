#include <cstdint>
#include <variant>
#include <vector>

#include "azri/ownership_internal.hpp"

// Context lookups and syntactic walks shared by the ownership stage.
namespace azri::ownership_detail {

namespace {

const Type* valid(const Type* type) {
    return type != nullptr && type->tag != TypeTag::error ? type : nullptr;
}

bool block_returns(const Context& ctx, const StmtList& stmts) {
    for (const ast::StmtPtr& stmt : stmts) {
        if (stmt && returns(ctx, *stmt)) {
            return true;
        }
    }
    return false;
}

bool arm_returns(const Context& ctx, const ast::MatchArm& arm) {
    if (const auto* block = std::get_if<ast::Block>(&arm.body)) {
        return block_returns(ctx, block->stmts);
    }
    const auto* single = std::get_if<ast::StmtPtr>(&arm.body);
    return single != nullptr && *single && returns(ctx, **single);
}

void visit_args(const std::vector<ast::Arg>& args, const ExprFn& on_expr) {
    for (const ast::Arg& arg : args) {
        if (arg.value) {
            visit_expr(*arg.value, on_expr);
        }
    }
}

void visit_list(const StmtList& stmts, const StmtFn& on_stmt, const ExprFn& on_expr) {
    for (const ast::StmtPtr& stmt : stmts) {
        if (stmt) {
            visit_stmt(*stmt, on_stmt, on_expr);
        }
    }
}

void visit_ptr(const ast::ExprPtr& expr, const ExprFn& on_expr) {
    if (expr) {
        visit_expr(*expr, on_expr);
    }
}

void visit_match(const ast::MatchStmt& match, const StmtFn& on_stmt, const ExprFn& on_expr) {
    visit_ptr(match.scrutinee, on_expr);
    for (const ast::MatchArm& arm : match.arms) {
        if (const auto* block = std::get_if<ast::Block>(&arm.body)) {
            visit_list(block->stmts, on_stmt, on_expr);
        } else if (const auto* single = std::get_if<ast::StmtPtr>(&arm.body)) {
            if (*single) {
                visit_stmt(**single, on_stmt, on_expr);
            }
        }
    }
}

}  // namespace

std::uint32_t Context::local_of(const ast::Expr& expr) const {
    if (!std::holds_alternative<ast::NameExpr>(expr.node)) {
        return none;
    }
    const ValueBinding* binding = program.value(expr);
    if (binding == nullptr || binding->kind != ValueKind::local ||
        binding->local >= program.locals.size()) {
        return none;
    }
    return binding->local;
}

const Type* Context::local_type(std::uint32_t local) const {
    return valid(typed.local_type(local));
}

const Type* Context::type_of(const ast::Expr& expr) const {
    return valid(typed.type_of(expr));
}

const ast::Expr& unparen(const ast::Expr& expr) {
    const ast::Expr* current = &expr;
    while (const auto* paren = std::get_if<ast::ParenExpr>(&current->node)) {
        if (!paren->inner) {
            break;
        }
        current = paren->inner.get();
    }
    return *current;
}

const ast::Expr* root_name(const ast::Expr& place) {
    const ast::Expr* current = &place;
    while (current != nullptr) {
        if (std::holds_alternative<ast::NameExpr>(current->node)) {
            return current;
        }
        if (const auto* field = std::get_if<ast::FieldExpr>(&current->node)) {
            current = field->base.get();
        } else if (const auto* index = std::get_if<ast::IndexExpr>(&current->node)) {
            current = index->base.get();
        } else {
            return nullptr;
        }
    }
    return nullptr;
}

bool is_terminating_call(const Context& ctx, const ast::Expr& expr) {
    const ast::Expr& inner = unparen(expr);
    const auto* call = std::get_if<ast::CallExpr>(&inner.node);
    if (call == nullptr || (call->callee.name != "panic" && call->callee.name != "exit")) {
        return false;
    }
    const ValueBinding* binding = ctx.program.value(inner);
    return binding != nullptr && binding->kind == ValueKind::builtin_function;
}

bool returns(const Context& ctx, const ast::Stmt& stmt) {
    if (std::holds_alternative<ast::ReturnStmt>(stmt.node)) {
        return true;
    }
    if (const auto* plain = std::get_if<ast::ExprStmt>(&stmt.node)) {
        return plain->expr && is_terminating_call(ctx, *plain->expr);
    }
    if (const auto* branch = std::get_if<ast::IfStmt>(&stmt.node)) {
        if (branch->else_if) {
            return block_returns(ctx, branch->then_block.stmts) && returns(ctx, *branch->else_if);
        }
        return branch->else_block && block_returns(ctx, branch->then_block.stmts) &&
               block_returns(ctx, branch->else_block->stmts);
    }
    if (const auto* match = std::get_if<ast::MatchStmt>(&stmt.node)) {
        if (match->arms.empty()) {
            return false;
        }
        for (const ast::MatchArm& arm : match->arms) {
            if (!arm_returns(ctx, arm)) {
                return false;
            }
        }
        return true;
    }
    return false;
}

void visit_expr(const ast::Expr& expr, const ExprFn& on_expr) {
    on_expr(expr);
    if (const auto* call = std::get_if<ast::CallExpr>(&expr.node)) {
        visit_args(call->args, on_expr);
    } else if (const auto* variant = std::get_if<ast::VariantExpr>(&expr.node)) {
        visit_ptr(variant->payload, on_expr);
    } else if (const auto* static_call = std::get_if<ast::StaticCallExpr>(&expr.node)) {
        visit_args(static_call->args, on_expr);
    } else if (const auto* literal = std::get_if<ast::StructLiteralExpr>(&expr.node)) {
        for (const ast::FieldInit& field : literal->fields) {
            visit_ptr(field.value, on_expr);
        }
    } else if (const auto* paren = std::get_if<ast::ParenExpr>(&expr.node)) {
        visit_ptr(paren->inner, on_expr);
    } else if (const auto* field = std::get_if<ast::FieldExpr>(&expr.node)) {
        visit_ptr(field->base, on_expr);
    } else if (const auto* method = std::get_if<ast::MethodCallExpr>(&expr.node)) {
        visit_ptr(method->receiver, on_expr);
        visit_args(method->args, on_expr);
    } else if (const auto* index = std::get_if<ast::IndexExpr>(&expr.node)) {
        visit_ptr(index->base, on_expr);
        visit_ptr(index->index, on_expr);
    } else if (const auto* unary = std::get_if<ast::UnaryExpr>(&expr.node)) {
        visit_ptr(unary->operand, on_expr);
    } else if (const auto* binary = std::get_if<ast::BinaryExpr>(&expr.node)) {
        visit_ptr(binary->lhs, on_expr);
        visit_ptr(binary->rhs, on_expr);
    } else if (const auto* place = std::get_if<ast::PlaceOpExpr>(&expr.node)) {
        visit_ptr(place->operand, on_expr);
    } else if (const auto* attempt = std::get_if<ast::TryExpr>(&expr.node)) {
        visit_ptr(attempt->operand, on_expr);
    }
}

void visit_stmt(const ast::Stmt& stmt, const StmtFn& on_stmt, const ExprFn& on_expr) {
    on_stmt(stmt);
    if (const auto* binding = std::get_if<ast::LetStmt>(&stmt.node)) {
        visit_ptr(binding->value, on_expr);
    } else if (const auto* assign = std::get_if<ast::AssignStmt>(&stmt.node)) {
        visit_ptr(assign->target, on_expr);
        visit_ptr(assign->value, on_expr);
    } else if (const auto* branch = std::get_if<ast::IfStmt>(&stmt.node)) {
        visit_ptr(branch->condition, on_expr);
        visit_list(branch->then_block.stmts, on_stmt, on_expr);
        if (branch->else_if) {
            visit_stmt(*branch->else_if, on_stmt, on_expr);
        }
        if (branch->else_block) {
            visit_list(branch->else_block->stmts, on_stmt, on_expr);
        }
    } else if (const auto* loop = std::get_if<ast::WhileStmt>(&stmt.node)) {
        visit_ptr(loop->condition, on_expr);
        visit_list(loop->body.stmts, on_stmt, on_expr);
    } else if (const auto* each = std::get_if<ast::ForStmt>(&stmt.node)) {
        visit_ptr(each->collection, on_expr);
        visit_list(each->body.stmts, on_stmt, on_expr);
    } else if (const auto* match = std::get_if<ast::MatchStmt>(&stmt.node)) {
        visit_match(*match, on_stmt, on_expr);
    } else if (const auto* back = std::get_if<ast::ReturnStmt>(&stmt.node)) {
        visit_ptr(back->value, on_expr);
    } else if (const auto* expectation = std::get_if<ast::ExpectStmt>(&stmt.node)) {
        visit_ptr(expectation->condition, on_expr);
    } else if (const auto* plain = std::get_if<ast::ExprStmt>(&stmt.node)) {
        visit_ptr(plain->expr, on_expr);
    }
}

std::vector<std::uint32_t> locals_in(const Context& ctx, const ast::Stmt& stmt) {
    std::vector<std::uint32_t> out;
    visit_stmt(
        stmt, [](const ast::Stmt&) {},
        [&](const ast::Expr& expr) {
            const std::uint32_t local = ctx.local_of(expr);
            if (local != none) {
                out.push_back(local);
            }
        });
    return out;
}

bool mentions(const Context& ctx, const ast::Stmt& stmt, std::uint32_t local) {
    for (const std::uint32_t found : locals_in(ctx, stmt)) {
        if (found == local) {
            return true;
        }
    }
    return false;
}

}  // namespace azri::ownership_detail
