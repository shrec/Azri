// Tests of the strict JSON value, parser and writer (plan P2a-02).

#include <cstdint>
#include <string>
#include <string_view>

#include <doctest.h>

#include "azri/json.hpp"

namespace {

using azri::Json;

std::string round_trip(std::string_view text) {
    std::string error;
    const auto parsed = azri::parse_json(text, &error);
    REQUIRE_MESSAGE(parsed.has_value(), (std::string(text) + ": " + error));
    return azri::to_json(*parsed);
}

bool rejects(std::string_view text) {
    std::string error;
    const bool refused = !azri::parse_json(text, &error).has_value();
    return refused && !error.empty();
}

}  // namespace

TEST_CASE("json round trip of every value kind") {
    CHECK(round_trip("null") == "null");
    CHECK(round_trip("true") == "true");
    CHECK(round_trip("false") == "false");
    CHECK(round_trip("\"text\"") == "\"text\"");
    CHECK(round_trip("[]") == "[]");
    CHECK(round_trip("{}") == "{}");
    CHECK(round_trip(" \t\r\n{ \"a\" : [ 1 , 2 , { \"b\" : null } ] , \"c\" : \"d\" }\n ") ==
          "{\"a\":[1,2,{\"b\":null}],\"c\":\"d\"}");
}

TEST_CASE("json numbers keep their source text") {
    for (const char* text : {"1", "-0", "1e3", "0.5E-2", "0", "-12.50", "1E+2", "123456789012345678901234567890"}) {
        CHECK(round_trip(text) == text);
    }
    CHECK(azri::to_json(Json::make_int(-42)) == "-42");
    CHECK(azri::to_json(Json::make_int(INT64_MIN)) == "-9223372036854775808");
}

TEST_CASE("json as_int64") {
    CHECK(azri::parse_json("42")->as_int64() == 42);
    CHECK(azri::parse_json("-0")->as_int64() == 0);
    CHECK(azri::parse_json("9223372036854775807")->as_int64() == INT64_MAX);
    CHECK(azri::parse_json("-9223372036854775808")->as_int64() == INT64_MIN);
    CHECK_FALSE(azri::parse_json("9223372036854775808")->as_int64().has_value());
    CHECK_FALSE(azri::parse_json("-9223372036854775809")->as_int64().has_value());
    CHECK_FALSE(azri::parse_json("1.5")->as_int64().has_value());
    CHECK_FALSE(azri::parse_json("1e3")->as_int64().has_value());
    CHECK_FALSE(azri::parse_json("\"1\"")->as_int64().has_value());
    CHECK_FALSE(azri::parse_json("true")->as_int64().has_value());
}

TEST_CASE("json decodes escapes, accents and surrogate pairs to UTF-8") {
    CHECK(azri::parse_json("\"\\u00e9\"")->as_string() == "\xC3\xA9");
    CHECK(azri::parse_json("\"\xC3\xA9\"")->as_string() == "\xC3\xA9");
    CHECK(azri::parse_json("\"\\uD83D\\uDE00\"")->as_string() == "\xF0\x9F\x98\x80");
    CHECK(azri::parse_json("\"\\u20AC\"")->as_string() == "\xE2\x82\xAC");
    CHECK(azri::parse_json("\"a\\/b\\n\\t\\\"\\\\\"")->as_string() == "a/b\n\t\"\\");
    CHECK(azri::parse_json("\"\\u0000\"")->as_string() == std::string_view("\0", 1));
    CHECK(azri::to_json(Json::make_string("\xC3\xA9\xF0\x9F\x98\x80")) == "\"\xC3\xA9\xF0\x9F\x98\x80\"");
}

TEST_CASE("json writer escapes quotes, backslashes and control characters") {
    const std::string text = std::string("a\"b\\c\n\r\t\b\f") + '\x01' + '\x1f' + "z";
    const std::string out = azri::to_json(Json::make_string(text));
    CHECK(out == "\"a\\\"b\\\\c\\n\\r\\t\\b\\f\\u0001\\u001fz\"");
    CHECK(out.find('\n') == std::string::npos);
    CHECK(azri::parse_json(out)->as_string() == text);

    Json object = Json::make_object();
    object.set("k\n", Json::make_string("v\n"));
    CHECK(azri::to_json(object).find('\n') == std::string::npos);
}

TEST_CASE("json objects keep insertion order and refuse duplicate keys") {
    const auto parsed = azri::parse_json("{\"z\":1,\"a\":2,\"m\":3}");
    REQUIRE(parsed.has_value());
    REQUIRE(parsed->members().size() == 3);
    CHECK(parsed->members()[0].first == "z");
    CHECK(parsed->members()[1].first == "a");
    CHECK(parsed->members()[2].first == "m");
    CHECK(azri::to_json(*parsed) == "{\"z\":1,\"a\":2,\"m\":3}");
    CHECK(rejects("{\"a\":1,\"a\":2}"));
    CHECK(rejects("{\"a\":1,\"b\":2,\"a\":3}"));
}

