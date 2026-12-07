// Tests of the MCP JSON-RPC stdio loop, driven through string streams (plan P2a-04).

#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <doctest.h>

#include "azri/json.hpp"
#include "azri/mcp.hpp"

namespace {

using azri::Json;
using azri::ToolResult;
using azri::ToolSpec;

constexpr const char* kEchoSchema =
    R"({"type":"object","properties":{"file":{"type":"string"},"op":{"type":"string","enum":["read","write"]},"args":{"type":"array","items":{"type":"string"}}},"required":["file"],"additionalProperties":false})";
constexpr const char* kBoomSchema = R"({"type":"object","additionalProperties":false})";

struct Served {
    int code = -1;
    std::vector<std::string> lines;
};

Json schema(const char* text) {
    const auto parsed = azri::parse_json(text);
    REQUIRE_MESSAGE(parsed.has_value(), (std::string("bad test schema: ") + text));
    return *parsed;
}

std::vector<ToolSpec> tools() {
    std::vector<ToolSpec> specs;
    specs.push_back({"echo", "Echo a file.", schema(kEchoSchema), [](const Json& arguments) {
                         const auto file = arguments.find("file")->as_string();
                         return ToolResult{false, "echo:" + std::string(*file)};
                     }});
    specs.push_back({"boom", "Always throws.", schema(kBoomSchema),
                     [](const Json&) -> ToolResult { throw std::runtime_error("kaboom"); }});
    return specs;
}

Served serve(std::string_view input, std::function<void(std::string_view)> on_initialize = {}) {
    std::istringstream in{std::string(input)};
    std::ostringstream out;
    Served served;
    served.code = azri::serve_mcp(in, out, tools(), azri::ServerInfo{"azri", "0.2.0"}, std::move(on_initialize));
    std::istringstream replies(out.str());
    std::string line;
    while (std::getline(replies, line)) served.lines.push_back(line);
    for (const std::string& reply : served.lines) CHECK(reply.find('\r') == std::string::npos);
    CHECK((out.str().empty() || out.str().back() == '\n'));
    return served;
}

// The single reply line to `input`.
std::string one(std::string_view input) {
    const Served served = serve(input);
    CHECK(served.code == 0);
    REQUIRE_MESSAGE(served.lines.size() == 1,
                    ("expected one reply line, got " + std::to_string(served.lines.size())));
    return served.lines[0];
}

std::string error_line(std::string_view id, int code, std::string_view message) {
    return "{\"jsonrpc\":\"2.0\",\"id\":" + std::string(id) + ",\"error\":{\"code\":" + std::to_string(code) +
           ",\"message\":" + azri::to_json(Json::make_string(std::string(message))) + "}}";
}

std::string tool_line(std::string_view id, bool is_error, std::string_view text) {
    return "{\"jsonrpc\":\"2.0\",\"id\":" + std::string(id) +
           ",\"result\":{\"content\":[{\"type\":\"text\",\"text\":\"" + std::string(text) +
           "\"}],\"isError\":" + (is_error ? "true" : "false") + "}}";
}

std::string call(std::string_view arguments_json) {
    return R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"echo","arguments":)" +
           std::string(arguments_json) + "}}";
}

}  // namespace

TEST_CASE("mcp parse error answers -32700 with id null") {
    const std::string input = "{\"jsonrpc\":";
    std::string detail;
    REQUIRE(!azri::parse_json(input, &detail).has_value());
    CHECK(one(input) == error_line("null", -32700, "parse error: " + detail));
}

TEST_CASE("mcp a batch and a non-object message get -32600") {
    CHECK(one(R"([{"jsonrpc":"2.0","id":1,"method":"ping"}])") ==
          error_line("null", -32600, "invalid request: batches are not supported"));
    CHECK(one("42") == error_line("null", -32600, "invalid request: message must be an object"));
    CHECK(one("\"ping\"") == error_line("null", -32600, "invalid request: message must be an object"));
}

