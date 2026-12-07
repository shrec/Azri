#pragma once

// Minimal strict JSON (RFC 8259): value, parser and compact writer. A number keeps
// its source text, so it is written back unchanged. Objects keep insertion order
// and refuse duplicate keys when parsed.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace azri {

class Json {
public:
    enum class Kind { null, boolean, number, string, array, object };

    using Array = std::vector<Json>;
    using Member = std::pair<std::string, Json>;
    using Object = std::vector<Member>;

    Json() = default;  // null

    static Json make_null();
    static Json make_bool(bool value);
    // A number written in decimal from an integer.
    static Json make_int(std::int64_t value);
    // `text` must already match the RFC 8259 number grammar (parse_json checks it).
    static Json make_number_text(std::string text);
    static Json make_string(std::string value);
    static Json make_array(Array items = {});
    static Json make_object(Object members = {});

    Kind kind() const { return kind_; }
    bool is_null() const { return kind_ == Kind::null; }
    bool is_bool() const { return kind_ == Kind::boolean; }
    bool is_number() const { return kind_ == Kind::number; }
    bool is_string() const { return kind_ == Kind::string; }
    bool is_array() const { return kind_ == Kind::array; }
    bool is_object() const { return kind_ == Kind::object; }

    std::optional<bool> as_bool() const;
    // The string value, or nullopt when this is not a string.
    std::optional<std::string_view> as_string() const;
    // The exact source text of a number, or nullopt when this is not a number.
    std::optional<std::string_view> as_number_text() const;
    // nullopt for a non-number, a number with a fraction or exponent, or one outside int64.
    std::optional<std::int64_t> as_int64() const;

    // Empty when this is not an array / not an object.
    const Array& items() const { return items_; }
    const Object& members() const { return members_; }

    // The value of the first member named `key`, or nullptr.
    const Json* find(std::string_view key) const;

    // Appends to an array; false (and no change) when this is not an array.
    bool push_back(Json value);
    // Appends a member to an object, or replaces the value of an existing key in
    // place; false (and no change) when this is not an object.
    bool set(std::string key, Json value);

private:
    Kind kind_ = Kind::null;
    bool bool_ = false;
    std::string text_;  // string value or number text
    Array items_;
    Object members_;
};

// Parses exactly one value surrounded by optional whitespace. On failure returns
// nullopt and, when `error` is not null, stores a short message with a byte offset.
std::optional<Json> parse_json(std::string_view text, std::string* error = nullptr);

// Compact, one line, RFC 8259 escapes; non-ASCII UTF-8 is written unescaped.
std::string to_json(const Json& value);

}  // namespace azri