TEST_CASE("json accessors and construction") {
    Json object = Json::make_object();
    CHECK(object.is_object());
    CHECK(object.set("name", Json::make_string("azri")));
    CHECK(object.set("ok", Json::make_bool(true)));
    CHECK(object.set("n", Json::make_int(7)));
    Json list = Json::make_array();
    CHECK(list.push_back(Json::make_int(1)));
    CHECK(list.push_back(Json()));
    CHECK(object.set("list", list));
    CHECK(object.set("name", Json::make_string("other")));  // replaces in place

    CHECK(azri::to_json(object) == "{\"name\":\"other\",\"ok\":true,\"n\":7,\"list\":[1,null]}");
    REQUIRE(object.find("ok") != nullptr);
    CHECK(object.find("ok")->as_bool() == true);
    CHECK(object.find("n")->as_int64() == 7);
    CHECK(object.find("list")->items().size() == 2);
    CHECK(object.find("list")->items()[1].is_null());
    CHECK(object.find("missing") == nullptr);

    CHECK_FALSE(list.set("k", Json()));
    CHECK_FALSE(object.push_back(Json()));
    CHECK_FALSE(Json::make_string("s").as_bool().has_value());
    CHECK_FALSE(Json::make_bool(false).as_string().has_value());
    CHECK(Json::make_bool(false).as_bool() == false);
    CHECK(Json::make_null().kind() == Json::Kind::null);
    CHECK(Json::make_number_text("1e3").as_number_text() == "1e3");
    CHECK(Json::make_array({Json::make_bool(true)}).items().size() == 1);
    CHECK(Json::make_object({{"a", Json()}}).find("a") != nullptr);
}

TEST_CASE("json rejects what RFC 8259 forbids") {
    CHECK(rejects(""));
    CHECK(rejects("   "));
    CHECK(rejects("[1,]"));
    CHECK(rejects("{\"a\":1,}"));
    CHECK(rejects("[,1]"));
    CHECK(rejects("{'a':1}"));
    CHECK(rejects("['a']"));
    CHECK(rejects("[1] // c"));
    CHECK(rejects("/* c */ [1]"));
    CHECK(rejects("01"));
    CHECK(rejects("-01"));
    CHECK(rejects("+1"));
    CHECK(rejects(".5"));
    CHECK(rejects("1."));
    CHECK(rejects("1e"));
    CHECK(rejects("-"));
    CHECK(rejects("NaN"));
    CHECK(rejects("Infinity"));
    CHECK(rejects("-Infinity"));
    CHECK(rejects("tru"));
    CHECK(rejects("nulll"));
    CHECK(rejects("1 2"));
    CHECK(rejects("[1 2]"));
    CHECK(rejects("{\"a\" 1}"));
    CHECK(rejects("{1:2}"));
    CHECK(rejects("\"abc"));
    CHECK(rejects("[1"));
    CHECK(rejects("{\"a\":1"));
    CHECK(rejects("\"\\x\""));
    CHECK(rejects("\"\\u12\""));
    CHECK(rejects("\"\\u12G4\""));
    CHECK(rejects("\xEF\xBB\xBF[]"));
}

TEST_CASE("json rejects control characters inside strings") {
    CHECK(rejects(std::string("\"a\nb\"")));
    CHECK(rejects(std::string("\"a\tb\"")));
    CHECK(rejects(std::string("\"a\x01") + "b\""));
    CHECK(rejects(std::string("\"a") + '\0' + "b\""));
    CHECK(azri::parse_json("\"a\x7f\"").has_value());
}

TEST_CASE("json rejects invalid UTF-8") {
    CHECK(rejects("\"\x80\""));
    CHECK(rejects("\"\xC0\x80\""));
    CHECK(rejects("\"\xC3\""));
    CHECK(rejects("\"\xE0\x80\x80\""));
    CHECK(rejects("\"\xED\xA0\x80\""));
    CHECK(rejects("\"\xF4\x90\x80\x80\""));
    CHECK(rejects("\"\xFF\""));
    CHECK(rejects("\xC3\xA9"));
}

TEST_CASE("json rejects lone and mis-ordered surrogates") {
    CHECK(rejects("\"\\uD800\""));
    CHECK(rejects("\"\\uD800x\""));
    CHECK(rejects("\"\\uDC00\""));
    CHECK(rejects("\"\\uDE00\\uD83D\""));
    CHECK(rejects("\"\\uD83D\\u0041\""));
    CHECK(rejects("\"\\uD83D\\uD83D\""));
}

TEST_CASE("json nesting limit is 64") {
    const auto nested = [](int depth) {
        return std::string(static_cast<std::size_t>(depth), '[') +
               std::string(static_cast<std::size_t>(depth), ']');
    };
    CHECK(azri::parse_json(nested(64)).has_value());
    CHECK(rejects(nested(65)));
    CHECK(rejects(nested(1000)));
    std::string objects;
    for (int i = 0; i < 65; ++i) {
        objects += "{\"a\":";
    }
    objects += "1" + std::string(65, '}');
    CHECK(rejects(objects));
}

TEST_CASE("json error is optional and short") {
    CHECK_FALSE(azri::parse_json("[1,]").has_value());
    std::string error;
    CHECK_FALSE(azri::parse_json("[1,]", &error).has_value());
    CHECK_FALSE(error.empty());
    CHECK(error.size() < 80);
}
