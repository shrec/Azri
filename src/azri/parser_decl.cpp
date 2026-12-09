// Declarations (reference §2): the module line, items and function clauses.

#include <algorithm>
#include <numeric>
#include <utility>

#include "azri/parser.hpp"
#include "azri/parser_internal.hpp"

namespace azri {

// §5.1: the file stem with each `_`-separated part capitalized.
std::string module_name_for_path(std::string_view path) {
    const std::size_t slash = path.find_last_of("/\\");
    std::string_view stem = slash == std::string_view::npos ? path : path.substr(slash + 1);
    const std::size_t dot = stem.rfind('.');
    if (dot != std::string_view::npos && dot > 0) {
        stem = stem.substr(0, dot);
    }
    std::string out;
    bool capitalize = true;
    for (const char c : stem) {
        if (c == '_') {
            capitalize = true;
            continue;
        }
        out += capitalize && c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
        capitalize = false;
    }
    return out;
}

}  // namespace azri

namespace azri::parser_detail {

namespace {

std::string expected_module_name(std::string_view path) { return module_name_for_path(path); }

// §1.2 TypeName.
bool is_type_name(std::string_view name) {
    if (!starts_with_capital(name)) {
        return false;
    }
    return std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    });
}

// §5.3 clause order: requires, then ensures, then effects.
int clause_rank(TokenKind kind) {
    if (kind == TokenKind::kw_requires) {
        return 0;
    }
    return kind == TokenKind::kw_ensures ? 1 : 2;
}

struct ClauseLine {
    int rank = 0;
    Span line{};
};

// The AZ-E0103 fix: slot i of the written clause lines receives the line that
// belongs there in §2 order; relative order within one kind is kept.
Fix reorder_fix(const std::vector<ClauseLine>& lines, const std::vector<std::string>& texts) {
    std::vector<std::size_t> order(lines.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::stable_sort(order.begin(), order.end(),
                     [&](std::size_t a, std::size_t b) { return lines[a].rank < lines[b].rank; });
    Fix fix;
    fix.title = "reorder the clause lines";
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (texts[order[i]] != texts[i]) {
            fix.edits.push_back(TextEdit{lines[i].line, texts[order[i]]});
        }
    }
    return fix;
}

}  // namespace

void Parser::parse_module_line(ast::File& out) {
    const std::string expected = expected_module_name(file_.path());
    const bool fixable = is_type_name(expected);
    if (!at(TokenKind::kw_module)) {
        const Span where = peek().span;
        std::optional<Fix> fix;
        if (fixable) {
            fix = Fix{"insert `module " + expected + "`",
                      {TextEdit{Span{where.start, where.start}, "module " + expected + "\n\n"}}};
        }
        report("AZ-E0106", "module line missing; expected `module " + expected + "` first", where,
               std::move(fix));
        return;
    }
    const std::size_t start = position();
    const Token keyword = advance();
    try {
        const bool keyword_name = is_keyword(kind()) || (at(TokenKind::identifier) && text(peek().span) == "result");
        ast::Identifier name = expect_decl_name("a module name");
        if (!keyword_name && name.name != expected) {
            std::optional<Fix> fix;
            if (fixable) {
                fix = Fix{"rename the module to `" + expected + "`", {TextEdit{name.span, expected}}};
            }
            report("AZ-E0106",
                   "module name `" + name.name + "` does not match the file stem; expected `" +
                       expected + "`",
                   name.span, std::move(fix));
        }
        out.module_name = std::move(name);
        out.module_span = span_from(keyword.span.start);
        expect_line_end();
    } catch (const ParseFailure&) {
        sync_statement(start);
    }
}

// `use = "use" TypeName NL`: one module name and nothing else. An alias, a path,
// a brace list, a wildcard or a lower-case name is AZ-E0101 at the offending
// token, as is a `use` line after the first item (reference §2).
ast::UseDecl Parser::parse_use(bool after_item) {
    const Token keyword = peek();
    if (after_item) {
        report("AZ-E0101",
               "unexpected `use` after an item; `use TypeName` lines go between the module line "
               "and the first item",
               keyword.span);
        fail_silently();
    }
    advance();
    if (!at(TokenKind::identifier) || !starts_with_capital(text(peek().span))) {
        report_unexpected(peek(), "a module name: a `use` line is `use TypeName`");
        fail_silently();
    }
    const Token name = advance();
    if (!at(TokenKind::newline) && !at(TokenKind::end_of_file)) {
        report_unexpected(peek(),
                          "end of line: a `use` line holds one module name, with no alias, path, "
                          "braces or wildcard");
        fail_silently();
    }
    ast::UseDecl use;
    use.module = ast::Identifier{std::string(text(name.span)), name.span};
    use.span = span_from(keyword.span.start);
    expect_line_end();
    return use;
}

