// Keywords, names and the contextual words (reference §1.3). `entry`, `test`,
// `case`, `expect` and `semantic` are keywords only in their one grammar
// position and ordinary names everywhere else. The lexer keeps their token
// kinds; the helpers here are the parser's one place that decides when such a
// token is a name and when it is the keyword.

#include "azri/parser_internal.hpp"

namespace azri::parser_detail {

bool is_keyword(TokenKind kind) {
    const auto value = static_cast<unsigned>(kind);
    return value >= static_cast<unsigned>(TokenKind::kw_module) &&
           value <= static_cast<unsigned>(TokenKind::kw_false) && !is_contextual_word(kind);
}

bool is_name_token(TokenKind kind) {
    return kind == TokenKind::identifier || kind == TokenKind::reserved_word || is_contextual_word(kind);
}

bool Parser::at_name() const {
    return is_name_token(kind());
}

// Rule 1: `entry` and `test` start an item only when a name follows them, so a
// line such as `entry = 1` or `test.x = 2` is never taken for an item start.
bool Parser::at_item_start() const {
    switch (kind()) {
    case TokenKind::kw_pub:
    case TokenKind::kw_fn:
    case TokenKind::kw_struct:
    case TokenKind::kw_enum:
    case TokenKind::kw_type:
        return true;
    case TokenKind::kw_entry:
    case TokenKind::kw_test:
        return is_name_token(kind(1));
    default:
        return false;
    }
}

// Rule 2: in a test case body a statement that starts with `expect` is the
// expect statement. Elsewhere `expect` followed by a token that continues a
// name (`(`, `.`, `[`, `=`, a binary operator, a line end) is a name, as in
// `expect(x: 1)`; any other follower keeps the statement, so `expect x == 1`
// outside a test case stays AZ-E0110.
bool Parser::at_expect_statement() const {
    if (!at(TokenKind::kw_expect)) {
        return false;
    }
    if (in_case_) {
        return true;
    }
    switch (kind(1)) {
    case TokenKind::lparen:
    case TokenKind::dot:
    case TokenKind::lbracket:
    case TokenKind::assign:
    case TokenKind::newline:
    case TokenKind::end_of_file:
    case TokenKind::rbrace:
    case TokenKind::minus_minus:
    case TokenKind::plus:
    case TokenKind::minus:
    case TokenKind::star:
    case TokenKind::slash:
    case TokenKind::percent:
    case TokenKind::amp:
    case TokenKind::pipe:
    case TokenKind::caret:
    case TokenKind::shl:
    case TokenKind::shr:
    case TokenKind::eq_eq:
    case TokenKind::bang_eq:
    case TokenKind::lt:
    case TokenKind::le:
    case TokenKind::gt:
    case TokenKind::ge:
    case TokenKind::amp_amp:
    case TokenKind::pipe_pipe:
        return false;
    default:
        return true;
    }
}

// Rule 2 for declarations: inside a test case body `expect` stays the keyword
// of the expect statement, so a local (a `let`, a `for` variable or a pattern
// binder) named `expect` there is AZ-E0006. The name is kept, so later stages
// report nothing more.
ast::Identifier Parser::expect_local_name(std::string_view expected) {
    const bool keyword_here = in_case_ && at(TokenKind::kw_expect);
    ast::Identifier name = expect_name(expected);
    if (keyword_here) {
        report("AZ-E0006",
               "`expect` is the keyword of the expect statement in a test case body and cannot be a name",
               name.span);
    }
    return name;
}

}  // namespace azri::parser_detail
