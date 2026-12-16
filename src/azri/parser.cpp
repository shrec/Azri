#include "azri/parser.hpp"

#include <algorithm>
#include <utility>

#include "azri/parser_internal.hpp"

namespace azri::parser_detail {

namespace {

std::string describe(const Token& token, std::string_view spelling) {
    switch (token.kind) {
    case TokenKind::newline:
        return "end of line";
    case TokenKind::end_of_file:
        return "end of file";
    case TokenKind::invalid:
        return "control character";
    default:
        return "`" + std::string(spelling) + "`";
    }
}

bool starts_item(TokenKind kind) {
    return kind == TokenKind::kw_pub || kind == TokenKind::kw_fn || kind == TokenKind::kw_entry ||
           kind == TokenKind::kw_struct || kind == TokenKind::kw_enum || kind == TokenKind::kw_type ||
           kind == TokenKind::kw_test;
}

}  // namespace

bool starts_with_capital(std::string_view name) {
    return !name.empty() && name.front() >= 'A' && name.front() <= 'Z';
}

bool is_keyword(TokenKind kind) {
    const auto value = static_cast<unsigned>(kind);
    return value >= static_cast<unsigned>(TokenKind::kw_module) &&
           value <= static_cast<unsigned>(TokenKind::kw_false);
}

Parser::Parser(const SourceFile& file, std::span<const Token> tokens, DiagnosticSink& sink)
    : file_(file), tokens_(tokens.begin(), tokens.end()), sink_(sink) {
    const auto end = static_cast<std::uint32_t>(file.text().size());
    if (tokens_.empty() || tokens_.back().kind != TokenKind::end_of_file) {
        tokens_.push_back(Token{TokenKind::end_of_file, Span{end, end}});
    }
}

const Token& Parser::peek(std::size_t ahead) const {
    const std::size_t index = pos_ + ahead;
    return index < tokens_.size() ? tokens_[index] : tokens_.back();
}

TokenKind Parser::kind(std::size_t ahead) const {
    return peek(ahead).kind;
}

const Token& Parser::advance() {
    const Token& token = peek();
    if (token.kind != TokenKind::end_of_file) {
        ++pos_;
        prev_end_ = token.span.end;
    }
    return token;
}

bool Parser::accept(TokenKind k) {
    if (!at(k)) {
        return false;
    }
    advance();
    return true;
}

Token Parser::expect(TokenKind k, std::string_view expected) {
    if (!at(k)) {
        fail_unexpected(expected);
    }
    return advance();
}

bool Parser::at_name() const {
    return at(TokenKind::identifier) || at(TokenKind::reserved_word);
}

ast::Identifier Parser::expect_name(std::string_view expected, std::optional<TokenKind> follow) {
    const Token token = peek();
    if (is_keyword(token.kind)) {
        // DIAG-1: the message names the word and its kind.
        report("AZ-E0006", "`" + std::string(text(token.span)) + "` is a keyword and cannot be a name",
               token.span);
        // `for x: in in xs`: two follow keywords in a row mean the first is the misused name.
        if (follow == token.kind && peek(1).kind != token.kind) {
            // The name is missing; the keyword is left for the enclosing production.
            return ast::Identifier{std::string(), Span{token.span.start, token.span.start}};
        }
    } else if (!at_name()) {
        fail_unexpected(expected);
    }
    advance();
    return ast::Identifier{std::string(text(token.span)), token.span};
}

// §1.3: `result` names only locals and fields, so a declaration slot that
// clauses can read (module, function, parameter, type, variant, test target)
// reports AZ-E0006 and keeps the name, which leaves later stages one code.
ast::Identifier Parser::expect_decl_name(std::string_view expected) {
    ast::Identifier name = expect_name(expected);
    if (name.name == "result") {
        report("AZ-E0006", "`result` names only locals and fields", name.span);
    }
    return name;
}

void Parser::expect_line_end() {
    if (at(TokenKind::end_of_file)) {
        return;
    }
    expect(TokenKind::newline, "end of line");
}

std::string_view Parser::text(Span span) const {
    return file_.slice(span);
}

Span Parser::span_from(std::uint32_t start) const {
    return Span{start, std::max(start, prev_end_)};
}

void Parser::report(std::string_view code, std::string message, Span span, std::optional<Fix> fix) {
    Diagnostic diagnostic;
    diagnostic.code = std::string(code);
    diagnostic.severity = Severity::error;
    diagnostic.message = std::move(message);
    diagnostic.span = span;
    diagnostic.fix = std::move(fix);
    sink_.report(std::move(diagnostic));
}

void Parser::report_unexpected(const Token& token, std::string_view expected, std::optional<Fix> fix) {
    if (token.kind == TokenKind::end_of_file) {
        eof_reported_ = true;
    }
    report("AZ-E0101",
           "unexpected " + describe(token, text(token.span)) + "; expected " + std::string(expected),
           token.span, std::move(fix));
}

void Parser::fail_unexpected(std::string_view expected) {
    const Token& token = peek();
    if (token.kind != TokenKind::end_of_file || !eof_reported_) {
        report_unexpected(token, expected);
    }
    throw ParseFailure{};
}

void Parser::fail_silently() {
    throw ParseFailure{};
}

// Resumes after the statement that started at token `start` and failed at the
// current token: at its line end outside braces opened since `start`, or before
// a `}` that closes the enclosing block.
void Parser::sync_statement(std::size_t start) {
    const std::size_t failed_at = pos_;
    pos_ = start;
    std::size_t depth = 0;
    while (!at(TokenKind::end_of_file)) {
        const TokenKind k = kind();
        if (k == TokenKind::lbrace) {
            ++depth;
        } else if (k == TokenKind::rbrace) {
            if (depth == 0 && pos_ >= failed_at) {
                return;
            }
            depth = depth == 0 ? 0 : depth - 1;
        } else if (k == TokenKind::newline && depth == 0 && pos_ >= failed_at) {
            advance();
            return;
        }
        advance();
    }
}

// Resumes at the next line that starts an item outside braces.
void Parser::sync_item(std::size_t start) {
    const std::size_t failed_at = pos_;
    pos_ = start;
    std::size_t depth = 0;
    while (!at(TokenKind::end_of_file)) {
        const TokenKind k = kind();
        if (k == TokenKind::newline && depth == 0 && pos_ >= failed_at) {
            advance();
            // A `use` line starts a new line of the file too: it is parsed, not skipped.
            if (starts_item(kind()) || at(TokenKind::kw_use)) {
                return;
            }
            continue;
        }
        if (k == TokenKind::lbrace) {
            ++depth;
        } else if (k == TokenKind::rbrace && depth > 0) {
            --depth;
        }
        advance();
    }
}

void Parser::split_shift_right() {
    Token& token = tokens_[pos_];
    token.kind = TokenKind::gt;
    token.span.start += 1;
    prev_end_ = token.span.start;
}

ast::File Parser::parse_file() {
    ast::File out;
    while (accept(TokenKind::newline)) {
    }
    parse_module_line(out);
    bool item_seen = false;
    while (!at(TokenKind::end_of_file)) {
        if (accept(TokenKind::newline)) {
            continue;
        }
        const std::size_t start = pos_;
        if (at(TokenKind::kw_use)) {
            // A failed `use` line is skipped to its line end: the next line is parsed on.
            try {
                out.uses.push_back(parse_use(item_seen));
                modules_.push_back(out.uses.back().module.name);
            } catch (const ParseFailure&) {
                sync_statement(start);
            }
            continue;
        }
        try {
            ast::Item item = parse_item();
            // Only a parsed item closes the `use` block: a garbage line is not one.
            item_seen = true;
            expect_line_end();
            out.items.push_back(std::move(item));
        } catch (const ParseFailure&) {
            sync_item(start);
        }
    }
    out.span = Span{0, static_cast<std::uint32_t>(file_.text().size())};
    return out;
}

}  // namespace azri::parser_detail

namespace azri {

ast::File parse(const SourceFile& file, std::span<const Token> tokens, DiagnosticSink& sink) {
    parser_detail::Parser parser(file, tokens, sink);
    return parser.parse_file();
}

}  // namespace azri