ast::Item Parser::parse_item() {
    const std::uint32_t start = start_offset();
    hole_statements_.clear();
    ast::Item item;
    if (at(TokenKind::kw_pub)) {
        const TokenKind next = kind(1);
        if (next != TokenKind::kw_fn && next != TokenKind::kw_struct &&
            next != TokenKind::kw_enum && next != TokenKind::kw_type) {
            const bool word = next != TokenKind::newline && next != TokenKind::end_of_file;
            report("AZ-E0101",
                   std::string("unexpected `pub`") +
                       (word ? " before `" + std::string(text(peek(1).span)) + "`" : std::string()) +
                       "; `pub` may precede only `fn`, `struct`, `enum` and `type`",
                   peek().span);
            fail_silently();
        }
        item.is_pub = true;
        item.pub_span = advance().span;
    }
    switch (kind()) {
    case TokenKind::kw_fn:
        item.node = parse_fn();
        break;
    case TokenKind::kw_entry:
        item.node = parse_entry();
        break;
    case TokenKind::kw_struct:
        item.node = parse_struct();
        break;
    case TokenKind::kw_enum:
        item.node = parse_enum();
        break;
    case TokenKind::kw_type:
        item.node = parse_type_decl();
        break;
    case TokenKind::kw_test:
        item.node = parse_test();
        break;
    default:
        fail_unexpected("an item (`fn`, `entry`, `struct`, `enum`, `type` or `test`)");
    }
    item.span = span_from(start);
    report_misplaced_holes(item);
    return item;
}

// A bare `hole` statement is legal only as the last statement of a function
// body (§5.2); every other one, in a test case or a nested block included, is
// AZ-E0112.
void Parser::report_misplaced_holes(const ast::Item& item) {
    const std::vector<ast::StmtPtr>* body = nullptr;
    if (const auto* fn = std::get_if<ast::FnDecl>(&item.node)) {
        body = &fn->body.stmts;
    } else if (const auto* entry = std::get_if<ast::EntryDecl>(&item.node)) {
        body = &entry->body.stmts;
    }
    std::optional<Span> allowed;
    if (body != nullptr && !body->empty() && body->back()) {
        allowed = body->back()->span;
    }
    for (const Span span : hole_statements_) {
        if (allowed && span.start == allowed->start && span.end == allowed->end) {
            continue;
        }
        report("AZ-E0112", "`hole` statement that is not the last statement of a function body",
               span);
    }
    hole_statements_.clear();
}

ast::FnDecl Parser::parse_fn() {
    ast::FnDecl decl;
    const std::uint32_t start = advance().span.start;
    decl.name = expect_decl_name("a function name");
    expect(TokenKind::lparen, "`(`");
    if (!at(TokenKind::rparen)) {
        do {
            decl.params.push_back(parse_param());
        } while (accept(TokenKind::comma));
    }
    expect(TokenKind::rparen, "`,` or `)`");
    expect(TokenKind::arrow, "`->`");
    decl.return_type = parse_type();
    decl.header_span = span_from(start);
    expect(TokenKind::newline, "end of line");
    decl.clauses = parse_clauses();
    decl.body = parse_block();
    return decl;
}

ast::EntryDecl Parser::parse_entry() {
    ast::EntryDecl decl;
    const std::uint32_t start = advance().span.start;
    if (at(TokenKind::identifier) && text(peek().span) == "result") {
        report("AZ-E0006", "`result` names only locals and fields", peek().span);
        fail_silently();
    }
    if (!at(TokenKind::identifier) || text(peek().span) != "main") {
        fail_unexpected("`main`");
    }
    decl.name = expect_name("`main`");
    expect(TokenKind::lparen, "`(`");
    expect(TokenKind::rparen, "`)`");
    expect(TokenKind::arrow, "`->`");
    if (!at(TokenKind::identifier) || text(peek().span) != "ExitCode") {
        fail_unexpected("`ExitCode`");
    }
    decl.return_type.name = expect_name("`ExitCode`");
    decl.return_type.span = decl.return_type.name.span;
    decl.header_span = span_from(start);
    expect(TokenKind::newline, "end of line");
    decl.clauses = parse_clauses();
    decl.body = parse_block();
    return decl;
}

ast::Param Parser::parse_param() {
    ast::Param param;
    const std::uint32_t start = start_offset();
    param.name = expect_decl_name("a parameter name");
    expect(TokenKind::colon, "`:`");
    param.type = parse_type();
    param.span = span_from(start);
    return param;
}

