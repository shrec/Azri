#include "azri/json.hpp"

#include <charconv>
#include <system_error>

namespace azri {

namespace {

constexpr int kMaxDepth = 64;

bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

unsigned byte_of(char c) {
    return static_cast<unsigned char>(c);
}

// Length of the well-formed UTF-8 sequence starting at `i` (lead byte >= 0x80),
// or 0 when it is overlong, a surrogate, above U+10FFFF or truncated.
std::size_t utf8_length(std::string_view text, std::size_t i) {
    const unsigned lead = byte_of(text[i]);
    const auto cont = [&](std::size_t k, unsigned lo, unsigned hi) {
        if (i + k >= text.size()) {
            return false;
        }
        const unsigned b = byte_of(text[i + k]);
        return b >= lo && b <= hi;
    };
    if (lead >= 0xC2 && lead <= 0xDF) {
        return cont(1, 0x80, 0xBF) ? 2 : 0;
    }
    if (lead >= 0xE0 && lead <= 0xEF) {
        const unsigned lo = lead == 0xE0 ? 0xA0 : 0x80;
        const unsigned hi = lead == 0xED ? 0x9F : 0xBF;
        return cont(1, lo, hi) && cont(2, 0x80, 0xBF) ? 3 : 0;
    }
    if (lead >= 0xF0 && lead <= 0xF4) {
        const unsigned lo = lead == 0xF0 ? 0x90 : 0x80;
        const unsigned hi = lead == 0xF4 ? 0x8F : 0xBF;
        return cont(1, lo, hi) && cont(2, 0x80, 0xBF) && cont(3, 0x80, 0xBF) ? 4 : 0;
    }
    return 0;
}

void append_utf8(std::string& out, unsigned cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

class Parser {
public:
    explicit Parser(std::string_view text) : text_(text) {}

    std::optional<Json> run(std::string* error) {
        Json result;
        skip_ws();
        bool ok = value(result, 0);
        if (ok) {
            skip_ws();
            if (pos_ != text_.size()) {
                ok = fail("unexpected trailing data");
            }
        }
        if (!ok) {
            if (error != nullptr) {
                *error = error_;
            }
            return std::nullopt;
        }
        return result;
    }

private:
    bool fail(const char* message) {
        if (error_.empty()) {
            error_ = std::string(message) + " at offset " + std::to_string(pos_);
        }
        return false;
    }

    bool at_end() const { return pos_ >= text_.size(); }

    void skip_ws() {
        while (!at_end()) {
            const char c = text_[pos_];
            if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
                break;
            }
            ++pos_;
        }
    }

    bool literal(std::string_view word) {
        if (text_.substr(pos_, word.size()) != word) {
            return fail("invalid literal");
        }
        pos_ += word.size();
        return true;
    }

    bool value(Json& out, int depth) {
        if (at_end()) {
            return fail("unexpected end of input");
        }
        const char c = text_[pos_];
        if (c == '{') {
            return object(out, depth + 1);
        }
        if (c == '[') {
            return array(out, depth + 1);
        }
        if (c == '"') {
            std::string s;
            if (!string_token(s)) {
                return false;
            }
            out = Json::make_string(std::move(s));
            return true;
        }
        if (c == 't' || c == 'f' || c == 'n') {
            const std::string_view word = c == 't' ? "true" : (c == 'f' ? "false" : "null");
            if (!literal(word)) {
                return false;
            }
            out = c == 'n' ? Json::make_null() : Json::make_bool(c == 't');
            return true;
        }
        if (c == '-' || is_digit(c)) {
            return number(out);
        }
        return fail("unexpected character");
    }

    bool digits() {
        if (at_end() || !is_digit(text_[pos_])) {
            return fail("invalid number");
        }
        while (!at_end() && is_digit(text_[pos_])) {
            ++pos_;
        }
        return true;
    }

    // -? (0 | [1-9][0-9]*) (. [0-9]+)? ([eE] [+-]? [0-9]+)?
    bool number(Json& out) {
        const std::size_t start = pos_;
        if (text_[pos_] == '-') {
            ++pos_;
        }
        if (!at_end() && text_[pos_] == '0') {
            ++pos_;
        } else if (!digits()) {
            return false;
        }
        if (!at_end() && text_[pos_] == '.') {
            ++pos_;
            if (!digits()) {
                return false;
            }
        }
        if (!at_end() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
            ++pos_;
            if (!at_end() && (text_[pos_] == '+' || text_[pos_] == '-')) {
                ++pos_;
            }
            if (!digits()) {
                return false;
            }
        }
        out = Json::make_number_text(std::string(text_.substr(start, pos_ - start)));
        return true;
    }

    bool hex4(unsigned& out) {
        if (pos_ + 4 > text_.size()) {
            return fail("invalid \\u escape");
        }
        unsigned value = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = text_[pos_ + static_cast<std::size_t>(i)];
            unsigned digit = 0;
            if (is_digit(c)) {
                digit = static_cast<unsigned>(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                digit = static_cast<unsigned>(c - 'a') + 10;
            } else if (c >= 'A' && c <= 'F') {
                digit = static_cast<unsigned>(c - 'A') + 10;
            } else {
                return fail("invalid \\u escape");
            }
            value = value * 16 + digit;
        }
        pos_ += 4;
        out = value;
        return true;
    }

    // Reads the code point after "\u" (pos_ is past the 'u'), joining a surrogate pair.
    bool unicode_escape(std::string& out) {
        unsigned cp = 0;
        if (!hex4(cp)) {
            return false;
        }
        if (cp >= 0xDC00 && cp <= 0xDFFF) {
            return fail("lone low surrogate");
        }
        if (cp >= 0xD800 && cp <= 0xDBFF) {
            if (text_.substr(pos_, 2) != "\\u") {
                return fail("lone high surrogate");
            }
            pos_ += 2;
            unsigned low = 0;
            if (!hex4(low)) {
                return false;
            }
            if (low < 0xDC00 || low > 0xDFFF) {
                return fail("invalid surrogate pair");
            }
            cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
        }
        append_utf8(out, cp);
        return true;
    }

    bool escape(std::string& out) {
        ++pos_;  // the backslash
        if (at_end()) {
            return fail("unterminated string");
        }
        const char c = text_[pos_++];
        switch (c) {
            case '"': out += '"'; return true;
            case '\\': out += '\\'; return true;
            case '/': out += '/'; return true;
            case 'b': out += '\b'; return true;
            case 'f': out += '\f'; return true;
            case 'n': out += '\n'; return true;
            case 'r': out += '\r'; return true;
            case 't': out += '\t'; return true;
            case 'u': return unicode_escape(out);
            default: --pos_; return fail("invalid escape");
        }
    }

    bool string_token(std::string& out) {
        ++pos_;  // the opening quote
        while (!at_end()) {
            const char c = text_[pos_];
            if (c == '"') {
                ++pos_;
                return true;
            }
            if (c == '\\') {
                if (!escape(out)) {
                    return false;
                }
            } else if (byte_of(c) < 0x20) {
                return fail("control character in string");
            } else if (byte_of(c) < 0x80) {
                out += c;
                ++pos_;
            } else {
                const std::size_t length = utf8_length(text_, pos_);
                if (length == 0) {
                    return fail("invalid UTF-8");
                }
                out.append(text_.substr(pos_, length));
                pos_ += length;
            }
        }
        return fail("unterminated string");
    }

    bool array(Json& out, int depth) {
        if (depth > kMaxDepth) {
            return fail("nesting too deep");
        }
        ++pos_;
        Json::Array items;
        skip_ws();
        if (!at_end() && text_[pos_] == ']') {
            ++pos_;
            out = Json::make_array(std::move(items));
            return true;
        }
        while (true) {
            Json item;
            if (!value(item, depth)) {
                return false;
            }
            items.push_back(std::move(item));
            skip_ws();
            if (!at_end() && text_[pos_] == ',') {
                ++pos_;
                skip_ws();
                continue;
            }
            if (!at_end() && text_[pos_] == ']') {
                ++pos_;
                break;
            }
            return fail("expected ',' or ']'");
        }
        out = Json::make_array(std::move(items));
        return true;
    }

    bool object(Json& out, int depth) {
        if (depth > kMaxDepth) {
            return fail("nesting too deep");
        }
        ++pos_;
        Json result = Json::make_object();
        skip_ws();
        if (!at_end() && text_[pos_] == '}') {
            ++pos_;
            out = std::move(result);
            return true;
        }
        while (true) {
            if (at_end() || text_[pos_] != '"') {
                return fail("expected string key");
            }
            std::string key;
            if (!string_token(key)) {
                return false;
            }
            if (result.find(key) != nullptr) {
                return fail("duplicate key");
            }
            skip_ws();
            if (at_end() || text_[pos_] != ':') {
                return fail("expected ':'");
            }
            ++pos_;
            skip_ws();
            Json member;
            if (!value(member, depth)) {
                return false;
            }
            result.set(std::move(key), std::move(member));
            skip_ws();
            if (!at_end() && text_[pos_] == ',') {
                ++pos_;
                skip_ws();
                continue;
            }
            if (!at_end() && text_[pos_] == '}') {
                ++pos_;
                break;
            }
            return fail("expected ',' or '}'");
        }
        out = std::move(result);
        return true;
    }

    std::string_view text_;
    std::size_t pos_ = 0;
    std::string error_;
};

void write_string(std::string& out, std::string_view text) {
    static constexpr char kHex[] = "0123456789abcdef";
    out += '"';
    for (const char ch : text) {
        const unsigned byte = byte_of(ch);
        switch (ch) {
            case '"': out += "\\\""; continue;
            case '\\': out += "\\\\"; continue;
            case '\n': out += "\\n"; continue;
            case '\r': out += "\\r"; continue;
            case '\t': out += "\\t"; continue;
            case '\b': out += "\\b"; continue;
            case '\f': out += "\\f"; continue;
            default: break;
        }
        if (byte < 0x20) {
            out += "\\u00";
            out += kHex[byte >> 4];
            out += kHex[byte & 0x0F];
        } else {
            out += ch;
        }
    }
    out += '"';
}

void write_value(std::string& out, const Json& value) {
    switch (value.kind()) {
        case Json::Kind::null:
            out += "null";
            return;
        case Json::Kind::boolean:
            out += value.as_bool().value_or(false) ? "true" : "false";
            return;
        case Json::Kind::number:
            out += value.as_number_text().value_or("0");
            return;
        case Json::Kind::string:
            write_string(out, value.as_string().value_or(""));
            return;
        case Json::Kind::array: {
            out += '[';
            bool first = true;
            for (const Json& item : value.items()) {
                if (!first) {
                    out += ',';
                }
                first = false;
                write_value(out, item);
            }
            out += ']';
            return;
        }
        case Json::Kind::object: {
            out += '{';
            bool first = true;
            for (const Json::Member& member : value.members()) {
                if (!first) {
                    out += ',';
                }
                first = false;
                write_string(out, member.first);
                out += ':';
                write_value(out, member.second);
            }
            out += '}';
            return;
        }
    }
}

}  // namespace

Json Json::make_null() {
    return Json();
}

Json Json::make_bool(bool value) {
    Json json;
    json.kind_ = Kind::boolean;
    json.bool_ = value;
    return json;
}

Json Json::make_int(std::int64_t value) {
    return make_number_text(std::to_string(value));
}

Json Json::make_number_text(std::string text) {
    Json json;
    json.kind_ = Kind::number;
    json.text_ = std::move(text);
    return json;
}

Json Json::make_string(std::string value) {
    Json json;
    json.kind_ = Kind::string;
    json.text_ = std::move(value);
    return json;
}

Json Json::make_array(Array items) {
    Json json;
    json.kind_ = Kind::array;
    json.items_ = std::move(items);
    return json;
}

Json Json::make_object(Object members) {
    Json json;
    json.kind_ = Kind::object;
    json.members_ = std::move(members);
    return json;
}

std::optional<bool> Json::as_bool() const {
    if (kind_ != Kind::boolean) {
        return std::nullopt;
    }
    return bool_;
}

std::optional<std::string_view> Json::as_string() const {
    if (kind_ != Kind::string) {
        return std::nullopt;
    }
    return std::string_view(text_);
}

std::optional<std::string_view> Json::as_number_text() const {
    if (kind_ != Kind::number) {
        return std::nullopt;
    }
    return std::string_view(text_);
}

std::optional<std::int64_t> Json::as_int64() const {
    if (kind_ != Kind::number) {
        return std::nullopt;
    }
    const std::size_t first = (!text_.empty() && text_[0] == '-') ? 1 : 0;
    if (first == text_.size()) {
        return std::nullopt;
    }
    for (std::size_t i = first; i < text_.size(); ++i) {
        if (!is_digit(text_[i])) {
            return std::nullopt;
        }
    }
    std::int64_t value = 0;
    const char* end = text_.data() + text_.size();
    const auto result = std::from_chars(text_.data(), end, value);
    if (result.ec != std::errc() || result.ptr != end) {
        return std::nullopt;
    }
    return value;
}

const Json* Json::find(std::string_view key) const {
    for (const Member& member : members_) {
        if (member.first == key) {
            return &member.second;
        }
    }
    return nullptr;
}

bool Json::push_back(Json value) {
    if (kind_ != Kind::array) {
        return false;
    }
    items_.push_back(std::move(value));
    return true;
}

bool Json::set(std::string key, Json value) {
    if (kind_ != Kind::object) {
        return false;
    }
    for (Member& member : members_) {
        if (member.first == key) {
            member.second = std::move(value);
            return true;
        }
    }
    members_.emplace_back(std::move(key), std::move(value));
    return true;
}

std::optional<Json> parse_json(std::string_view text, std::string* error) {
    return Parser(text).run(error);
}

std::string to_json(const Json& value) {
    std::string out;
    write_value(out, value);
    return out;
}

}  // namespace azri
