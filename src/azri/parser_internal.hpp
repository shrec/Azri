#pragma once

// Internal to the parser: the Parser class is split by family over
// parser.cpp (tokens, diagnostics, recovery, file and module line),
// parser_decl.cpp, parser_stmt.cpp, parser_expr.cpp, parser_type.cpp
// (types and patterns) and parser_words.cpp (keywords, names and contextual
// words). Nothing outside these files includes this header.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/source.hpp"
#include "azri/token.hpp"

namespace azri::parser_detail {

// Thrown after exactly one diagnostic was reported (or none, when the same
// end of file was already reported). The enclosing statement, match arm or item
// catches it and resynchronizes, so one malformed construct yields one code.
struct ParseFailure {};

// One binary operator of a §3 chain.
struct ChainOp {
    ast::BinaryOp op = ast::BinaryOp::add;
    Span span{};
};

// §1.2 shapes are decided later (AZ-E0204); the parser only needs to tell a
// TypeName slot from a ValueName slot, which the first byte does.
bool starts_with_capital(std::string_view name);
// parser_words.cpp (§1.3): `entry`, `test`, `case`, `expect` and `semantic`
// are contextual words (is_contextual_word, token.hpp), keywords only in their
// one grammar position. A keyword here is one of the other 25; a name token is
// an IDENT, a reserved word (the lexer already reported it) or a contextual word.
bool is_keyword(TokenKind kind);
bool is_name_token(TokenKind kind);

// Restores a flag when a parse function returns or throws.
class FlagScope {
public:
    FlagScope(bool& flag, bool value) : flag_(flag), saved_(flag) { flag_ = value; }
    ~FlagScope() { flag_ = saved_; }
    FlagScope(const FlagScope&) = delete;
    FlagScope& operator=(const FlagScope&) = delete;

private:
    bool& flag_;
    bool saved_;
};

class Parser {
public:
    Parser(const SourceFile& file, std::span<const Token> tokens, DiagnosticSink& sink);

    ast::File parse_file();

    // ---- parser.cpp: tokens, diagnostics, recovery ----
    const Token& peek(std::size_t ahead = 0) const;
    TokenKind kind(std::size_t ahead = 0) const;
    bool at(TokenKind k) const { return kind() == k; }
    const Token& advance();
    bool accept(TokenKind k);
    Token expect(TokenKind k, std::string_view expected);
    // An IDENT (a reserved word counts: the lexer already reported it) or a
    // contextual word (§1.3). Any other keyword is accepted with AZ-E0006;
    // anything else fails with AZ-E0101.
    // A keyword equal to `follow`, the token the enclosing production needs
    // right after this slot, means the name is missing: it gets AZ-E0006, is
    // not consumed, and the returned name is empty.
    ast::Identifier expect_name(std::string_view expected, std::optional<TokenKind> follow = std::nullopt);
    // `expect_name` for a slot where `result` is forbidden (§1.3): AZ-E0006.
    ast::Identifier expect_decl_name(std::string_view expected);
    // ---- parser_words.cpp: contextual words (§1.3) ----
    bool at_name() const;
    // `pub`, `fn`, `struct`, `enum`, `type`, or `entry`/`test` followed by a name.
    bool at_item_start() const;
    // `expect` starting the expect statement here rather than naming a value.
    bool at_expect_statement() const;
    // `expect_name` for a local (`let`, `for`, binder): `expect` in a test case
    // body is AZ-E0006.
    ast::Identifier expect_local_name(std::string_view expected);
    void expect_line_end();
    std::string_view text(Span span) const;
    std::uint32_t start_offset() const { return peek().span.start; }
    Span span_from(std::uint32_t start) const;
    std::size_t position() const { return pos_; }
    void report(std::string_view code, std::string message, Span span,
                std::optional<Fix> fix = std::nullopt);
    void report_unexpected(const Token& token, std::string_view expected,
                           std::optional<Fix> fix = std::nullopt);
    [[noreturn]] void fail_unexpected(std::string_view expected);
    [[noreturn]] void fail_silently();
    void sync_statement(std::size_t start);
    void sync_item(std::size_t start);
    // Replaces a `>>` token by its second `>` after its first one was consumed.
    void split_shift_right();