TEST_CASE("mcp missing or wrong jsonrpc gets -32600") {
    CHECK(one(R"({"id":1,"method":"ping"})") == error_line("1", -32600, "invalid request: jsonrpc must be 2.0"));
    CHECK(one(R"({"jsonrpc":"1.0","id":2,"method":"ping"})") ==
          error_line("2", -32600, "invalid request: jsonrpc must be 2.0"));
    CHECK(one(R"({"jsonrpc":2,"id":3,"method":"ping"})") ==
          error_line("3", -32600, "invalid request: jsonrpc must be 2.0"));
}

TEST_CASE("mcp a non-string method gets -32600") {
    CHECK(one(R"({"jsonrpc":"2.0","id":1,"method":5})") ==
          error_line("1", -32600, "invalid request: method must be a string"));
    CHECK(one(R"({"jsonrpc":"2.0","id":"x"})") ==
          error_line("\"x\"", -32600, "invalid request: method must be a string"));
}

TEST_CASE("mcp an unknown method gets -32601") {
    CHECK(one(R"({"jsonrpc":"2.0","id":7,"method":"resources/list"})") ==
          error_line("7", -32601, "method not found: resources/list"));
}

TEST_CASE("mcp a notification gets no reply") {
    const Served served = serve(
        "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}\n"
        "{\"jsonrpc\":\"2.0\",\"method\":\"nobody/knows\"}\n"
        "{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"ping\"}\n");
    CHECK(served.code == 0);
    REQUIRE(served.lines.size() == 1);
    CHECK(served.lines[0] == R"({"jsonrpc":"2.0","id":9,"result":{}})");
}

TEST_CASE("mcp initialize echoes a known protocol version") {
    for (const char* version : {"2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"}) {
        const std::string request = std::string(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":")") +
                                    version + R"(","capabilities":{},"clientInfo":{"name":"host","version":"1"}}})";
        const std::string expected = std::string(R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":")") + version +
                                     R"(","capabilities":{"tools":{}},"serverInfo":{"name":"azri","version":"0.2.0"}}})";
        CHECK(one(request) == expected);
    }
}

TEST_CASE("mcp initialize answers 2025-11-25 for an unknown or missing version") {
    const std::string expected =
        R"({"jsonrpc":"2.0","id":"a","result":{"protocolVersion":"2025-11-25","capabilities":{"tools":{}},"serverInfo":{"name":"azri","version":"0.2.0"}}})";
    CHECK(one(R"({"jsonrpc":"2.0","id":"a","method":"initialize","params":{"protocolVersion":"1999-01-01"}})") == expected);
    CHECK(one(R"({"jsonrpc":"2.0","id":"a","method":"initialize","params":{"protocolVersion":7}})") == expected);
    CHECK(one(R"({"jsonrpc":"2.0","id":"a","method":"initialize"})") == expected);
}

TEST_CASE("mcp on_initialize receives clientInfo.name or an empty string") {
    std::vector<std::string> names;
    const auto record = [&names](std::string_view name) { names.emplace_back(name); };
    const Served served = serve(
        "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\"}\n"
        "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"initialize\",\"params\":{\"clientInfo\":{\"name\":\"claude-code\"}}}\n"
        "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"initialize\",\"params\":{}}\n",
        record);
    CHECK(served.code == 0);
    CHECK(served.lines.size() == 3);
    REQUIRE(names.size() == 2);
    CHECK(names[0] == "claude-code");
    CHECK(names[1].empty());
}

TEST_CASE("mcp ping answers an empty object") {
    CHECK(one(R"({"jsonrpc":"2.0","id":"p","method":"ping"})") == R"({"jsonrpc":"2.0","id":"p","result":{}})");
}

TEST_CASE("mcp tools/list returns name, description and inputSchema of every spec") {
    const std::string expected = std::string(R"({"jsonrpc":"2.0","id":2,"result":{"tools":[)") +
                                 R"({"name":"echo","description":"Echo a file.","inputSchema":)" + kEchoSchema + "}," +
                                 R"({"name":"boom","description":"Always throws.","inputSchema":)" + kBoomSchema +
                                 "}]}}";
    CHECK(one(R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})") == expected);
}

