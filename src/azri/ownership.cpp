#include <cstddef>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "azri/ownership.hpp"
#include "azri/ownership_internal.hpp"

// Entry of the ownership stage: the placement rule (AZ-E0606) over every type
// expression, then one control-flow unit per fn, entry and test case, each
// site reported with one code (see ownership.hpp).
namespace azri {

namespace od = ownership_detail;

namespace {

// One code per site: the lowest of the codes that hold there, with its fix
// only when no other code holds.
void report_site(od::Candidates candidates, DiagnosticSink& sink) {
    if (candidates.empty()) {
        return;
    }
    std::size_t best = 0;
    for (std::size_t i = 1; i < candidates.size(); ++i) {
        if (candidates[i].code < candidates[best].code) {
            best = i;
        }
    }
    od::Candidate& chosen = candidates[best];
    Diagnostic diagnostic{};
    diagnostic.code = chosen.code;
    diagnostic.severity = Severity::error;
    diagnostic.message = chosen.message.empty() ? std::string(od::message(chosen.code))
                                                : std::move(chosen.message);
    diagnostic.span = chosen.span;
    diagnostic.notes = std::move(chosen.notes);
    if (candidates.size() == 1) {
        diagnostic.fix = std::move(chosen.fix);
    }
    sink.report(std::move(diagnostic));
}

// §5.6 placement: `Ref<T>`/`Mut<T>` only as the whole type of a parameter, a
// `let` or a `for` variable. A forbidden one is reported once.
void placement(const od::Context& ctx, const ast::TypeExpr& type, bool allowed,
               DiagnosticSink& sink) {
    const auto found = ctx.typed.type_exprs.find(&type);
    const bool reference = found != ctx.typed.type_exprs.end() &&
                           (found->second.tag == TypeTag::ref || found->second.tag == TypeTag::mut);
    if (reference && !allowed) {
        od::Candidates site;
        site.push_back(od::make_candidate("AZ-E0606", type.span));
        report_site(std::move(site), sink);
        return;
    }
    for (const ast::TypeExpr& arg : type.args) {
        placement(ctx, arg, false, sink);
    }
}

// The type written before `.` in `List<T>.empty()` or `Option<T>.None`.
void expr_placement(const od::Context& ctx, const ast::Expr& expr, DiagnosticSink& sink) {
    if (const auto* call = std::get_if<ast::StaticCallExpr>(&expr.node)) {
        placement(ctx, call->type, false, sink);
    } else if (const auto* variant = std::get_if<ast::VariantExpr>(&expr.node)) {
        if (variant->enum_type) {
            placement(ctx, *variant->enum_type, false, sink);
        }
    }
}

void body_placement(const od::Context& ctx, const od::StmtList& stmts, DiagnosticSink& sink) {
    const od::ExprFn on_expr = [&](const ast::Expr& expr) { expr_placement(ctx, expr, sink); };
    const od::StmtFn on_stmt = [&](const ast::Stmt& stmt) {
        if (const auto* binding = std::get_if<ast::LetStmt>(&stmt.node)) {
            if (binding->type) {
                placement(ctx, *binding->type, true, sink);
            }
        } else if (const auto* each = std::get_if<ast::ForStmt>(&stmt.node)) {
            placement(ctx, each->type, true, sink);
        }
    };
    for (const ast::StmtPtr& stmt : stmts) {
        if (stmt) {
            od::visit_stmt(*stmt, on_stmt, on_expr);
        }
    }
}

void callable_placement(const od::Context& ctx, const std::vector<ast::Param>* params,
                        const ast::TypeExpr& result, const ast::Clauses& clauses,
                        const ast::Block& body, DiagnosticSink& sink) {
    if (params != nullptr) {
        for (const ast::Param& param : *params) {
            placement(ctx, param.type, true, sink);
        }
    }
    placement(ctx, result, false, sink);
    const od::ExprFn on_expr = [&](const ast::Expr& expr) { expr_placement(ctx, expr, sink); };
    for (const ast::ContractClause& clause : clauses.requires_clauses) {
        if (clause.condition) {
            od::visit_expr(*clause.condition, on_expr);
        }
    }
    for (const ast::ContractClause& clause : clauses.ensures_clauses) {
        if (clause.condition) {
            od::visit_expr(*clause.condition, on_expr);
        }
    }
    body_placement(ctx, body.stmts, sink);
}

void item_placement(const od::Context& ctx, const ast::Item& item, DiagnosticSink& sink) {
    if (const auto* fn = std::get_if<ast::FnDecl>(&item.node)) {
        callable_placement(ctx, &fn->params, fn->return_type, fn->clauses, fn->body, sink);
    } else if (const auto* entry = std::get_if<ast::EntryDecl>(&item.node)) {
        callable_placement(ctx, nullptr, entry->return_type, entry->clauses, entry->body, sink);
    } else if (const auto* structure = std::get_if<ast::StructDecl>(&item.node)) {
        for (const ast::FieldDecl& field : structure->fields) {
            placement(ctx, field.type, false, sink);
        }
    } else if (const auto* enumeration = std::get_if<ast::EnumDecl>(&item.node)) {
        for (const ast::VariantDecl& variant : enumeration->variants) {
            if (variant.payload) {
                placement(ctx, *variant.payload, false, sink);
            }
        }
    } else if (const auto* semantic = std::get_if<ast::TypeDecl>(&item.node)) {
        placement(ctx, semantic->base, false, sink);
    } else if (const auto* test = std::get_if<ast::TestDecl>(&item.node)) {
        for (const ast::TestCase& test_case : test->cases) {
            body_placement(ctx, test_case.body, sink);
        }
    }
}

void check_unit(const od::Context& ctx, od::Unit unit, DiagnosticSink& sink) {
    od::mark_moves(ctx, unit);
    const std::vector<od::UseFacts> facts = od::run_flow(unit, od::none);
    for (const ast::LetStmt* binding : unit.lets) {
        report_site(od::check_let(ctx, *binding), sink);
    }
    for (od::Candidates& site : od::check_uses(ctx, unit, facts)) {
        report_site(std::move(site), sink);
    }
}

}  // namespace

void check_ownership(const SourceFile& source, const ast::File& file,
                     const ResolvedProgram& program, const TypedProgram& typed,
                     DiagnosticSink& sink) {
    const od::Context ctx{source, program, typed};
    for (const ast::Item& item : file.items) {
        item_placement(ctx, item, sink);
        if (const auto* fn = std::get_if<ast::FnDecl>(&item.node)) {
            check_unit(ctx, od::build_callable(ctx, &fn->params, fn->clauses, fn->body), sink);
        } else if (const auto* entry = std::get_if<ast::EntryDecl>(&item.node)) {
            check_unit(ctx, od::build_callable(ctx, nullptr, entry->clauses, entry->body), sink);
        } else if (const auto* test = std::get_if<ast::TestDecl>(&item.node)) {
            for (const ast::TestCase& test_case : test->cases) {
                check_unit(ctx, od::build_case(ctx, test_case), sink);
            }
        }
    }
}

}  // namespace azri
