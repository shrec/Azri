#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "azri/typecheck_internal.hpp"

// Statements (reference §5.2): typed `let`, assignment, Bool conditions, the
// read-only `for` collection, `match` over enums, Option and Result, `return`,
// `try`, discarded values, return paths (AZ-E0312) and unreachable statements
// (AZ-E0313).

namespace azri::typecheck_detail {
namespace {

std::size_t nested_count(const ast::Stmt& stmt) {
    if (const auto* node = std::get_if<ast::IfStmt>(&stmt.node)) {
        std::size_t count = count_stmts(node->then_block.stmts);
        if (node->else_if) {
            count += nested_count(*node->else_if);
        }
        if (node->else_block) {
            count += count_stmts(node->else_block->stmts);
        }
        return count;
    }
    if (const auto* node = std::get_if<ast::WhileStmt>(&stmt.node)) {
        return count_stmts(node->body.stmts);
    }
    if (const auto* node = std::get_if<ast::ForStmt>(&stmt.node)) {
        return count_stmts(node->body.stmts);
    }
    if (const auto* node = std::get_if<ast::MatchStmt>(&stmt.node)) {
        std::size_t count = 0;
        for (const ast::MatchArm& arm : node->arms) {
            if (const auto* block = std::get_if<ast::Block>(&arm.body)) {
                count += count_stmts(block->stmts);
            }
        }
        return count;
    }
    return 0;
}

bool nested_expect(const ast::Stmt& stmt) {
    if (std::holds_alternative<ast::ExpectStmt>(stmt.node)) {
        return true;
    }
    if (const auto* node = std::get_if<ast::IfStmt>(&stmt.node)) {
        return contains_expect(node->then_block.stmts) ||
               (node->else_if && nested_expect(*node->else_if)) ||
               (node->else_block && contains_expect(node->else_block->stmts));
    }
    if (const auto* node = std::get_if<ast::WhileStmt>(&stmt.node)) {
        return contains_expect(node->body.stmts);
    }
    if (const auto* node = std::get_if<ast::ForStmt>(&stmt.node)) {
        return contains_expect(node->body.stmts);
    }
    if (const auto* node = std::get_if<ast::MatchStmt>(&stmt.node)) {
        for (const ast::MatchArm& arm : node->arms) {
            if (const auto* block = std::get_if<ast::Block>(&arm.body)) {
                if (contains_expect(block->stmts)) {
                    return true;
                }
            } else if (const auto* single = std::get_if<ast::StmtPtr>(&arm.body)) {
                if (*single && nested_expect(**single)) {
                    return true;
                }
            }
        }
    }
    return false;
}

}  // namespace

std::size_t count_stmts(const std::vector<ast::StmtPtr>& stmts) {
    std::size_t count = 0;
    for (const ast::StmtPtr& stmt : stmts) {
        if (stmt) {
            count += 1 + nested_count(*stmt);
        }
    }
    return count;
}

bool contains_expect(const std::vector<ast::StmtPtr>& stmts) {
    for (const ast::StmtPtr& stmt : stmts) {
        if (stmt && nested_expect(*stmt)) {
            return true;
        }
    }
    return false;
}

std::vector<std::pair<std::string, std::optional<Type>>> match_variants(const TypedProgram& typed,
                                                                        const Type& type) {
    std::vector<std::pair<std::string, std::optional<Type>>> out;
    if (type.tag == TypeTag::option && type.args.size() == 1) {
        out.emplace_back("Some", type.args.front());
        out.emplace_back("None", std::nullopt);
    } else if (type.tag == TypeTag::result && type.args.size() == 2) {
        out.emplace_back("Ok", type.args.front());
        out.emplace_back("Error", type.args.back());
    } else if (type.tag == TypeTag::exit_code || type.tag == TypeTag::io_error) {
        for (const std::string& name : detail::builtin_variant_names(type.name)) {
            out.emplace_back(type.name + "." + name, std::nullopt);
        }
    } else if (type.tag == TypeTag::enumeration && type.item != nullptr) {
        const auto* decl = std::get_if<ast::EnumDecl>(&type.item->node);
        const auto members = typed.members.find(type.item);
        if (decl == nullptr) {
            return out;
        }
        for (std::size_t i = 0; i < decl->variants.size(); ++i) {
            std::optional<Type> payload;
            if (decl->variants[i].payload) {
                payload = Type{};
                if (members != typed.members.end() && i < members->second.size() &&
                    members->second[i]) {
                    payload = members->second[i];
                }
            }
            out.emplace_back(type.name + "." + decl->variants[i].name.name, std::move(payload));
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// Statement lists.

void Checker::block(const ast::Block& b) { stmt_list(b.stmts); }

// AZ-E0313: the statements after the first returning one; the fix deletes
// them all.
void Checker::stmt_list(const std::vector<ast::StmtPtr>& stmts) {
    std::size_t returning = stmts.size();
    for (std::size_t i = 0; i < stmts.size(); ++i) {
        if (!stmts[i]) {
            continue;
        }
        stmt(*stmts[i]);
        if (returning == stmts.size() && returns(*stmts[i])) {
            returning = i;
        }
    }
    if (returning + 1 >= stmts.size() || !stmts[returning + 1] || !stmts.back()) {
        return;
    }
    const Span unreachable{stmts[returning + 1]->span.start, stmts.back()->span.end};
    report("AZ-E0313", "unreachable statement", unreachable,
           Fix{"delete the unreachable statements",
               {TextEdit{Span{stmts[returning]->span.end, stmts.back()->span.end}, ""}}});
}

void Checker::stmt(const ast::Stmt& s) {
    std::visit([this, &s](const auto& n) { stmt_node(n, s); }, s.node);
}

void Checker::set_local(const void* declaring, const Type& type) {
    const auto found = program_.declared_locals.find(declaring);
    if (found != program_.declared_locals.end() && found->second < out_.local_types.size()) {
        out_.local_types[found->second] = type;
    }
}

namespace {

// C2: an INT literal, optionally negated, and nothing else (`0`, `-1`; not `(0)`, `-(1)`, `1 + 2`).
bool is_bare_int(const ast::ExprPtr& value) {
    if (!value) {
        return false;
    }
    const ast::Expr* inner = value.get();
    if (const auto* unary = std::get_if<ast::UnaryExpr>(&inner->node)) {
        if (unary->op != ast::UnaryOp::negate || !unary->operand) {
            return false;
        }
        inner = unary->operand.get();
    }
    return std::holds_alternative<ast::IntLiteral>(inner->node);
}

}  // namespace

// §5.2: every `let` states its type (AZ-E0104, fix: the computed type). Under
// `infer` (C2) a `let` without a type takes its initializer's type when that is
// known without an expected type (exactly the cases whose AZ-E0104 has a fix) and
// a bare INT literal is `Int64`; any other stays AZ-E0104 without a fix.
void Checker::stmt_node(const ast::LetStmt& n, const ast::Stmt&) {
    Type type;
    if (n.type) {
        type = resolve_type(*n.type);
        check_value(n.value, type);
    } else if (options_.infer && is_bare_int(n.value)) {
        type = make_type(TypeTag::int64);
        check_value(n.value, type);
    } else {
        // A bare `hole` has no expected type here either: AZ-E0306 next to AZ-E0104
        // (not under `infer`, where it stays AZ-E0104 alone like the other constructors).
        const bool bare_hole = !options_.infer && n.value &&
                               std::holds_alternative<ast::HoleExpr>(n.value->node);
        type = expr_ptr(n.value, bare_hole ? nullptr : &error_);
        if (options_.infer && !is_error(type)) {
            set_local(&n, type);
            return;
        }
        std::optional<Fix> fix;
        if (!is_error(type)) {
            fix = insertion_fix("insert `: " + type_text(type) + "`",
                                {{n.name_span.end, ": " + type_text(type)}});
        }
        report("AZ-E0104", "`let` without a type", n.name_span, std::move(fix));
    }
    set_local(&n, type);
}

void Checker::stmt_node(const ast::AssignStmt& n, const ast::Stmt&) {
    const Type target = expr_ptr(n.target, nullptr);
    check_value(n.value, target);
}

void Checker::stmt_node(const ast::IfStmt& n, const ast::Stmt&) {
    condition(n.condition);
    block(n.then_block);
    if (n.else_if) {
        stmt(*n.else_if);
    }
    if (n.else_block) {
        block(*n.else_block);
    }
}

void Checker::stmt_node(const ast::WhileStmt& n, const ast::Stmt&) {
    condition(n.condition);
    block(n.body);
}

// §5.6: `for x: Ref<T> in c` with `c` of type `List<T>`, `Ref<List<T>>` or
// `Mut<List<T>>`, or `for key: Ref<K> in d` over a `Dictionary<K, V>` place,
// directly or through `Ref`/`Mut` (C5, AZ-E0321); another loop-variable type is
// AZ-E0301.
void Checker::stmt_node(const ast::ForStmt& n, const ast::Stmt&) {
    const Type collection = expr_ptr(n.collection, nullptr);
    const Type declared = resolve_type(n.type);
    Type element = error_;
    if (!is_error(collection)) {
        const bool handle = (collection.tag == TypeTag::ref || collection.tag == TypeTag::mut) &&
                            collection.args.size() == 1;
        const Type& items = handle ? collection.args.front() : collection;
        if ((items.tag == TypeTag::vector && items.args.size() == 1) ||
            (items.tag == TypeTag::dictionary && items.args.size() == 2)) {
            element = items.args.front();
        } else {
            report("AZ-E0321",
                   "`for` collection is a place whose type is not `List<T>`, "
                   "`Dictionary<K, V>`, or a `Ref` or `Mut` of one: found `" +
                       type_text(collection) + "`",
                   n.collection ? n.collection->span : n.type.span);
        }
    }
    if (!is_error(element) && !is_error(declared)) {
        std::vector<Type> args;
        args.push_back(element);
        const Type expected = make_type(TypeTag::ref, std::move(args));
        if (!identical(expected, declared)) {
            report("AZ-E0301",
                   "type mismatch: expected `" + type_text(expected) + "`, found `" +
                       type_text(declared) + "`",
                   n.type.span);
        }
    }
    set_local(&n, declared);
    block(n.body);
}

// §5.2 match: scrutinee kinds (AZ-E0311), each variant exactly once (AZ-E0309,
// AZ-E0310), binders typed by the payload, `Ref<P>` under `match ref x`.
void Checker::stmt_node(const ast::MatchStmt& n, const ast::Stmt& s) {
    const auto* place = n.scrutinee ? std::get_if<ast::PlaceOpExpr>(&n.scrutinee->node) : nullptr;
    const bool by_ref = place != nullptr && place->kind == ast::PlaceOpKind::ref;
    Type scrutinee = expr_ptr(n.scrutinee, nullptr);
    if (by_ref && scrutinee.tag == TypeTag::ref && scrutinee.args.size() == 1) {
        const Type inner = scrutinee.args.front();
        scrutinee = inner;
    }
    std::vector<std::pair<std::string, std::optional<Type>>> variants;
    if (!is_error(scrutinee)) {
        variants = match_variants(out_, scrutinee);
        if (variants.empty()) {
            std::string message =
                "invalid pattern or scrutinee type: cannot match on `" + type_text(scrutinee) + "`";
            std::optional<Fix> fix;
            // A `Ref`/`Mut` of an enum, `Option` or `Result` is matched as `match ref r`.
            const bool named =
                n.scrutinee && std::holds_alternative<ast::NameExpr>(n.scrutinee->node);
            const bool handle = named &&
                                (scrutinee.tag == TypeTag::ref || scrutinee.tag == TypeTag::mut) &&
                                scrutinee.args.size() == 1 &&
                                !match_variants(out_, scrutinee.args.front()).empty();
            if (handle) {
                const std::uint32_t at = n.scrutinee->span.start;
                message += "; write `match ref " + text_of(n.scrutinee->span) + "`";
                fix = Fix{"insert `ref `", {TextEdit{Span{at, at}, "ref "}}};
            }
            report("AZ-E0311", message, n.scrutinee ? n.scrutinee->span : s.span, std::move(fix));
        }
    }
    const bool valid = !variants.empty();
    MatchInfo info;
    info.scrutinee = valid ? scrutinee : error_;
    info.by_ref = by_ref;
    out_.matches[&n] = info;
    std::vector<Span> seen(variants.size(), Span{0, 0});
    const ast::MatchArm* previous = nullptr;
    for (const ast::MatchArm& arm : n.arms) {
        match_arm(arm, info.scrutinee, by_ref, seen, previous);
        previous = &arm;
    }
    std::string missing;
    for (std::size_t i = 0; i < seen.size(); ++i) {
        if (seen[i].end == 0) {
            missing += (missing.empty() ? "" : ", ") + variants[i].first;
        }
    }
    if (!missing.empty()) {
        const std::uint32_t end = n.scrutinee ? n.scrutinee->span.end : s.span.end;
        report("AZ-E0309", "non-exhaustive `match`: missing " + missing, Span{s.span.start, end});
    }
}

void Checker::match_arm(const ast::MatchArm& arm, const Type& scrutinee, bool by_ref,
                        std::vector<Span>& seen, const ast::MatchArm* previous) {
    const ast::Pattern& pattern = arm.pattern;
    const VariantBinding* binding = program_.variant(pattern);
    Type binder = error_;
    if (binding != nullptr && !is_error(scrutinee)) {
        const std::string spelled = binding->enum_name == "Option" || binding->enum_name == "Result"
                                        ? binding->name
                                        : binding->enum_name + "." + binding->name;
        if (binding->enum_name != scrutinee.name || binding->index >= seen.size()) {
            report("AZ-E0311",
                   "invalid pattern or scrutinee type: `" + spelled + "` is not a variant of `" +
                       type_text(scrutinee) + "`",
                   pattern.span);
        } else {
            if (seen[binding->index].end != 0) {
                std::optional<Fix> fix;
                if (previous != nullptr) {
                    fix = Fix{"delete the later arm",
                              {TextEdit{Span{previous->span.end, arm.span.end}, ""}}};
                }
                report("AZ-E0310", "duplicate `match` arm: `" + spelled + "`", pattern.span,
                       std::move(fix), {Note{"first arm here", seen[binding->index]}});
            } else {
                seen[binding->index] = pattern.span;
            }
            if (binding->has_payload != pattern.binder.has_value()) {
                report("AZ-E0311",
                       binding->has_payload
                           ? "invalid pattern or scrutinee type: `" + spelled +
                                 "` carries a payload; bind it as `" + spelled + "(name)` or `" +
                                 spelled + "(_)`"
                           : "invalid pattern or scrutinee type: `" + spelled +
                                 "` carries no payload",
                       pattern.span);
            } else if (pattern.binder) {
                const auto variants = match_variants(out_, scrutinee);
                if (variants[binding->index].second && !is_error(*variants[binding->index].second)) {
                    binder = *variants[binding->index].second;
                    if (by_ref) {
                        std::vector<Type> args;
                        args.push_back(binder);
                        binder = make_type(TypeTag::ref, std::move(args));
                    }
                }
            }
        }
    }
    if (pattern.binder) {
        set_local(&*pattern.binder, binder);
    }
    if (const auto* body = std::get_if<ast::Block>(&arm.body)) {
        block(*body);
    } else if (const auto* single = std::get_if<ast::StmtPtr>(&arm.body)) {
        if (*single) {
            stmt(**single);
        }
    }
}

void Checker::stmt_node(const ast::ReturnStmt& n, const ast::Stmt& s) {
    if (!return_type_) {
        expr_ptr(n.value, &error_);  // inside a test case: the parser's AZ-E0110
        return;
    }
    const Type expected = *return_type_;
    if (!n.value) {
        if (!is_error(expected) && expected.tag != TypeTag::unit) {
            report("AZ-E0301",
                   "type mismatch: expected `" + type_text(expected) + "`, found `Unit`", s.span);
        }
        return;
    }
    check_value(n.value, expected);
}

void Checker::stmt_node(const ast::ExpectStmt& n, const ast::Stmt&) { condition(n.condition); }

// AZ-E0314: an expression statement must be `Unit`; the fix binds the value to
// `_`. A non-copy place would need `move`, so it gets no fix.
void Checker::stmt_node(const ast::ExprStmt& n, const ast::Stmt&) {
    if (!n.expr) {
        return;
    }
    if (std::holds_alternative<ast::HoleExpr>(n.expr->node)) {
        // §5.2: a `hole` statement stands for the rest of the function body, so its
        // expected type is the return type. A misplaced one is the parser's AZ-E0112.
        const Type expected = return_type_ ? *return_type_ : error_;
        expr(*n.expr, &expected);
        return;
    }
    const Type type = expr(*n.expr, nullptr);
    if (is_error(type) || type.tag == TypeTag::unit) {
        return;
    }
    std::optional<Fix> fix;
    if (!ast::is_place(*n.expr) || out_.is_copy(type)) {
        fix = insertion_fix("prefix `let _: " + type_text(type) + " = `",
                            {{n.expr->span.start, "let _: " + type_text(type) + " = "}});
    }
    report("AZ-E0314", "non-`Unit` value discarded: `" + type_text(type) + "`", n.expr->span,
           std::move(fix));
}

// ---------------------------------------------------------------------------
// `try` (§5.2): AZ-E0315 for a different error type, AZ-E0316 for a wrong kind.

Type Checker::node(const ast::TryExpr& n, const ast::Expr& e, const Type*) {
    const Type operand = expr_ptr(n.operand, nullptr);
    if (is_error(operand)) {
        return error_;
    }
    const bool is_result = operand.tag == TypeTag::result && operand.args.size() == 2;
    const bool is_option = operand.tag == TypeTag::option && operand.args.size() == 1;
    const std::string prefix =
        "`try` operand is not a `Result`/`Option`, or the kind differs from the return type: ";
    if (!is_result && !is_option) {
        report("AZ-E0316", prefix + "found `" + type_text(operand) + "`", e.span);
        return error_;
    }
    if (!return_type_) {
        report("AZ-E0316", prefix + "a test case has no return type", e.span);
        return operand.args.front();
    }
    const Type target = *return_type_;
    if (is_error(target)) {
        return operand.args.front();
    }
    if (target.tag != operand.tag) {
        report("AZ-E0316",
               prefix + "`" + type_text(operand) + "` in a function returning `" +
                   type_text(target) + "`",
               e.span);
        return operand.args.front();
    }
    if (is_result && !identical(operand.args.back(), target.args.back())) {
        const Type& from = operand.args.back();
        const Type& to = target.args.back();
        std::optional<Fix> fix;
        const auto* decl = to.tag == TypeTag::enumeration && to.item != nullptr
                               ? std::get_if<ast::EnumDecl>(&to.item->node)
                               : nullptr;
        const auto members = out_.members.find(to.item);
        if (decl != nullptr && members != out_.members.end() && n.operand) {
            std::vector<std::string> matching;
            for (std::size_t i = 0; i < decl->variants.size() && i < members->second.size(); ++i) {
                if (members->second[i] && identical(*members->second[i], from)) {
                    matching.push_back(decl->variants[i].name.name);
                }
            }
            if (matching.size() == 1) {
                const std::string call = ".map_error(c: " + to.name + "." + matching.front() + ")";
                fix = insertion_fix("append `" + call + "`", {{n.operand->span.end, call}});
            }
        }
        report("AZ-E0315",
               "`try` error type differs from the function's error type: `" + type_text(from) +
                   "` is not `" + type_text(to) + "`",
               e.span, std::move(fix));
    }
    return operand.args.front();
}

// ---------------------------------------------------------------------------
// Return paths (§5.2): a statement returns when it is `return` or a `panic`
// call, an `if` with `else` whose every branch returns, or a `match` whose every
// arm returns; `while` and `for` never do.

bool Checker::returns(const ast::Stmt& s) const {
    if (std::holds_alternative<ast::ReturnStmt>(s.node)) {
        return true;
    }
    if (const auto* node = std::get_if<ast::ExprStmt>(&s.node)) {
        // §5.2: a `hole` statement stands for the rest of the body, so it ends control flow.
        if (node->expr && std::holds_alternative<ast::HoleExpr>(node->expr->node)) {
            return true;
        }
        if (!node->expr || !std::holds_alternative<ast::CallExpr>(node->expr->node)) {
            return false;
        }
        const ValueBinding* binding = program_.value(*node->expr);
        return binding != nullptr && binding->kind == ValueKind::builtin_function &&
               binding->name == "panic";
    }
    if (const auto* node = std::get_if<ast::IfStmt>(&s.node)) {
        if (!list_returns(node->then_block.stmts)) {
            return false;
        }
        if (node->else_if) {
            return returns(*node->else_if);
        }
        return node->else_block && list_returns(node->else_block->stmts);
    }
    if (const auto* node = std::get_if<ast::MatchStmt>(&s.node)) {
        if (node->arms.empty()) {
            return false;
        }
        for (const ast::MatchArm& arm : node->arms) {
            if (const auto* body = std::get_if<ast::Block>(&arm.body)) {
                if (!list_returns(body->stmts)) {
                    return false;
                }
            } else if (const auto* single = std::get_if<ast::StmtPtr>(&arm.body)) {
                if (!*single || !returns(**single)) {
                    return false;
                }
            }
        }
        return true;
    }
    return false;
}

bool Checker::list_returns(const std::vector<ast::StmtPtr>& stmts) const {
    for (const ast::StmtPtr& stmt : stmts) {
        if (stmt && returns(*stmt)) {
            return true;
        }
    }
    return false;
}

}  // namespace azri::typecheck_detail
