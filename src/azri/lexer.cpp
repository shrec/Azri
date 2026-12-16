#include "azri/lexer.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace azri {
namespace {

using Pos = std::uint32_t;

struct WordEntry {
    std::string_view text;
    TokenKind kind;
};

// Reference §1.3: the 30 keywords.
constexpr WordEntry kKeywords[] = {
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

// Reference §1.3: reserved words, which have no MVP meaning (AZ-E0006).
constexpr std::string_view kReserved[] = {
    "break", "continue", "loop",   "unsafe", "interface", "impl",   "async", "await",
    "as",    "import",   "self",   "const",  "static", "where",
};

// Reference §1.6: tokens of two bytes (with the invalid `--`) and of one byte.
constexpr WordEntry kTwoByte[] = {
    {"--", TokenKind::minus_minus}, {"->", TokenKind::arrow},     {"=>", TokenKind::fat_arrow},
    {"==", TokenKind::eq_eq},       {"!=", TokenKind::bang_eq},   {"<=", TokenKind::le},
    {">=", TokenKind::ge},          {"<<", TokenKind::shl},       {">>", TokenKind::shr},
    {"&&", TokenKind::amp_amp},     {"||", TokenKind::pipe_pipe},
};

constexpr WordEntry kOneByte[] = {
    {"+", TokenKind::plus},      {"-", TokenKind::minus},     {"*", TokenKind::star},
    {"/", TokenKind::slash},     {"%", TokenKind::percent},   {"&", TokenKind::amp},
    {"|", TokenKind::pipe},      {"^", TokenKind::caret},     {"~", TokenKind::tilde},
    {"<", TokenKind::lt},        {">", TokenKind::gt},        {"!", TokenKind::bang},
    {"=", TokenKind::assign},    {"(", TokenKind::lparen},    {")", TokenKind::rparen},
    {"{", TokenKind::lbrace},    {"}", TokenKind::rbrace},    {"[", TokenKind::lbracket},
    {"]", TokenKind::rbracket},  {",", TokenKind::comma},     {":", TokenKind::colon},
    {".", TokenKind::dot},
};

// ASCII characters that §1.1 forbids outside strings and comments.
constexpr std::string_view kForbiddenAscii = ";$@#?'`\\";

constexpr std::string_view kBom = "\xEF\xBB\xBF";

bool is_digit(int c) { return c >= '0' && c <= '9'; }
bool is_hex(int c) { return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
bool is_bin(int c) { return c == '0' || c == '1'; }
bool is_ident_start(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
bool is_ident_char(int c) { return is_ident_start(c) || is_digit(c); }

int hex_value(int c) {
    if (is_digit(c)) {
        return c - '0';
    }
    return (c | 0x20) - 'a' + 10;
}

class Lexer {
public:
    Lexer(const SourceFile& file, DiagnosticSink& sink)
        : text_(file.text()), size_(static_cast<Pos>(file.text().size())), sink_(sink) {}

    std::vector<Token> run();

private:
    struct Decoded {
        Pos length;
        bool valid;
    };

    int peek(Pos ahead = 0) const;
    void emit(TokenKind kind, Pos start, Pos end);
    void report(std::string_view code, std::string_view message, Pos start, Pos end,
                std::optional<Fix> fix = std::nullopt);
    Decoded decode(Pos at) const;
    void check_utf8();
    void skip_digits();
    void skip_ident_chars();

    void step();
    void lex_newline();
    void lex_comment();
    void lex_word();
    void lex_number();
    bool scan_prefixed();
    bool scan_decimal(bool& is_float);
    void scan_exponent();
    void lex_leading_dot_number();
    void lex_string();
    void scan_escape();
    void scan_unicode_escape(Pos escape_start);
    void lex_non_ascii();
    void lex_symbol();
    void forbidden_character();
    void finish();

    std::string_view text_;
    Pos size_;
    DiagnosticSink& sink_;
    std::vector<Token> tokens_;
    std::vector<bool> bad_;  // bytes already reported as invalid UTF-8
    Pos pos_ = 0;
    Pos depth_ = 0;  // nesting depth of `(` and `[`
};

int Lexer::peek(Pos ahead) const {
    const Pos at = pos_ + ahead;
    if (at >= size_) {
        return -1;
    }
    return static_cast<unsigned char>(text_[at]);
}

void Lexer::emit(TokenKind kind, Pos start, Pos end) {
    tokens_.push_back(Token{kind, Span{start, end}});
}

void Lexer::report(std::string_view code, std::string_view message, Pos start, Pos end,
                   std::optional<Fix> fix) {
    sink_.report(Diagnostic{std::string(code), Severity::error, std::string(message),
                            Span{start, end}, {}, std::move(fix)});
}

void Lexer::skip_digits() {
    while (is_digit(peek())) {
        ++pos_;
    }
}

void Lexer::skip_ident_chars() {
    while (is_ident_char(peek())) {
        ++pos_;
    }
}

// Standard UTF-8 well-formedness (no overlong forms, no surrogates, at most
// U+10FFFF). An invalid sequence covers the longest well-formed prefix of it.
Lexer::Decoded Lexer::decode(Pos at) const {
    const int lead = static_cast<unsigned char>(text_[at]);
    int need = 0;
    int low = 0x80;
    int high = 0xBF;
    if (lead >= 0xC2 && lead <= 0xDF) {
        need = 1;
    } else if (lead >= 0xE0 && lead <= 0xEF) {
        need = 2;
        low = lead == 0xE0 ? 0xA0 : low;
        high = lead == 0xED ? 0x9F : high;
    } else if (lead >= 0xF0 && lead <= 0xF4) {
        need = 3;
        low = lead == 0xF0 ? 0x90 : low;
        high = lead == 0xF4 ? 0x8F : high;
    } else {
        return Decoded{1, false};
    }
    Pos length = 1;
    for (int k = 0; k < need; ++k) {
        const Pos next = at + length;
        const int byte = next < size_ ? static_cast<unsigned char>(text_[next]) : -1;
        if (byte < low || byte > high) {
            return Decoded{length, false};
        }
        ++length;
        low = 0x80;
        high = 0xBF;
    }
    return Decoded{length, true};
}

void Lexer::check_utf8() {
    bad_.assign(size_, false);
    Pos at = 0;
    while (at < size_) {
        if (static_cast<unsigned char>(text_[at]) < 0x80) {
            ++at;
            continue;
        }
        const Decoded decoded = decode(at);
        if (!decoded.valid) {
            for (Pos k = 0; k < decoded.length; ++k) {
                bad_[at + k] = true;
            }
            report("AZ-E0001", "source is not valid UTF-8", at, at + decoded.length);
        }
        at += decoded.length;
    }
}

std::vector<Token> Lexer::run() {
    check_utf8();
    if (text_.starts_with(kBom)) {
        Fix fix{"delete the byte-order mark", {TextEdit{Span{0, 3}, std::string()}}};
        report("AZ-E0001", "source starts with a byte-order mark", 0, 3, std::move(fix));
        pos_ = 3;
    }
    while (pos_ < size_) {
        step();
    }
    finish();
    return std::move(tokens_);
}

void Lexer::step() {
    const int c = peek();
    if (c == ' ' || c == '\t') {
        ++pos_;
    } else if (c == '\n' || (c == '\r' && peek(1) == '\n')) {
        lex_newline();
    } else if (c == '\r') {
        ++pos_;  // a stray CR is a layout violation (§1.8), not a lexical error
    } else if (c == '/' && peek(1) == '/') {
        lex_comment();
    } else if (c == '"') {
        lex_string();
    } else if (is_digit(c)) {
        lex_number();
    } else if (c == '.' && is_digit(peek(1))) {
        lex_leading_dot_number();
    } else if (is_ident_start(c)) {
        lex_word();
    } else if (c >= 0x80) {
        lex_non_ascii();
    } else {
        lex_symbol();
    }
}

// §1.7: one NL per line end at depth zero; consecutive ones collapse. The NL
// span starts at the CR of a CRLF so LF and CRLF files agree on line/column.
void Lexer::lex_newline() {
    const Pos start = pos_;
    pos_ += peek() == '\r' ? 2 : 1;
    if (depth_ == 0 && (tokens_.empty() || tokens_.back().kind != TokenKind::newline)) {
        emit(TokenKind::newline, start, pos_);
    }
}

// §1.5: `//` runs to the end of the line, not including a CR of CRLF.
void Lexer::lex_comment() {
    pos_ += 2;
    while (true) {
        const int c = peek();
        if (c < 0 || c == '\n' || (c == '\r' && peek(1) == '\n')) {
            break;
        }
        ++pos_;
    }
}

void Lexer::lex_word() {
    const Pos start = pos_;
    skip_ident_chars();
    const std::string_view word = text_.substr(start, pos_ - start);
    if (word == "_") {
        emit(TokenKind::underscore, start, pos_);
        return;
    }
    for (const WordEntry& entry : kKeywords) {
        if (entry.text == word) {
            emit(entry.kind, start, pos_);
            return;
        }
    }
    for (const std::string_view reserved : kReserved) {
        if (reserved == word) {
            // DIAG-1: the message names the word and its kind.
            report("AZ-E0006", "`" + std::string(word) + "` is a reserved word and cannot be a name",
                   start, pos_);
            emit(TokenKind::reserved_word, start, pos_);
            return;
        }
    }
    emit(TokenKind::identifier, start, pos_);
}

// 0x / 0b followed by at least one digit of the base.
bool Lexer::scan_prefixed() {
    const bool hex = peek(1) == 'x';
    pos_ += 2;
    Pos count = 0;
    while (hex ? is_hex(peek()) : is_bin(peek())) {
        ++pos_;
        ++count;
    }
    return count > 0;
}

void Lexer::scan_exponent() {
    if (peek() != 'e' && peek() != 'E') {
        return;
    }
    const Pos digit_at = (peek(1) == '+' || peek(1) == '-') ? 2 : 1;
    if (is_digit(peek(digit_at))) {
        pos_ += digit_at;
        skip_digits();
    }
}

// Decimal INT or FLOAT (§1.4). Returns false for a leading zero or a `.` that
// is followed by neither a digit nor an identifier-start character.
bool Lexer::scan_decimal(bool& is_float) {
    const bool leading_zero = peek() == '0' && is_digit(peek(1));
    skip_digits();
    if (leading_zero) {
        return false;
    }
    if (peek() != '.') {
        return true;
    }
    const int after = peek(1);
    if (is_digit(after)) {
        ++pos_;
        skip_digits();
        is_float = true;
        scan_exponent();
        return true;
    }
    if (is_ident_start(after)) {
        return true;  // `5.to_string`: the INT ends before the `.`
    }
    ++pos_;  // `1.` and `1.)` are malformed
    return false;
}

void Lexer::lex_number() {
    const Pos start = pos_;
    bool is_float = false;
    const bool prefixed = peek() == '0' && (peek(1) == 'x' || peek(1) == 'b');
    bool well_formed = prefixed ? scan_prefixed() : scan_decimal(is_float);
    if (is_ident_char(peek())) {  // `12ab`, `1e5`, `0b102`
        well_formed = false;
        skip_ident_chars();
    }
    emit(is_float ? TokenKind::float_literal : TokenKind::int_literal, start, pos_);
    if (!well_formed) {
        report("AZ-E0005", "malformed numeric literal", start, pos_);
    }
}

// `.5` is always malformed (§1.4).
void Lexer::lex_leading_dot_number() {
    const Pos start = pos_;
    ++pos_;
    skip_digits();
    skip_ident_chars();
    emit(TokenKind::float_literal, start, pos_);
    report("AZ-E0005", "malformed numeric literal", start, pos_);
}

// `\u{` one to six hex digits `}` naming a Unicode scalar value.
void Lexer::scan_unicode_escape(Pos escape_start) {
    if (peek() == '{') {
        ++pos_;
        Pos digits = 0;
        std::uint32_t value = 0;
        while (is_hex(peek())) {
            if (digits < 6) {
                value = value * 16 + static_cast<std::uint32_t>(hex_value(peek()));
            }
            ++digits;
            ++pos_;
        }
        const bool closed = peek() == '}';
        if (closed) {
            ++pos_;
        }
        const bool surrogate = value >= 0xD800 && value <= 0xDFFF;
        if (closed && digits >= 1 && digits <= 6 && value <= 0x10FFFF && !surrogate) {
            return;
        }
    }
    report("AZ-E0004", "invalid escape sequence", escape_start, pos_);
}

// Called with `pos_` just after a backslash inside a string literal.
void Lexer::scan_escape() {
    const Pos escape_start = pos_ - 1;
    const int c = peek();
    if (c < 0 || c == '\n' || c == '\r') {
        report("AZ-E0004", "invalid escape sequence", escape_start, pos_);
    } else if (c == '"' || c == '\\' || c == 'n' || c == 't' || c == 'r' || c == '0') {
        ++pos_;
    } else if (c == 'u') {
        ++pos_;
        scan_unicode_escape(escape_start);
    } else {
        ++pos_;
        while ((peek() & 0xC0) == 0x80) {  // the rest of a multi-byte character
            ++pos_;
        }
        report("AZ-E0004", "invalid escape sequence", escape_start, pos_);
    }
}

// §1.4: a string must close on the line it opens. An unterminated one ends
// before the CR or LF.
void Lexer::lex_string() {
    const Pos start = pos_;
    ++pos_;
    while (true) {
        const int c = peek();
        if (c < 0 || c == '\n' || c == '\r') {
            report("AZ-E0003", "unterminated string literal", start, pos_);
            break;
        }
        ++pos_;
        if (c == '"') {
            break;
        }
        if (c == '\\') {
            scan_escape();
        }
    }
    emit(TokenKind::string_literal, start, pos_);
}

// A well-formed non-ASCII scalar outside strings and comments (§1.1). Bytes
// already reported as invalid UTF-8 are skipped silently.
void Lexer::lex_non_ascii() {
    if (bad_[pos_]) {
        ++pos_;
        return;
    }
    const int lead = peek();
    const Pos length = lead >= 0xF0 ? 4 : (lead >= 0xE0 ? 3 : 2);
    report("AZ-E0002", "character not allowed outside strings and comments", pos_, pos_ + length);
    pos_ += length;
}

void Lexer::forbidden_character() {
    const Pos start = pos_;
    ++pos_;
    std::optional<Fix> fix;
    if (text_[start] == ';') {
        fix = Fix{"delete `;`", {TextEdit{Span{start, pos_}, std::string()}}};
    }
    report("AZ-E0002", "character not allowed outside strings and comments", start, pos_,
           std::move(fix));
}

// Maximal munch over the §1.6 tokens plus the invalid `--`.
void Lexer::lex_symbol() {
    const Pos start = pos_;
    const std::string_view two = text_.substr(pos_, 2);
    for (const WordEntry& entry : kTwoByte) {
        if (entry.text == two) {
            pos_ += 2;
            emit(entry.kind, start, pos_);
            return;
        }
    }
    const char c = text_[pos_];
    for (const WordEntry& entry : kOneByte) {
        if (entry.text[0] == c) {
            ++pos_;
            emit(entry.kind, start, pos_);
            if (entry.kind == TokenKind::lparen || entry.kind == TokenKind::lbracket) {
                ++depth_;
            } else if ((entry.kind == TokenKind::rparen || entry.kind == TokenKind::rbracket) &&
                       depth_ > 0) {
                --depth_;
            }
            return;
        }
    }
    if (kForbiddenAscii.find(c) != std::string_view::npos) {
        forbidden_character();
        return;
    }
    ++pos_;  // a control character: no lexical code, the parser reports it
    emit(TokenKind::invalid, start, pos_);
}

// The last line of a file without a final LF still ends a line.
void Lexer::finish() {
    const bool open_line = size_ > 0 && text_.back() != '\n';
    if (depth_ == 0 && open_line && (tokens_.empty() || tokens_.back().kind != TokenKind::newline)) {
        emit(TokenKind::newline, size_, size_);
    }
    emit(TokenKind::end_of_file, size_, size_);
}

}  // namespace

std::vector<Token> lex(const SourceFile& file, DiagnosticSink& sink) {
    return Lexer(file, sink).run();
}

}  // namespace azri
