// Type expressions and match patterns (reference §2).

#include <algorithm>
#include <utility>

#include "azri/parser_internal.hpp"

namespace azri::parser_detail {

bool Parser::at_qualified(std::size_t ahead, bool capital) const {
    const auto name_at = [this](std::size_t at) {
        return kind(at) == TokenKind::identifier || kind(at) == TokenKind::reserved_word;
    };
    if (modules_.empty() || !name_at(ahead) || kind(ahead + 1) != TokenKind::dot ||
        !name_at(ahead + 2)) {
        return false;
    }
    const std::string_view head = text(peek(ahead).span);
    if (std::find(modules_.begin(), modules_.end(), head) == modules_.end()) {
        return false;
    }
    return starts_with_capital(text(peek(ahead + 2).span)) == capital;
}

ast::Identifier Parser::take_qualified() {
    const Token module = advance();
    advance();
    const Token name = advance();
    return ast::Identifier{std::string(text(module.span)) + "." + std::string(text(name.span)),
                           Span{module.span.start, name.span.end}};
}

// `type = [ Module "." ] TypeName [ "<" type { "," type } ">" ]`. `follow` is
// the keyword the enclosing production needs after the type (see expect_name).
ast::TypeExpr Parser::parse_type(std::optional<TokenKind> follow) {
    ast::TypeExpr type;
    const std::uint32_t start = start_offset();
    type.name = at_qualified(0, true) ? take_qualified() : expect_name("a type", follow);
    parse_type_args(type);
    type.span = span_from(start);
    return type;
}

// In type-argument position `>>` is two `>` tokens (§1.6).
void Parser::parse_type_args(ast::TypeExpr& type) {
    if (!accept(TokenKind::lt)) {
        return;
    }
    do {
        type.args.push_back(parse_type());
    } while (accept(TokenKind::comma));
    if (at(TokenKind::shr)) {
        split_shift_right();
        return;
    }
    expect(TokenKind::gt, "`,` or `>`");
}

// `pattern = ( TypeName "." TypeName | "Some" | "None" | "Ok" | "Error" )
//            [ "(" ( ValueName | "_" ) ")" ]`. An unqualified user variant
// parses here and is AZ-E0205 later. Tokens before a `=>` that do not form
// this production (a wildcard, a nested pattern, a literal) are AZ-E0311.
ast::Pattern Parser::parse_pattern() {
    std::size_t arrow = 0;
    bool found = false;
    for (;; ++arrow) {
        const TokenKind k = kind(arrow);
        if (k == TokenKind::fat_arrow) {
            found = true;
            break;
        }
        if (k == TokenKind::newline || k == TokenKind::end_of_file) {
            break;
        }
    }
    if (std::optional<ast::Pattern> pattern = match_strict_pattern(found ? arrow : std::string_view::npos)) {
        return std::move(*pattern);
    }
    if (!found || arrow == 0) {
        fail_unexpected("a pattern");
    }
    const Span span{start_offset(), peek(arrow - 1).span.end};
    report("AZ-E0311",
           "invalid pattern; expected `Enum.Variant`, `Some`, `None`, `Ok` or `Error`, optionally "
           "with `(name)` or `(_)`",
           span);
    for (std::size_t i = 0; i < arrow; ++i) {
        advance();
    }
    ast::Pattern pattern;
    pattern.variant = ast::Identifier{std::string(), span};
    pattern.span = span;
    return pattern;
}

// Consumes and returns the pattern when the next tokens form exactly the
// production (ending `arrow` tokens ahead, unless `arrow` is npos); otherwise
// consumes nothing.
std::optional<ast::Pattern> Parser::match_strict_pattern(std::size_t arrow) {
    const auto name_at = [this](std::size_t ahead) {
        return kind(ahead) == TokenKind::identifier || kind(ahead) == TokenKind::reserved_word;
    };
    const auto capital_at = [&](std::size_t ahead) {
        return name_at(ahead) && starts_with_capital(text(peek(ahead).span));
    };
    // `Module.Enum.Variant` (modules, M1): the enum is one qualified name.
    const std::size_t lead =
        at_qualified(0, true) && kind(3) == TokenKind::dot && capital_at(4) ? 2 : 0;
    if (!capital_at(lead)) {
        return std::nullopt;
    }
    const bool qualified = kind(lead + 1) == TokenKind::dot;
    if (qualified && !capital_at(lead + 2)) {
        return std::nullopt;
    }
    std::size_t length = lead + (qualified ? 3 : 1);
    const bool has_binder = kind(length) == TokenKind::lparen;
    if (has_binder) {
        const std::size_t inner = length + 1;
        const bool binder_ok = kind(inner) == TokenKind::underscore || is_keyword(kind(inner)) ||
                               (name_at(inner) && !capital_at(inner));
        if (!binder_ok || kind(inner + 1) != TokenKind::rparen) {
            return std::nullopt;
        }
        length += 3;
    }
    if (arrow != std::string_view::npos && length != arrow) {
        return std::nullopt;
    }
    ast::Pattern pattern;
    const std::uint32_t start = start_offset();
    ast::Identifier first = lead != 0 ? take_qualified() : expect_name("a variant");
    if (qualified) {
        advance();
        pattern.enum_name = std::move(first);
        pattern.variant = expect_name("a variant");
    } else {
        pattern.variant = std::move(first);
    }
    if (has_binder) {
        advance();
        ast::Binder binder;
        if (at(TokenKind::underscore)) {
            binder.span = advance().span;
        } else {
            ast::Identifier name = expect_name("a binder name");
            binder.span = name.span;
            binder.name = std::move(name);
        }
        advance();
        pattern.binder = std::move(binder);
    }
    pattern.span = span_from(start);
    return pattern;
}

}  // namespace azri::parser_detail