    // ---- parser_decl.cpp ----
    void parse_module_line(ast::File& out);
    // `use TypeName NL`; `after_item` is true once an item was seen (AZ-E0101).
    ast::UseDecl parse_use(bool after_item);
    ast::Item parse_item();
    void report_misplaced_holes(const ast::Item& item);
    ast::FnDecl parse_fn();
    ast::EntryDecl parse_entry();
    ast::Param parse_param();
    ast::Clauses parse_clauses();
    ast::EffectsClause parse_effects_clause();
    ast::StructDecl parse_struct();
    ast::EnumDecl parse_enum();
    ast::TypeDecl parse_type_decl();
    ast::TestDecl parse_test();
    ast::TestCase parse_case();

    // ---- parser_stmt.cpp ----
    ast::Block parse_block();
    void parse_stmt_lines(std::vector<ast::StmtPtr>& out, bool case_body);
    ast::StmtPtr parse_stmt();
    ast::StmtPtr parse_let();
    ast::StmtPtr parse_if();
    ast::StmtPtr parse_while();
    ast::StmtPtr parse_for();
    ast::StmtPtr parse_match();
    ast::MatchArm parse_arm();
    ast::StmtPtr parse_arm_statement(std::uint32_t arm_start);
    ast::StmtPtr parse_return();
    ast::StmtPtr parse_expect();
    ast::StmtPtr parse_simple_stmt();
    ast::ExprPtr parse_condition();

    // ---- parser_expr.cpp ----
    ast::ExprPtr parse_value();
    ast::ExprPtr parse_expr();
    ast::ExprPtr parse_chain(ast::ExprPtr first);
    ast::ExprPtr parse_operand();
    ast::ExprPtr parse_place_op();
    ast::ExprPtr parse_try(bool allowed);
    ast::ExprPtr parse_postfix();
    ast::ExprPtr parse_primary();
    ast::ExprPtr parse_type_led(std::uint32_t start);
    ast::ExprPtr parse_value_led(std::uint32_t start);
    ast::ExprPtr parse_struct_literal(ast::Identifier type_name, std::uint32_t start);
    std::vector<ast::Arg> parse_args();
    bool starts_operand_unit(std::size_t ahead) const;
    void report_minus_minus(const Token& token);
    ast::ExprPtr finish_chain(std::vector<ast::ExprPtr> operands, std::vector<ChainOp> ops);

    // ---- parser_type.cpp ----
    ast::TypeExpr parse_type(std::optional<TokenKind> follow = std::nullopt);
    void parse_type_args(ast::TypeExpr& type);
    ast::Pattern parse_pattern();
    std::optional<ast::Pattern> match_strict_pattern(std::size_t arrow);
    // Modules (M1): `Module "." Name` at token `ahead`, where `Module` names a
    // `use` line of this file and `Name` starts with a capital exactly when
    // `capital` is set. take_qualified consumes it as one name, spelled
    // `Module.Name`, whose span covers both parts.
    bool at_qualified(std::size_t ahead, bool capital) const;
    ast::Identifier take_qualified();

    // Context flags (§2 disambiguation rules).
    bool in_case_ = false;            // inside a test case body: AZ-E0110
    bool no_struct_literal_ = false;  // the expr right after if/while/match/for-in
    bool in_contract_ = false;        // inside a requires/ensures expression: `result` is the return value
    // The module names of the `use` lines parsed so far (modules, M1). A file
    // without `use` lines never forms a qualified name.
    std::vector<std::string> modules_;

private:
    const SourceFile& file_;
    std::vector<Token> tokens_;
    std::size_t pos_ = 0;
    std::uint32_t prev_end_ = 0;
    DiagnosticSink& sink_;
    bool eof_reported_ = false;
    // The spans of the statements of the current item that are a bare `hole`;
    // the item's end reports AZ-E0112 for every one but a function body's last.
    std::vector<Span> hole_statements_;
};

}  // namespace azri::parser_detail
