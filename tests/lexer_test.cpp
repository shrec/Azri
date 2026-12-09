#include <cstddef>
#include <cstdint>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <doctest.h>

#include "azri/diag.hpp"
#include "azri/lexer.hpp"
#include "azri/source.hpp"
#include "azri/parser.hpp"
#include "azri/token.hpp"

namespace {

using azri::TokenKind;
using Kinds = std::vector<TokenKind>;
using Strings = std::vector<std::string>;

struct Lexed {
    std::vector<azri::Token> tokens;
    std::vector<azri::Diagnostic> diagnostics;
};

Lexed lex_text(const std::string& text) {
    const azri::SourceFile file("test.azr", text);
    azri::DiagnosticSink sink;
    Lexed result;
    result.tokens = azri::lex(file, sink);
    result.diagnostics = sink.all();
    return result;
}

Kinds kinds(const std::string& text) {
    Kinds out;
    for (const azri::Token& token : lex_text(text).tokens) {
        out.push_back(token.kind);
    }
    return out;
}

void expect_kinds(const std::string& text, const Kinds& expected) {
    CHECK(kinds(text) == expected);
}

std::string token_text(const std::string& text, const azri::Token& token) {
    return text.substr(token.span.start, token.span.end - token.span.start);
}

// The spelling of every token except NL and end_of_file.
Strings texts(const std::string& text) {
    Strings out;
    for (const azri::Token& token : lex_text(text).tokens) {
        if (token.kind != TokenKind::newline && token.kind != TokenKind::end_of_file) {
            out.push_back(token_text(text, token));
        }
    }
    return out;
}

void expect_texts(const std::string& text, const Strings& expected) {
    const Lexed result = lex_text(text);
    CHECK(result.diagnostics.empty());
    CHECK(texts(text) == expected);
}

std::size_t count_code(const Lexed& result, std::string_view code) {
    std::size_t count = 0;
    for (const azri::Diagnostic& diagnostic : result.diagnostics) {
        if (diagnostic.code == code) {
            ++count;
        }
    }
    return count;
}

// Exactly one diagnostic, with this code, message-free span and no fix.
void expect_one(const std::string& text, std::string_view code, std::uint32_t start,
                std::uint32_t end) {
    const Lexed result = lex_text(text);
    REQUIRE(result.diagnostics.size() == 1);
    const azri::Diagnostic& diagnostic = result.diagnostics[0];
    CHECK(std::string_view(diagnostic.code) == code);
    CHECK(diagnostic.severity == azri::Severity::error);
    CHECK(diagnostic.span.start == start);
    CHECK(diagnostic.span.end == end);
    CHECK_FALSE(diagnostic.fix.has_value());
}

std::string to_crlf(const std::string& lf) {
    std::string out;
    for (const char ch : lf) {
        if (ch == '\n') {
            out += '\r';
        }
        out += ch;
    }
    return out;
}

// LF text and its CRLF copy give the same tokens and diagnostics, compared by
// kind and by line/column of both span ends (byte offsets differ by design).
void expect_same_shape(const std::string& lf) {
    const std::string crlf = to_crlf(lf);
    const azri::SourceFile lf_file("a.azr", lf);
    const azri::SourceFile crlf_file("b.azr", crlf);
    azri::DiagnosticSink lf_sink;
    azri::DiagnosticSink crlf_sink;
    const std::vector<azri::Token> a = azri::lex(lf_file, lf_sink);
    const std::vector<azri::Token> b = azri::lex(crlf_file, crlf_sink);
    REQUIRE(a.size() == b.size());
    for (std::size_t i = 0; i < a.size(); ++i) {
        CHECK(a[i].kind == b[i].kind);
        const azri::LineColumn a_start = lf_file.location(a[i].span.start);
        const azri::LineColumn b_start = crlf_file.location(b[i].span.start);
        const azri::LineColumn a_end = lf_file.location(a[i].span.end);
        const azri::LineColumn b_end = crlf_file.location(b[i].span.end);
        CHECK(a_start.line == b_start.line);
        CHECK(a_start.column == b_start.column);
        CHECK(a_end.line == b_end.line);
        CHECK(a_end.column == b_end.column);
    }
    REQUIRE(lf_sink.all().size() == crlf_sink.all().size());
    for (std::size_t i = 0; i < lf_sink.all().size(); ++i) {
        const azri::Diagnostic& x = lf_sink.all()[i];
        const azri::Diagnostic& y = crlf_sink.all()[i];
        CHECK(x.code == y.code);
        CHECK(x.message == y.message);
        CHECK(lf_file.location(x.span.start).line == crlf_file.location(y.span.start).line);
        CHECK(lf_file.location(x.span.start).column == crlf_file.location(y.span.start).column);
        CHECK(lf_file.location(x.span.end).line == crlf_file.location(y.span.end).line);
        CHECK(lf_file.location(x.span.end).column == crlf_file.location(y.span.end).column);
    }
}

struct Word {
    const char* text;
    TokenKind kind;
};

const Word kKeywordTable[] = {
    {"module", TokenKind::kw_module},     {"fn", TokenKind::kw_fn},
    {"entry", TokenKind::kw_entry},       {"struct", TokenKind::kw_struct},
    {"enum", TokenKind::kw_enum},         {"type", TokenKind::kw_type},
    {"semantic", TokenKind::kw_semantic}, {"test", TokenKind::kw_test},
    {"case", TokenKind::kw_case},         {"expect", TokenKind::kw_expect},
    {"let", TokenKind::kw_let},           {"mut", TokenKind::kw_mut},
    {"ref", TokenKind::kw_ref},           {"move", TokenKind::kw_move},
    {"if", TokenKind::kw_if},             {"else", TokenKind::kw_else},
    {"while", TokenKind::kw_while},       {"for", TokenKind::kw_for},
    {"in", TokenKind::kw_in},             {"match", TokenKind::kw_match},
    {"return", TokenKind::kw_return},     {"try", TokenKind::kw_try},
    {"requires", TokenKind::kw_requires}, {"ensures", TokenKind::kw_ensures},
    {"effects", TokenKind::kw_effects},   {"true", TokenKind::kw_true},
    {"false", TokenKind::kw_false},       {"hole", TokenKind::kw_hole},
    {"pub", TokenKind::kw_pub},           {"use", TokenKind::kw_use},
};

const char* const kReservedTable[] = {"break", "continue", "loop",   "unsafe", "interface",
                                      "impl",  "async",    "await",  "as",     "import",
                                      "self",  "const",    "static", "where"};

const Word kOperatorTable[] = {
    {"+", TokenKind::plus},       {"-", TokenKind::minus},      {"*", TokenKind::star},
    {"/", TokenKind::slash},      {"%", TokenKind::percent},    {"&", TokenKind::amp},
    {"|", TokenKind::pipe},       {"^", TokenKind::caret},      {"~", TokenKind::tilde},
    {"<<", TokenKind::shl},       {">>", TokenKind::shr},       {"==", TokenKind::eq_eq},
    {"!=", TokenKind::bang_eq},   {"<", TokenKind::lt},         {"<=", TokenKind::le},
    {">", TokenKind::gt},         {">=", TokenKind::ge},        {"&&", TokenKind::amp_amp},
    {"||", TokenKind::pipe_pipe}, {"!", TokenKind::bang},       {"=", TokenKind::assign},
    {"->", TokenKind::arrow},     {"=>", TokenKind::fat_arrow}, {"(", TokenKind::lparen},
    {")", TokenKind::rparen},     {"{", TokenKind::lbrace},     {"}", TokenKind::rbrace},
    {"[", TokenKind::lbracket},   {"]", TokenKind::rbracket},   {",", TokenKind::comma},
    {":", TokenKind::colon},      {".", TokenKind::dot},        {"_", TokenKind::underscore},
    {"--", TokenKind::minus_minus},
};

std::string read_calculator() {
    std::ifstream in(AZRI_SOURCE_DIR "/examples/calculator.azr", std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

std::string without_cr(const std::string& text) {
    std::string out;
    for (const char ch : text) {
        if (ch != '\r') {
            out += ch;
        }
    }
    return out;
}

}  // namespace

TEST_CASE("`result` is an identifier, not a keyword (§1.3)") {
    const Lexed lexed = lex_text("result\n");
    CHECK(lexed.diagnostics.empty());
    expect_kinds("result\n", {TokenKind::identifier, TokenKind::newline, TokenKind::end_of_file});
}

TEST_CASE("every keyword lexes to its own kind") {
    CHECK(sizeof(kKeywordTable) / sizeof(kKeywordTable[0]) == 30);
    for (const Word& word : kKeywordTable) {
        const std::string spelling(word.text);
        CAPTURE(spelling);
        const Lexed result = lex_text(spelling + "\n");
        CHECK(result.diagnostics.empty());
        expect_kinds(spelling + "\n", {word.kind, TokenKind::newline, TokenKind::end_of_file});
    }
}

TEST_CASE("every operator and punctuation token lexes to its own kind") {
    for (const Word& word : kOperatorTable) {
        const std::string spelling(word.text);
        CAPTURE(spelling);
        const Lexed result = lex_text(spelling + "\n");
        CHECK(result.diagnostics.empty());
        // §1.7: an opening `(` or `[` raises the nesting depth, so the line end
        // after it is whitespace and no NL is emitted.
        const bool opens = spelling == "(" || spelling == "[";
        if (opens) {
            expect_kinds(spelling + "\n", {word.kind, TokenKind::end_of_file});
        } else {
            expect_kinds(spelling + "\n",
                         {word.kind, TokenKind::newline, TokenKind::end_of_file});
        }
    }
}

TEST_CASE("every token kind is produced") {
    std::string text;
    for (const Word& word : kKeywordTable) {
        text += std::string(word.text) + " ";
    }
    for (const char* word : kReservedTable) {
        text += std::string(word) + " ";
    }
    for (const Word& word : kOperatorTable) {
        text += std::string(word.text) + " ";
    }
    text += "name 12 1.5 \"s\" \x01 \n";
    std::set<TokenKind> seen;
    for (const azri::Token& token : lex_text(text).tokens) {
        seen.insert(token.kind);
    }
    for (int k = 0; k <= static_cast<int>(TokenKind::minus_minus); ++k) {
        CAPTURE(k);
        CHECK(seen.count(static_cast<TokenKind>(k)) == 1);
    }
}

TEST_CASE("identifiers are ASCII words; `_` alone is the discard token") {
    expect_texts("abc _x __ a1_b Zed\n", {"abc", "_x", "__", "a1_b", "Zed"});
    expect_kinds("_ _x _1\n", {TokenKind::underscore, TokenKind::identifier,
                               TokenKind::identifier, TokenKind::newline,
                               TokenKind::end_of_file});
    // Contextual words and built-in names are ordinary identifiers (§1.3).
    expect_kinds("main none io stdout stderr fs process length print\n",
                 {TokenKind::identifier, TokenKind::identifier, TokenKind::identifier,
                  TokenKind::identifier, TokenKind::identifier, TokenKind::identifier,
                  TokenKind::identifier, TokenKind::identifier, TokenKind::identifier,
                  TokenKind::newline, TokenKind::end_of_file});
    // Wrong shapes are still one identifier token (AZ-E0204 belongs to later stages).
    CHECK(lex_text("myValue My_Type\n").diagnostics.empty());
}

TEST_CASE("maximal munch over operators") {
    expect_kinds("a--b\n", {TokenKind::identifier, TokenKind::minus_minus, TokenKind::identifier,
                            TokenKind::newline, TokenKind::end_of_file});
    expect_kinds("--x\n", {TokenKind::minus_minus, TokenKind::identifier, TokenKind::newline,
                           TokenKind::end_of_file});
    expect_kinds("---x\n", {TokenKind::minus_minus, TokenKind::minus, TokenKind::identifier,
                            TokenKind::newline, TokenKind::end_of_file});
    expect_kinds("x--\n", {TokenKind::identifier, TokenKind::minus_minus, TokenKind::newline,
                           TokenKind::end_of_file});
    expect_kinds("- -x\n", {TokenKind::minus, TokenKind::minus, TokenKind::identifier,
                            TokenKind::newline, TokenKind::end_of_file});
    expect_kinds("a-->b\n", {TokenKind::identifier, TokenKind::minus_minus, TokenKind::gt,
                             TokenKind::identifier, TokenKind::newline, TokenKind::end_of_file});
    expect_kinds("a->b\n", {TokenKind::identifier, TokenKind::arrow, TokenKind::identifier,
                            TokenKind::newline, TokenKind::end_of_file});
    expect_kinds(">>= <<= ===\n", {TokenKind::shr, TokenKind::assign, TokenKind::shl,
                                   TokenKind::assign, TokenKind::eq_eq, TokenKind::assign,
                                   TokenKind::newline, TokenKind::end_of_file});
    expect_kinds("!== <=>\n", {TokenKind::bang_eq, TokenKind::assign, TokenKind::le,
                               TokenKind::gt, TokenKind::newline, TokenKind::end_of_file});
    expect_kinds("&&& |||\n", {TokenKind::amp_amp, TokenKind::amp, TokenKind::pipe_pipe,
                               TokenKind::pipe, TokenKind::newline, TokenKind::end_of_file});
    expect_kinds("=>=\n", {TokenKind::fat_arrow, TokenKind::assign, TokenKind::newline,
                           TokenKind::end_of_file});
    // Tokens that do not exist lex as the tokens they are made of (§1.6); the parser rejects them.
    expect_kinds("+= ++ :: ..\n", {TokenKind::plus, TokenKind::assign, TokenKind::plus,
                                   TokenKind::plus, TokenKind::colon, TokenKind::colon,
                                   TokenKind::dot, TokenKind::dot, TokenKind::newline,
                                   TokenKind::end_of_file});
    CHECK(lex_text("a--b ---x ++ ::\n").diagnostics.empty());
}

TEST_CASE("integer literal forms") {
    expect_texts("0 7 42 0xFF 0xdeadBEEF 0b101 0b0\n",
                 {"0", "7", "42", "0xFF", "0xdeadBEEF", "0b101", "0b0"});
    expect_kinds("0xFF\n", {TokenKind::int_literal, TokenKind::newline, TokenKind::end_of_file});
}

TEST_CASE("an out-of-range integer literal is still one INT token") {
    // Range checking is the type checker's job (AZ-E0305).
    const std::string text = "99999999999999999999\n";
    expect_kinds(text, {TokenKind::int_literal, TokenKind::newline, TokenKind::end_of_file});
    CHECK(lex_text(text).diagnostics.empty());
}

TEST_CASE("float literal forms") {
    expect_texts("0.5 1.0 12.25 1.0e20 3.5E-2 1.0e+9\n",
                 {"0.5", "1.0", "12.25", "1.0e20", "3.5E-2", "1.0e+9"});
    expect_kinds("1.5\n", {TokenKind::float_literal, TokenKind::newline, TokenKind::end_of_file});
}

TEST_CASE("a dot after an INT followed by an identifier ends the INT") {
    expect_kinds("5.to_string\n", {TokenKind::int_literal, TokenKind::dot, TokenKind::identifier,
                                   TokenKind::newline, TokenKind::end_of_file});
    expect_kinds("1._x\n", {TokenKind::int_literal, TokenKind::dot, TokenKind::identifier,
                            TokenKind::newline, TokenKind::end_of_file});
    CHECK(lex_text("5.to_string\n").diagnostics.empty());
}

TEST_CASE("a prefix minus is a separate token; unit is two tokens") {
    expect_kinds("-2147483648\n", {TokenKind::minus, TokenKind::int_literal, TokenKind::newline,
                                   TokenKind::end_of_file});
    expect_kinds("()\n", {TokenKind::lparen, TokenKind::rparen, TokenKind::newline,
                          TokenKind::end_of_file});
}

TEST_CASE("string literals with every escape and non-ASCII content") {
    std::string text = R"azr("q\"\\\n\t\r\0\u{41}\u{10FFFF}\u{0}\u{D7FF}\u{E000}\u{000041}")azr";
    text += " \"\xC3\x97 // not a comment\"\n";
    const Lexed result = lex_text(text);
    CHECK(result.diagnostics.empty());
    REQUIRE(result.tokens.size() == 4);
    CHECK(result.tokens[0].kind == TokenKind::string_literal);
    CHECK(result.tokens[1].kind == TokenKind::string_literal);
    CHECK(token_text(text, result.tokens[0]).front() == '"');
    CHECK(token_text(text, result.tokens[0]).back() == '"');
    expect_kinds("\"\"\n", {TokenKind::string_literal, TokenKind::newline, TokenKind::end_of_file});
}

TEST_CASE("comments run to the end of the line and produce no token") {
    expect_kinds("x // note\n", {TokenKind::identifier, TokenKind::newline, TokenKind::end_of_file});
    expect_kinds("x // \"unclosed ' ; $\n", {TokenKind::identifier, TokenKind::newline,
                                             TokenKind::end_of_file});
    expect_kinds("//\nx\n", {TokenKind::newline, TokenKind::identifier, TokenKind::newline,
                             TokenKind::end_of_file});
    expect_kinds("x // c", {TokenKind::identifier, TokenKind::newline, TokenKind::end_of_file});
    CHECK(lex_text("x // \xC3\x97 \xF0\x9F\x98\x80\n").diagnostics.empty());
    // No block comments (§1.5): `/*` is a slash and a star.
    expect_kinds("/* c */\n", {TokenKind::slash, TokenKind::star, TokenKind::identifier,
                               TokenKind::star, TokenKind::slash, TokenKind::newline,
                               TokenKind::end_of_file});
    // A comment before a CRLF stops at the CR.
    const std::string text = "x // c\r\n";
    const Lexed result = lex_text(text);
    REQUIRE(result.tokens.size() == 3);
    CHECK(result.tokens[1].kind == TokenKind::newline);
    CHECK(result.tokens[1].span.start == 6);
    CHECK(result.tokens[1].span.end == 8);
}

TEST_CASE("line structure: NL collapses and blank or comment lines add none") {
    expect_kinds("a\n\n\nb\n", {TokenKind::identifier, TokenKind::newline, TokenKind::identifier,
                                TokenKind::newline, TokenKind::end_of_file});
    expect_kinds("a\n// c\n\n  // d\nb\n", {TokenKind::identifier, TokenKind::newline,
                                           TokenKind::identifier, TokenKind::newline,
                                           TokenKind::end_of_file});
    expect_kinds("\n\nmodule A\n", {TokenKind::newline, TokenKind::kw_module,
                                    TokenKind::identifier, TokenKind::newline,
                                    TokenKind::end_of_file});
    expect_kinds("", {TokenKind::end_of_file});
}

TEST_CASE("line structure: a line end inside ( ) and [ ] is whitespace") {
    expect_kinds("f(a,\n  b)\n", {TokenKind::identifier, TokenKind::lparen, TokenKind::identifier,
                                  TokenKind::comma, TokenKind::identifier, TokenKind::rparen,
                                  TokenKind::newline, TokenKind::end_of_file});
    expect_kinds("x[\n1\n]\n", {TokenKind::identifier, TokenKind::lbracket, TokenKind::int_literal,
                                TokenKind::rbracket, TokenKind::newline, TokenKind::end_of_file});
    expect_kinds("(\n(\n)\n)\n", {TokenKind::lparen, TokenKind::lparen, TokenKind::rparen,
                                  TokenKind::rparen, TokenKind::newline, TokenKind::end_of_file});
    expect_kinds("f(a, // c\n b)\n", {TokenKind::identifier, TokenKind::lparen,
                                      TokenKind::identifier, TokenKind::comma,
                                      TokenKind::identifier, TokenKind::rparen,
                                      TokenKind::newline, TokenKind::end_of_file});
}

TEST_CASE("line structure: braces do not suppress NL") {
    expect_kinds("{\n}\n", {TokenKind::lbrace, TokenKind::newline, TokenKind::rbrace,
                            TokenKind::newline, TokenKind::end_of_file});
    expect_kinds("} else {\n", {TokenKind::rbrace, TokenKind::kw_else, TokenKind::lbrace,
                                TokenKind::newline, TokenKind::end_of_file});
}

TEST_CASE("line structure: an unmatched closer never makes the depth negative") {
    expect_kinds(")\n(\n", {TokenKind::rparen, TokenKind::newline, TokenKind::lparen,
                            TokenKind::end_of_file});
}

TEST_CASE("line structure: NL spans cover the whole line terminator") {
    const Lexed lf = lex_text("a\nb\n");
    REQUIRE(lf.tokens.size() == 5);
    CHECK(lf.tokens[1].span.start == 1);
    CHECK(lf.tokens[1].span.end == 2);
    const Lexed crlf = lex_text("a\r\nb\r\n");
    REQUIRE(crlf.tokens.size() == 5);
    CHECK(crlf.tokens[1].span.start == 1);
    CHECK(crlf.tokens[1].span.end == 3);
    CHECK(crlf.tokens[2].span.start == 3);
    CHECK(crlf.tokens[3].span.start == 4);
    CHECK(crlf.tokens[3].span.end == 6);
}

TEST_CASE("a last line without LF still ends with NL; tabs and stray CR are whitespace") {
    const Lexed result = lex_text("a");
    REQUIRE(result.tokens.size() == 3);
    CHECK(result.tokens[1].kind == TokenKind::newline);
    CHECK(result.tokens[1].span.start == 1);
    CHECK(result.tokens[1].span.end == 1);
    expect_kinds("a\tb \r c\n", {TokenKind::identifier, TokenKind::identifier,
                                 TokenKind::identifier, TokenKind::newline,
                                 TokenKind::end_of_file});
    CHECK(lex_text("a\tb \r c\n").diagnostics.empty());
}

TEST_CASE("a control character becomes an invalid token without a lexical code") {
    const std::string text = std::string("a\x01") + "b\n";
    expect_kinds(text, {TokenKind::identifier, TokenKind::invalid, TokenKind::identifier,
                        TokenKind::newline, TokenKind::end_of_file});
    CHECK(lex_text(text).diagnostics.empty());
}

TEST_CASE("the token list always ends with end_of_file at the end of the text") {
    const std::string inputs[] = {
        "",
        "\n",
        "a",
        "(",
        "\"abc",
        "\"\\",
        "0x",
        std::string("\xFF"),
        std::string("\xEF\xBB\xBF"),
        "x = ;",
        "// only a comment",
        "\r",
        "1.",
        ".",
    };
    for (const std::string& text : inputs) {
        CAPTURE(text);
        const Lexed result = lex_text(text);
        REQUIRE_FALSE(result.tokens.empty());
        CHECK(result.tokens.back().kind == TokenKind::end_of_file);
        CHECK(result.tokens.back().span.start == text.size());
        CHECK(result.tokens.back().span.end == text.size());
    }
}

TEST_CASE("AZ-E0001 invalid UTF-8") {
    expect_one(std::string("a\xFF") + "b\n", "AZ-E0001", 1, 2);
    expect_one(std::string("a\xE2\x82"), "AZ-E0001", 1, 3);
    const Lexed beyond = lex_text(std::string("\xF4\x90\x80\x80"));  // above U+10FFFF
    CHECK(count_code(beyond, "AZ-E0001") >= 1);
    const Lexed overlong = lex_text(std::string("\xC0\x80"));
    CHECK(count_code(overlong, "AZ-E0001") == 2);
    const Lexed surrogate = lex_text(std::string("\xED\xA0\x80"));
    CHECK(count_code(surrogate, "AZ-E0001") >= 1);
    CHECK(surrogate.diagnostics[0].message == "source is not valid UTF-8");
    // Invalid bytes inside a string or a comment are reported too, once, with no other code.
    expect_one(std::string("\"\xFF\"\n"), "AZ-E0001", 1, 2);
    expect_one(std::string("// \xFF\n"), "AZ-E0001", 3, 4);
    // The tokens around invalid bytes survive; the bytes themselves add no token.
    expect_kinds(std::string("a\xFF") + "b\n", {TokenKind::identifier, TokenKind::identifier,
                                                TokenKind::newline, TokenKind::end_of_file});
    // Valid multi-byte text is accepted in strings and comments.
    CHECK(lex_text("\"\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80\" // \xC3\xA9\n").diagnostics.empty());
}

TEST_CASE("AZ-E0001 byte-order mark and its fix") {
    const std::string text = std::string("\xEF\xBB\xBF") + "module A\n";
    const Lexed result = lex_text(text);
    REQUIRE(result.diagnostics.size() == 1);
    const azri::Diagnostic& diagnostic = result.diagnostics[0];
    CHECK(diagnostic.code == "AZ-E0001");
    CHECK(diagnostic.message == "source starts with a byte-order mark");
    CHECK(diagnostic.span.start == 0);
    CHECK(diagnostic.span.end == 3);
    REQUIRE(diagnostic.fix.has_value());
    const std::string fixed = azri::apply_fix(text, *diagnostic.fix);
    CHECK(fixed == "module A\n");
    CHECK(lex_text(fixed).diagnostics.empty());
    // The BOM is skipped, so the remaining tokens keep their offsets in the original text.
    REQUIRE(result.tokens.size() == 4);
    CHECK(result.tokens[0].kind == TokenKind::kw_module);
    CHECK(result.tokens[0].span.start == 3);
}

TEST_CASE("AZ-E0002 non-ASCII outside strings and comments") {
    expect_one(std::string("let x = 5 \xC3\x97 3\n"), "AZ-E0002", 10, 12);
    expect_one(std::string("a\xE2\x82\xAC") + "b\n", "AZ-E0002", 1, 4);
    expect_one(std::string("\xF0\x9F\x98\x80\n"), "AZ-E0002", 0, 4);
    const Lexed result = lex_text(std::string("a\xC3\xA9") + "b\n");
    REQUIRE(result.diagnostics.size() == 1);
    CHECK(result.diagnostics[0].message == "character not allowed outside strings and comments");
    // The offending character produces no token.
    expect_kinds(std::string("a\xC3\xA9") + "b\n", {TokenKind::identifier, TokenKind::identifier,
                                                    TokenKind::newline, TokenKind::end_of_file});
}

TEST_CASE("AZ-E0002 forbidden ASCII characters") {
    const std::string forbidden = "$@#?'`\\";
    for (const char ch : forbidden) {
        CAPTURE(ch);
        const std::string text = std::string("a") + ch + "b\n";
        expect_one(text, "AZ-E0002", 1, 2);
        expect_kinds(text, {TokenKind::identifier, TokenKind::identifier, TokenKind::newline,
                            TokenKind::end_of_file});
    }
}

TEST_CASE("AZ-E0002 semicolon and its fix") {
    const std::string text = "let x: Int64 = 1;\n";
    const Lexed result = lex_text(text);
    REQUIRE(result.diagnostics.size() == 1);
    const azri::Diagnostic& diagnostic = result.diagnostics[0];
    CHECK(diagnostic.code == "AZ-E0002");
    CHECK(diagnostic.span.start == 16);
    CHECK(diagnostic.span.end == 17);
    REQUIRE(diagnostic.fix.has_value());
    const std::string fixed = azri::apply_fix(text, *diagnostic.fix);
    CHECK(fixed == "let x: Int64 = 1\n");
    CHECK(count_code(lex_text(fixed), "AZ-E0002") == 0);
    // `?` is AZ-E0002 as well, without a fix.
    const Lexed question = lex_text("x?\n");
    REQUIRE(question.diagnostics.size() == 1);
    CHECK_FALSE(question.diagnostics[0].fix.has_value());
}

TEST_CASE("AZ-E0003 unterminated string literal") {
    expect_one("\"abc", "AZ-E0003", 0, 4);
    expect_one("x = \"abc\ny\n", "AZ-E0003", 4, 8);
    expect_one("x = \"abc\r\ny\r\n", "AZ-E0003", 4, 8);
    expect_one("\"\\\"\n", "AZ-E0003", 0, 3);  // the escaped quote does not close it
    const Lexed result = lex_text("\"abc\ny\n");
    CHECK(result.diagnostics[0].message == "unterminated string literal");
    CHECK(result.tokens[0].kind == TokenKind::string_literal);
    CHECK(result.tokens[0].span.end == 4);
    // Lexing resumes on the next line.
    CHECK(result.tokens[2].kind == TokenKind::identifier);
}

TEST_CASE("AZ-E0004 invalid escape sequence") {
    expect_one(R"azr("\q")azr", "AZ-E0004", 1, 3);
    expect_one(R"azr("\u{D800}")azr", "AZ-E0004", 1, 9);
    expect_one(R"azr("\u{DFFF}")azr", "AZ-E0004", 1, 9);
    expect_one(R"azr("\u{110000}")azr", "AZ-E0004", 1, 11);
    expect_one(R"azr("\u{}")azr", "AZ-E0004", 1, 5);
    expect_one(R"azr("\u41")azr", "AZ-E0004", 1, 3);
    expect_one(R"azr("\u{1234567}")azr", "AZ-E0004", 1, 12);
    expect_one(R"azr("\u{41")azr", "AZ-E0004", 1, 6);
    expect_one(R"azr("\x41")azr", "AZ-E0004", 1, 3);
    expect_one(std::string("\"\\\xC3\xA9\""), "AZ-E0004", 1, 4);
    const Lexed result = lex_text(R"azr("\q \z")azr");
    CHECK(count_code(result, "AZ-E0004") == 2);
    CHECK(result.diagnostics[0].message == "invalid escape sequence");
    CHECK(result.tokens[0].kind == TokenKind::string_literal);
}

TEST_CASE("AZ-E0005 malformed numeric literal") {
    expect_one("007\n", "AZ-E0005", 0, 3);
    expect_one("0x\n", "AZ-E0005", 0, 2);
    expect_one("0b\n", "AZ-E0005", 0, 2);
    expect_one(".5\n", "AZ-E0005", 0, 2);
    expect_one("12ab\n", "AZ-E0005", 0, 4);
    expect_one("1.\n", "AZ-E0005", 0, 2);
    expect_one("(1.)\n", "AZ-E0005", 1, 3);
    expect_one("0b102\n", "AZ-E0005", 0, 5);
    expect_one("1e5\n", "AZ-E0005", 0, 3);
    expect_one("0xFFg\n", "AZ-E0005", 0, 5);
    expect_one("0X1\n", "AZ-E0005", 0, 3);
    expect_one("1.5e\n", "AZ-E0005", 0, 4);
    expect_one("1.5e+ 2\n", "AZ-E0005", 0, 4);
    const Lexed result = lex_text("12ab\n");
    CHECK(result.diagnostics[0].message == "malformed numeric literal");
    CHECK(result.tokens[0].kind == TokenKind::int_literal);
    CHECK(result.tokens[0].span.end == 4);
    CHECK(lex_text("0 0.5 10 0x0 0b1 1.5e3\n").diagnostics.empty());
}

TEST_CASE("AZ-E0006 reserved word used as an identifier") {
    CHECK(sizeof(kReservedTable) / sizeof(kReservedTable[0]) == 14);
    for (const char* word : kReservedTable) {
        CAPTURE(word);
        const std::string text = std::string(word) + "\n";
        expect_one(text, "AZ-E0006", 0, static_cast<std::uint32_t>(text.size() - 1));
        expect_kinds(text, {TokenKind::reserved_word, TokenKind::newline, TokenKind::end_of_file});
    }
    const Lexed result = lex_text("let loop: Int64 = 1\n");
    REQUIRE(result.diagnostics.size() == 1);
    CHECK(result.diagnostics[0].message == "keyword or reserved word used as an identifier");
    // A word that merely starts with a reserved word is an identifier.
    CHECK(lex_text("looper break_ asx\n").diagnostics.empty());
    // Keywords lex as keywords; the parser decides where an identifier was required.
    CHECK(lex_text("let match = 1\n").diagnostics.empty());
}

// M1: `pub` and `use` moved from the reserved words to the keywords; `as` stays reserved.
TEST_CASE("`pub` and `use` are keywords, `as` stays reserved") {
    expect_kinds("pub\n", {TokenKind::kw_pub, TokenKind::newline, TokenKind::end_of_file});
    expect_kinds("use\n", {TokenKind::kw_use, TokenKind::newline, TokenKind::end_of_file});
    CHECK(lex_text("pub use\n").diagnostics.empty());
    expect_one("as\n", "AZ-E0006", 0, 2);
    expect_kinds("as\n", {TokenKind::reserved_word, TokenKind::newline, TokenKind::end_of_file});
    // A word that merely starts with one of them is an identifier.
    expect_kinds("public user\n", {TokenKind::identifier, TokenKind::identifier,
                                   TokenKind::newline, TokenKind::end_of_file});
}

// Using either keyword as an identifier is still AZ-E0006, reported by the parser
// in a name slot, as for every keyword.
TEST_CASE("`pub` and `use` as identifiers are AZ-E0006") {
    for (const char* word : {"pub", "use"}) {
        CAPTURE(word);
        const std::string text = std::string("module Test\n\nfn f(") + word +
                                 ": Int64) -> Unit\neffects: none\n{\n    let " + word +
                                 ": Int64 = 1\n}\n";
        const azri::SourceFile file("test.azr", text);
        azri::DiagnosticSink sink;
        const std::vector<azri::Token> tokens = azri::lex(file, sink);
        CHECK(sink.all().empty());
        (void)azri::parse(file, tokens, sink);
        CHECK(count_code(Lexed{tokens, sink.all()}, "AZ-E0006") == 2);
        CHECK(sink.has_errors());
    }
}

TEST_CASE("lexical diagnostics other than the BOM and `;` offer no fix") {
    const std::string inputs[] = {std::string("\xFF"), "x\xC3\xA9", "\"abc", "\"\\q\"", "007", "loop", "$"};
    for (const std::string& text : inputs) {
        CAPTURE(text);
        for (const azri::Diagnostic& diagnostic : lex_text(text + "\n").diagnostics) {
            CHECK_FALSE(diagnostic.fix.has_value());
        }
    }
}

TEST_CASE("LF and CRLF files give identical token and diagnostic positions") {
    expect_same_shape(
        "module A\n\n// comment\nfn f(a: Int64,\n     b: Int64) -> Int64\neffects: none\n{\n"
        "    let s: String = \"x\\n\" // tail\n    return a--b\n}\n");
    expect_same_shape("x = \"unterminated\ny = 1;\n\n(\n1\n)\n\"\\q\" 007\nloop\n");
    expect_same_shape("a");
    expect_same_shape("\n\n\n");
}

TEST_CASE("examples/calculator.azr lexes with no diagnostics") {
    const std::string text = read_calculator();
    REQUIRE_FALSE(text.empty());
    const Lexed result = lex_text(text);
    CHECK(result.diagnostics.empty());
    REQUIRE_FALSE(result.tokens.empty());
    CHECK(result.tokens.back().kind == TokenKind::end_of_file);
    CHECK(result.tokens[0].kind == TokenKind::kw_module);
    for (const azri::Token& token : result.tokens) {
        CHECK(token.kind != TokenKind::invalid);
        CHECK(token.kind != TokenKind::reserved_word);
    }
    // The same program with LF endings and with CRLF endings.
    const std::string lf = without_cr(text);
    CHECK(lex_text(lf).diagnostics.empty());
    CHECK(lex_text(to_crlf(lf)).diagnostics.empty());
    expect_same_shape(lf);
}
