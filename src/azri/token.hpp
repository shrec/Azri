#pragma once

#include <cstdint>

#include "azri/source.hpp"

namespace azri {

// Token kinds of the lexical grammar (reference §1). Literals are recorded by
// span only; their value and type are decided by later stages.
enum class TokenKind : std::uint8_t {
    end_of_file,  // always the last token; empty span at the end of the text
    newline,      // NL (§1.7): one line terminator, CR LF included
    identifier,   // IDENT (§1.2), never `_` alone, a keyword or a reserved word
    int_literal,
    float_literal,
    string_literal,  // from the opening quote to the closing quote, or to the line end when unterminated
    reserved_word,   // §1.3 reserved words; the lexer reports AZ-E0006 for each one
    invalid,         // a control character with no lexical code; the parser reports it

    // Keywords (§1.3), 30 of them.
    kw_module,
    kw_fn,
    kw_entry,
    kw_struct,
    kw_enum,
    kw_type,
    kw_semantic,
    kw_test,
    kw_case,
    kw_expect,
    kw_let,
    kw_mut,
    kw_ref,
    kw_move,
    kw_if,
    kw_else,
    kw_while,
    kw_for,
    kw_in,
    kw_match,
    kw_return,
    kw_try,
    kw_requires,
    kw_ensures,
    kw_effects,
    kw_hole,
    kw_pub,  // M1: `pub` before fn, struct, enum and type
    kw_use,  // M1: `use TypeName` after the module line
    kw_true,
    kw_false,

    // Operators and punctuation (§1.6).
    plus,
    minus,
    star,
    slash,
    percent,
    amp,
    pipe,
    caret,
    tilde,
    shl,        // <<
    shr,        // >> (the parser splits it in type-argument position)
    eq_eq,      // ==
    bang_eq,    // !=
    lt,
    le,
    gt,
    ge,
    amp_amp,    // &&
    pipe_pipe,  // ||
    bang,
    assign,     // =
    arrow,      // ->
    fat_arrow,  // =>
    lparen,
    rparen,
    lbrace,
    rbrace,
    lbracket,
    rbracket,
    comma,
    colon,
    dot,
    underscore,   // the discard token `_`
    minus_minus,  // the invalid token `--` (AZ-E0101 at parse time)
};

struct Token {
    TokenKind kind;
    Span span;
};

// §1.3: `entry`, `test`, `case`, `expect` and `semantic` are contextual words,
// keywords only in their one grammar position and ordinary names everywhere
// else. The lexer keeps their token kinds; this is the one test of them, shared
// by the parser (parser_words.cpp) and the lex-only readers (module_interface.cpp).
inline bool is_contextual_word(TokenKind kind) {
    return kind == TokenKind::kw_entry || kind == TokenKind::kw_semantic || kind == TokenKind::kw_test ||
           kind == TokenKind::kw_case || kind == TokenKind::kw_expect;
}

}  // namespace azri
