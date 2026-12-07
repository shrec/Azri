// Statements and blocks (reference §2).

#include <utility>

#include "azri/parser_internal.hpp"

namespace azri::parser_detail {

namespace {

template <typename Node>
ast::StmtPtr make_stmt(Span span, Node node) {
    auto stmt = std::make_unique<ast::Stmt>();
    stmt->span = span;
    stmt->node = std::move(node);
    return stmt;
}

}  // namespace

// `block = "{" NL { stmt NL } "}"`.
ast::Block Parser::parse_block() {
    ast::Block block;
    const std::uint32_t start = expect(TokenKind::lbrace, "`{`").span.start;
    expect(TokenKind::newline, "end of line");
    parse_stmt_lines(block.stmts, false);
    expect(TokenKind::rbrace, "`}`");
    block.span = span_from(start);
    return block;
}

// `{ stmt NL }` up to the closing `}` (or, in a case body, the next `case`).
// A statement that fails is skipped to its line end; the next one is parsed.
void Parser::parse_stmt_lines(std::vector<ast::StmtPtr>& out, bool case_body) {
    while (true) {
        if (accept(TokenKind::newline)) {
            continue;
        }
        if (at(TokenKind::rbrace) || at(TokenKind::end_of_file) ||
            (case_body && at(TokenKind::kw_case))) {
            return;
        }
        const std::size_t start = position();
        try {
            ast::StmtPtr stmt = parse_stmt();
            expect_line_end();
            out.push_back(std::move(stmt));
        } catch (const ParseFailure&) {
            sync_statement(start);
        }
    }
}

ast::StmtPtr Parser::parse_stmt() {
    switch (kind()) {
    case TokenKind::kw_let:
        return parse_let();
    case TokenKind::kw_if:
        return parse_if();
    case TokenKind::kw_while:
        return parse_while();
    case TokenKind::kw_for:
        return parse_for();
    case TokenKind::kw_match:
        return parse_match();
    case TokenKind::kw_return:
        return parse_return();
    case TokenKind::kw_expect:
        return parse_expect();
    default:
        return parse_simple_stmt();
    }
}

// `"let" [ "mut" ] ( ValueName | "_" ) ":" type "=" value`; a missing type is
// recorded for the type checker (AZ-E0104).
ast::StmtPtr Parser::parse_let() {
    ast::LetStmt let;
    const std::uint32_t start = advance().span.start;
    if (at(TokenKind::kw_mut)) {
        let.is_mut = true;
        let.mut_span = advance().span;
    }
    if (at(TokenKind::underscore)) {
        let.name_span = advance().span;
    } else {
        ast::Identifier name = expect_name("a variable name or `_`");
        let.name_span = name.span;
        let.name = std::move(name);
    }
    if (accept(TokenKind::colon)) {
        let.type = parse_type();
    } else if (!at(TokenKind::assign)) {
        fail_unexpected("`:`");
    }
    expect(TokenKind::assign, "`=`");
    let.value = parse_value();
    return make_stmt(span_from(start), std::move(let));
}

ast::ExprPtr Parser::parse_condition() {
    const FlagScope scope(no_struct_literal_, true);
    return parse_expr();
}

// `"if" expr block [ "else" ( if_stmt | block ) ]`.
ast::StmtPtr Parser::parse_if() {
    ast::IfStmt stmt;
    const std::uint32_t start = advance().span.start;
    stmt.condition = parse_condition();
    stmt.then_block = parse_block();
    if (accept(TokenKind::kw_else)) {
        if (at(TokenKind::kw_if)) {
            stmt.else_if = parse_if();
        } else {
            stmt.else_block = parse_block();
        }
    }
    return make_stmt(span_from(start), std::move(stmt));
}

ast::StmtPtr Parser::parse_while() {
    ast::WhileStmt stmt;
    const std::uint32_t start = advance().span.start;
    stmt.condition = parse_condition();
    stmt.body = parse_block();
    return make_stmt(span_from(start), std::move(stmt));
}

// `"for" ValueName ":" type "in" place block`. A non-place collection is
// AZ-E0101 (reference §7.4, AZ-E0321 row).
ast::StmtPtr Parser::parse_for() {
    ast::ForStmt stmt;
    const std::uint32_t start = advance().span.start;
    stmt.variable = expect_name("a loop variable name");
    expect(TokenKind::colon, "`:`");
    stmt.type = parse_type(TokenKind::kw_in);
    expect(TokenKind::kw_in, "`in`");
    {
        const FlagScope scope(no_struct_literal_, true);
        stmt.collection = parse_postfix();
    }
    if (!ast::is_place(*stmt.collection)) {
        report("AZ-E0101", "unexpected expression after `in`; expected a place",
               stmt.collection->span);
    }
    stmt.body = parse_block();
    return make_stmt(span_from(start), std::move(stmt));
}

// `"match" expr "{" NL arm NL { arm NL } "}"`.
ast::StmtPtr Parser::parse_match() {
    ast::MatchStmt stmt;
    const std::uint32_t start = advance().span.start;
    stmt.scrutinee = parse_condition();
    expect(TokenKind::lbrace, "`{`");
    expect(TokenKind::newline, "end of line");
    bool attempted = false;
    while (true) {
        if (accept(TokenKind::newline)) {
            continue;
        }
        if (at(TokenKind::rbrace) || at(TokenKind::end_of_file)) {
            break;
        }
        attempted = true;
        const std::size_t arm_start = position();
        try {
            ast::MatchArm arm = parse_arm();
            expect_line_end();
            stmt.arms.push_back(std::move(arm));
        } catch (const ParseFailure&) {
            sync_statement(arm_start);
        }
    }
    if (!attempted && at(TokenKind::rbrace)) {
        report_unexpected(peek(), "a match arm");
    }
    expect(TokenKind::rbrace, "`}`");
    return make_stmt(span_from(start), std::move(stmt));
}

// `arm = pattern "=>" ( block | return_stmt | assign_stmt | expr_stmt )`.
ast::MatchArm Parser::parse_arm() {
    ast::MatchArm arm;
    const std::uint32_t start = start_offset();
    arm.pattern = parse_pattern();
    expect(TokenKind::fat_arrow, "`=>`");
    if (at(TokenKind::lbrace)) {
        arm.body = parse_block();
    } else if (at(TokenKind::kw_return)) {
        arm.body = parse_return();
    } else {
        arm.body = parse_simple_stmt();
    }
    arm.span = span_from(start);
    return arm;
}

// `"return" [ value ]`; inside a test case it is AZ-E0110.
ast::StmtPtr Parser::parse_return() {
    ast::ReturnStmt stmt;
    const std::uint32_t start = advance().span.start;
    if (!at(TokenKind::newline) && !at(TokenKind::end_of_file) && !at(TokenKind::rbrace)) {
        stmt.value = parse_value();
    }
    const Span span = span_from(start);
    if (in_case_) {
        report("AZ-E0110", "`return` inside a test case", span);
    }
    return make_stmt(span, std::move(stmt));
}

// `"expect" expr`; outside a test case it is AZ-E0110.
ast::StmtPtr Parser::parse_expect() {
    ast::ExpectStmt stmt;
    const std::uint32_t start = advance().span.start;
    stmt.condition = parse_expr();
    const Span span = span_from(start);
    if (!in_case_) {
        report("AZ-E0110", "`expect` outside a test case", span);
    }
    return make_stmt(span, std::move(stmt));
}

// `assign_stmt = place "=" value` or `expr_stmt = value`.
ast::StmtPtr Parser::parse_simple_stmt() {
    const std::uint32_t start = start_offset();
    ast::ExprPtr value = parse_value();
    if (!at(TokenKind::assign)) {
        return make_stmt(span_from(start), ast::ExprStmt{std::move(value)});
    }
    if (!ast::is_place(*value)) {
        report("AZ-E0101", "unexpected expression before `=`; expected a place", value->span);
    }
    advance();
    ast::AssignStmt stmt;
    stmt.target = std::move(value);
    stmt.value = parse_value();
    return make_stmt(span_from(start), std::move(stmt));
}

}  // namespace azri::parser_detail