TEST_CASE("mcp tools/call runs the handler") {
    CHECK(one(call(R"({"file":"a.azr"})")) == tool_line("1", false, "echo:a.azr"));
    CHECK(one(call(R"({"file":"a.azr","op":"read","args":["x","y"]})")) == tool_line("1", false, "echo:a.azr"));
    CHECK(one(R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"boom"}})") ==
          tool_line("1", true, "tool failed: kaboom"));
}

TEST_CASE("mcp tools/call with an unknown tool or non-object arguments gets -32602") {
    CHECK(one(R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"nope","arguments":{}}})") ==
          error_line("1", -32602, "unknown tool: nope"));
    CHECK(one(call("[1]")) == error_line("1", -32602, "invalid params: arguments must be an object"));
    CHECK(one(call("\"file\"")) == error_line("1", -32602, "invalid params: arguments must be an object"));
    CHECK(one(R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"arguments":{}}})") ==
          error_line("1", -32602, "invalid params: name must be a string"));
    CHECK(one(R"({"jsonrpc":"2.0","id":1,"method":"tools/call"})") ==
          error_line("1", -32602, "invalid params: object expected"));
}

TEST_CASE("mcp argument validation: a missing required key") {
    CHECK(one(call("{}")) == tool_line("1", true, "invalid arguments: missing required argument file"));
}

TEST_CASE("mcp argument validation: a wrong type") {
    CHECK(one(call(R"({"file":5})")) == tool_line("1", true, "invalid arguments: argument file must be a string"));
    CHECK(one(call(R"({"file":"a","args":[1]})")) ==
          tool_line("1", true, "invalid arguments: argument args must be an array of strings"));
    CHECK(one(call(R"({"file":"a","args":"x"})")) ==
          tool_line("1", true, "invalid arguments: argument args must be an array of strings"));
}

TEST_CASE("mcp argument validation: a value outside the enum") {
    CHECK(one(call(R"({"file":"a","op":"delete"})")) ==
          tool_line("1", true, "invalid arguments: argument op must be one of read, write"));
}

TEST_CASE("mcp argument validation: an unknown key") {
    CHECK(one(call(R"({"file":"a","bogus":1})")) ==
          tool_line("1", true, "invalid arguments: unknown argument bogus"));
}

TEST_CASE("mcp a throwing handler gives an error result and the loop keeps serving") {
    const Served served = serve(
        "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/call\",\"params\":{\"name\":\"boom\",\"arguments\":{}}}\n"
        "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"ping\"}\n");
    CHECK(served.code == 0);
    REQUIRE(served.lines.size() == 2);
    CHECK(served.lines[0] == tool_line("1", true, "tool failed: kaboom"));
    CHECK(served.lines[1] == R"({"jsonrpc":"2.0","id":2,"result":{}})");
}

TEST_CASE("mcp CRLF line endings work and empty lines are ignored") {
    const Served served = serve(
        "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\"}\r\n"
        "\r\n"
        "\n"
        "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"ping\"}\r\n");
    CHECK(served.code == 0);
    REQUIRE(served.lines.size() == 2);
    CHECK(served.lines[0] == R"({"jsonrpc":"2.0","id":1,"result":{}})");
    CHECK(served.lines[1] == R"({"jsonrpc":"2.0","id":2,"result":{}})");
}

TEST_CASE("mcp EOF returns 0 after replying to a final line without a newline") {
    const Served served = serve(
        "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\"}\n"
        "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"ping\"}");
    CHECK(served.code == 0);
    REQUIRE(served.lines.size() == 2);
    CHECK(served.lines[1] == R"({"jsonrpc":"2.0","id":2,"result":{}})");
    const Served empty = serve("");
    CHECK(empty.code == 0);
    CHECK(empty.lines.empty());
}
