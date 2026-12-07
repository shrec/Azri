// Tests of the case files of the AI benchmark (bench/ai/cases.hpp): the strict
// parse and the CRLF normalization of program stdout.

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <doctest.h>

#include "ai/cases.hpp"

namespace {

using azri::ai::Case;
using azri::ai::normalize_newlines;
using azri::ai::parse_cases;

// The parse error of `json`, which must be rejected.
std::string rejected(std::string_view json) {
    std::string error;
    const std::optional<std::vector<Case>> cases = parse_cases(json, &error);
    CHECK_FALSE(cases.has_value());
    CHECK_FALSE(error.empty());
    return error;
}

// One case object with `files` and `exit` spliced in.
std::string one_case(std::string_view files, std::string_view exit = "0") {
    return R"([{"name":"a","args":[],"files":)" + std::string(files) + R"(,"stdout":"","exit":)" +
           std::string(exit) + "}]";
}

}  // namespace

TEST_CASE("parse_cases reads every field of a valid case file") {
    std::string error;
    const std::optional<std::vector<Case>> cases = parse_cases(
        R"([{"name":"sum","args":["add","two words"],"files":{"in.txt":"1\n2\n","b":""},)"
        R"("stdout":"3\n","exit":0},)"
        R"({"name":"fails","args":[],"files":{},"stdout":"","exit":-2}])",
        &error);
    REQUIRE_MESSAGE(cases.has_value(), error);
    REQUIRE(cases->size() == 2);
    const Case& first = cases->front();
    CHECK(first.name == "sum");
    CHECK(first.args == std::vector<std::string>{"add", "two words"});
    REQUIRE(first.files.size() == 2);
    CHECK(first.files[0] == std::pair<std::string, std::string>{"in.txt", "1\n2\n"});
    CHECK(first.files[1] == std::pair<std::string, std::string>{"b", ""});
    CHECK(first.stdout_text == "3\n");
    CHECK(first.exit_code == 0);
    CHECK(cases->back().exit_code == -2);
    CHECK(parse_cases("[]", &error)->empty());
}

TEST_CASE("parse_cases rejects what is not an array of case objects") {
    CHECK(rejected("[").find("invalid JSON") != std::string::npos);
    CHECK(rejected("{}") == "a case file must be a JSON array");
    CHECK(rejected("[1]") == "case 1: not an object");
}

TEST_CASE("parse_cases needs exactly the five keys with their types") {
    CHECK(rejected(R"([{"args":[],"files":{},"stdout":"","exit":0}])") ==
          "case 1: name must be a non-empty string");
    CHECK(rejected(R"([{"name":"","args":[],"files":{},"stdout":"","exit":0}])") ==
          "case 1: name must be a non-empty string");
    CHECK(rejected(R"([{"name":"a","args":["x",1],"files":{},"stdout":"","exit":0}])") ==
          "case 1 'a': args must be an array of strings");
    CHECK(rejected(R"([{"name":"a","args":[],"stdout":"","exit":0}])").find("files") !=
          std::string::npos);
    CHECK(rejected(R"([{"name":"a","args":[],"files":{},"exit":0}])") ==
          "case 1 'a': stdout must be a string");
    CHECK(rejected(R"([{"name":"a","args":[],"files":{},"stdout":""}])") ==
          "case 1 'a': exit must be an integer");
    CHECK(rejected(R"([{"name":"a","args":[],"files":{},"stdout":"","exit":0,"extra":1}])") ==
          "case 1: unknown key 'extra'");
    CHECK(rejected(one_case(R"({"f":1})")) == "case 1 'a': file 'f' must be a string");
    CHECK(rejected(one_case("{}", "1.5")) == "case 1 'a': exit must be an integer");
    CHECK(rejected(one_case("{}", "4294967296")) == "case 1 'a': exit must be an integer");
}

TEST_CASE("parse_cases rejects duplicate names, file names that are not plain, and CR in stdout") {
    const std::string twice = R"([{"name":"a","args":[],"files":{},"stdout":"","exit":0},)"
                              R"({"name":"a","args":[],"files":{},"stdout":"","exit":1}])";
    CHECK(rejected(twice) == "case 2 'a': duplicate name");
    for (const char* name : {"", "a/b", "a\\\\b", "c:x", "..", "a..b"}) {
        CAPTURE(name);
        const std::string files = std::string(R"({")") + name + R"(":"text"})";
        CHECK(rejected(one_case(files)).find("is not plain") != std::string::npos);
    }
    CHECK(rejected(R"([{"name":"a","args":[],"files":{},"stdout":"x\r\n","exit":0}])") ==
          "case 1 'a': stdout must not contain \\r");
    std::string error;
    CHECK(parse_cases(one_case(R"({"a.b":"","name-1_2.txt":""})"), &error).has_value());
}

TEST_CASE("normalize_newlines replaces every CRLF by LF and keeps a lone CR") {
    CHECK(normalize_newlines("a\r\nb\r\n") == "a\nb\n");
    CHECK(normalize_newlines("a\nb") == "a\nb");
    CHECK(normalize_newlines("a\rb\r") == "a\rb\r");
    CHECK(normalize_newlines("\r\r\n") == "\r\n");
    CHECK(normalize_newlines("") == "");
}