// `clauses = { "requires" ":" expr NL } { "ensures" ":" expr NL } "effects" ":" effects NL`.
// Any order is parsed; a wrong order is AZ-E0103 with a fix, a missing effects
// clause is left to the type checker (AZ-E0102, ast.hpp).
ast::Clauses Parser::parse_clauses() {
    ast::Clauses out;
    std::vector<ClauseLine> lines;
    std::vector<std::string> texts;
    while (at(TokenKind::kw_requires) || at(TokenKind::kw_ensures) || at(TokenKind::kw_effects)) {
        const std::size_t start = position();
        const Token keyword = advance();
        try {
            expect(TokenKind::colon, "`:`");
            const bool duplicate = keyword.kind == TokenKind::kw_effects && out.effects.has_value();
            if (keyword.kind == TokenKind::kw_effects) {
                ast::EffectsClause clause = parse_effects_clause();
                clause.span = span_from(keyword.span.start);
                clause.line_span = Span{keyword.span.start, start_offset()};
                if (duplicate) {
                    report_unexpected(keyword, "`{`");
                } else {
                    out.effects = std::move(clause);
                }
            } else {
                ast::ContractClause clause;
                {
                    const FlagScope contract(in_contract_, true);
                    clause.condition = parse_expr();
                }
                clause.span = span_from(keyword.span.start);
                clause.line_span = Span{keyword.span.start, start_offset()};
                auto& target = keyword.kind == TokenKind::kw_requires ? out.requires_clauses
                                                                      : out.ensures_clauses;
                target.push_back(std::move(clause));
            }
            if (!duplicate) {
                const Span line{keyword.span.start, start_offset()};
                lines.push_back(ClauseLine{clause_rank(keyword.kind), line});
                texts.emplace_back(text(line));
            }
            expect(TokenKind::newline, "end of line");
        } catch (const ParseFailure&) {
            sync_statement(start);
        }
    }
    const bool ordered = std::is_sorted(lines.begin(), lines.end(), [](const ClauseLine& a, const ClauseLine& b) {
        return a.rank < b.rank;
    });
    if (!ordered) {
        report("AZ-E0103",
               "contract or effects clauses out of order; expected `requires:`, then `ensures:`, "
               "then `effects:`",
               Span{lines.front().line.start, lines.back().line.end}, reorder_fix(lines, texts));
    }
    return out;
}

// `effects = "none" | effect { "," effect }`; names are checked by the type
// checker (AZ-E0503), so any dotted name is recorded as written.
ast::EffectsClause Parser::parse_effects_clause() {
    ast::EffectsClause clause;
    do {
        const std::uint32_t start = start_offset();
        std::string name = expect_name("an effect").name;
        while (accept(TokenKind::dot)) {
            name += '.';
            name += expect_name("an effect name").name;
        }
        clause.effects.push_back(ast::EffectRef{std::move(name), span_from(start)});
    } while (accept(TokenKind::comma));
    return clause;
}

ast::StructDecl Parser::parse_struct() {
    ast::StructDecl decl;
    advance();
    decl.name = expect_decl_name("a struct name");
    expect(TokenKind::lbrace, "`{`");
    if (!at(TokenKind::rbrace)) {
        do {
            ast::FieldDecl field;
            const std::uint32_t start = start_offset();
            field.name = expect_name("a field name");
            expect(TokenKind::colon, "`:`");
            field.type = parse_type();
            field.span = span_from(start);
            decl.fields.push_back(std::move(field));
        } while (accept(TokenKind::comma));
    }
    expect(TokenKind::rbrace, "`,` or `}`");
    return decl;
}

ast::EnumDecl Parser::parse_enum() {
    ast::EnumDecl decl;
    advance();
    decl.name = expect_decl_name("an enum name");
    expect(TokenKind::lbrace, "`{`");
    do {
        ast::VariantDecl variant;
        const std::uint32_t start = start_offset();
        variant.name = expect_decl_name("a variant name");
        if (accept(TokenKind::lparen)) {
            variant.payload = parse_type();
            expect(TokenKind::rparen, "`)`");
        }
        variant.span = span_from(start);
        decl.variants.push_back(std::move(variant));
    } while (accept(TokenKind::comma));
    expect(TokenKind::rbrace, "`,` or `}`");
    return decl;
}

ast::TypeDecl Parser::parse_type_decl() {
    ast::TypeDecl decl;
    advance();
    decl.name = expect_decl_name("a type name");
    expect(TokenKind::assign, "`=`");
    expect(TokenKind::kw_semantic, "`semantic`");
    decl.base = parse_type();
    return decl;
}

ast::TestDecl Parser::parse_test() {
    ast::TestDecl decl;
    advance();
    decl.target = expect_decl_name("a function name");
    expect(TokenKind::lbrace, "`{`");
    expect(TokenKind::newline, "end of line");
    while (true) {
        if (accept(TokenKind::newline)) {
            continue;
        }
        if (accept(TokenKind::rbrace)) {
            break;
        }
        if (!at(TokenKind::kw_case)) {
            fail_unexpected("`case` or `}`");
        }
        decl.cases.push_back(parse_case());
    }
    return decl;
}

// `case = "case" STRING ":" NL stmt NL { stmt NL }`; the body ends at the next
// `case` or at the `}` of the test.
ast::TestCase Parser::parse_case() {
    ast::TestCase test_case;
    const Token keyword = advance();
    test_case.label = expect(TokenKind::string_literal, "a string label").span;
    expect(TokenKind::colon, "`:`");
    expect(TokenKind::newline, "end of line");
    const std::size_t body_start = position();
    {
        const FlagScope scope(in_case_, true);
        parse_stmt_lines(test_case.body, true);
    }
    if (test_case.body.empty() && position() == body_start && !at(TokenKind::end_of_file)) {
        report_unexpected(peek(), "a statement");
    }
    test_case.span = span_from(keyword.span.start);
    return test_case;
}

}  // namespace azri::parser_detail
