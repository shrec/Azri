// End-to-end tests of the `azri mcp` tools (Docs/reference/azri-mcp.md), driven
// through serve_mcp with string streams over one Workspace. Each test works on a
// copy of examples/calculator.azr under `.scratch/mcp_tools_test/` of the source
// tree, which is removed before and after the test.

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <doctest.h>

#include "azri/bounded_output.hpp"
#include "azri/json.hpp"
#include "azri/mcp.hpp"
#include "azri/mcp_tools.hpp"
#include "azri/version.hpp"
#include "azri/workspace.hpp"

namespace {

namespace fs = std::filesystem;
using azri::Json;

// Reference §8.4.
constexpr std::string_view kCalculatorStdout =
    "2 * (3 + 4) = 14\n"
    "1 + 2 * 3 = 7\n"
    "(8 - 2) / 3 = 2\n"
    "-5 + 12 = 7\n"
    "17 / 5 = 3\n"
    "7 / (2 - 2) -> error: division by zero\n"
    "4 + -> error: unexpected end of input\n"
    "3 $ 4 -> error: unexpected character at byte 2\n"
    "4 \xC3\x97 2 -> error: unexpected character at byte 2\n"
    "2 * * 3 -> error: unexpected token at index 2\n"
    "(1 + 2) 3 -> error: trailing input at token 5\n"
    "9223372036854775807 + 1 -> error: overflow\n"
    "99999999999999999999 -> error: number too large at byte 0\n";

constexpr std::string_view kCalculatorReport =
    "pass calculate \"precedence\"\n"
    "pass calculate \"division by zero\"\n"
    "test result: 2 passed, 0 failed, 2 executed\n";

// The same function with an equivalent condition, so run and test keep §8.4.
constexpr std::string_view kIsDigit =
    "fn is_digit(byte: Int64) -> Bool\n"
    "effects: none\n"
    "{\n"
    "    return (byte >= 48) && (byte < 58)\n"
    "}";

// The module line is the file stem capitalized (`spin.azr`).
constexpr std::string_view kSpin =
    "module Spin\n"
    "\n"
    "entry main() -> ExitCode\n"
    "effects: none\n"
    "{\n"
    "    while true {\n"
    "    }\n"
    "    return ExitCode.Success\n"
    "}\n";

constexpr std::string_view kSpinDone =
    "module Spin\n"
    "\n"
    "entry main() -> ExitCode\n"
    "effects: none\n"
    "{\n"
    "    return ExitCode.Success\n"
    "}\n";

std::string read_bytes(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

void write_bytes(const fs::path& path, std::string_view bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> lines;
    std::istringstream stream(text);
    std::string line;
    while (std::getline(stream, line)) {
        lines.push_back(line);
    }
    return lines;
}

// `.scratch/mcp_tools_test/` holding a copy of the calculator, removed with its files.
class Scratch {
public:
    Scratch() {
        std::error_code ignored;
        fs::remove_all(directory(), ignored);
        fs::create_directories(directory());
        fs::copy_file(fs::path(AZRI_SOURCE_DIR "/examples/calculator.azr"),
                      directory() / "calculator.azr");
    }
    Scratch(const Scratch&) = delete;
    Scratch& operator=(const Scratch&) = delete;
    ~Scratch() {
        std::error_code ignored;
        fs::remove_all(directory(), ignored);
    }

    static fs::path directory() { return fs::path(AZRI_SOURCE_DIR "/.scratch/mcp_tools_test"); }
};

std::string quote(std::string_view text) {
    return azri::to_json(Json::make_string(std::string(text)));
}

struct ToolReply {
    bool is_error = true;
    std::string text;
};

// One MCP host session: every request is served by serve_mcp over the same Workspace.
class Session {
public:
    explicit Session(const fs::path& root) : workspace_(root) {}

    // The one reply line to `request`, parsed.
    Json call(const std::string& request) {
        std::istringstream in(request + "\n");
        std::ostringstream out;
        const int code = azri::serve_mcp(in, out, azri::mcp_tools(workspace_),
                                         azri::ServerInfo{"azri", std::string(azri::version)},
                                         azri::mcp_on_initialize(workspace_));
        CHECK(code == 0);
        const std::string reply = out.str();
        REQUIRE_MESSAGE(!reply.empty(), (std::string("no reply to ") + request));
        CHECK(reply.find('\n') == reply.size() - 1);
        CHECK(reply.find('\r') == std::string::npos);
        std::optional<Json> parsed = azri::parse_json(std::string_view(reply).substr(0, reply.size() - 1));
        REQUIRE_MESSAGE(parsed.has_value(), (std::string("not JSON: ") + reply));
        return std::move(*parsed);
    }

    // tools/call of `name` with `arguments`, a JSON object text.
    ToolReply tool(std::string_view name, const std::string& arguments) {
        const Json reply = call(R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":)" +
                                quote(name) + R"(,"arguments":)" + arguments + "}}");
        const Json* result = reply.find("result");
        REQUIRE(result != nullptr);
        const Json* is_error = result->find("isError");
        const Json* content = result->find("content");
        REQUIRE(is_error != nullptr);
        REQUIRE(content != nullptr);
        REQUIRE(content->items().size() == 1);
        const Json* text = content->items()[0].find("text");
        REQUIRE(text != nullptr);
        return ToolReply{is_error->as_bool().value_or(true),
                         std::string(text->as_string().value_or(std::string_view{}))};
    }

    // The Workspace every request of this session is served over.
    azri::Workspace& workspace() { return workspace_; }

private:
    azri::Workspace workspace_;
};

// The hash, the last word, of the outline line of `address`.
std::string item_hash(const std::string& outline, const std::string& address) {
    for (const std::string& line : lines_of(outline)) {
        if (line.rfind(address + " ", 0) == 0) {
            return line.substr(line.rfind(' ') + 1);
        }
    }
    FAIL((std::string("no outline line for ") + address));
    return {};
}

std::vector<std::string> strings_of(const Json* array) {
    std::vector<std::string> out;
    if (array != nullptr) {
        for (const Json& item : array->items()) {
            out.emplace_back(item.as_string().value_or(std::string_view{}));
        }
    }
    return out;
}

std::vector<std::string> keys_of(const Json* object) {
    std::vector<std::string> out;
    if (object != nullptr) {
        for (const auto& member : object->members()) {
            out.push_back(member.first);
        }
    }
    return out;
}

struct ExpectedSchema {
    std::string name;
    std::vector<std::string> properties;
    std::vector<std::string> required;
    std::vector<std::string> op_enum;  // empty: no `op`
};

// `count` copies of `line`, each followed by LF, as `print` writes them.
std::string repeat_lines(std::string_view line, int count) {
    std::string out;
    for (int i = 0; i < count; ++i) {
        out += line;
        out += '\n';
    }
    return out;
}

// A program whose entry main prints `line` `count` times, then `last` once when it
// is not empty. `name`, the module name, is the file stem capitalized.
std::string printer(std::string_view name, int count, std::string_view line, std::string_view last) {
    std::string text = "module " + std::string(name) + "\n\nentry main() -> ExitCode\neffects: io.stdout\n{\n";
    text += "    let mut index: Int64 = 0\n";
    text += "    while index < " + std::to_string(count) + " {\n";
    text += "        print(\"" + std::string(line) + "\")\n";
    text += "        index = index + 1\n    }\n";
    if (!last.empty()) {
        text += "    print(\"" + std::string(last) + "\")\n";
    }
    text += "    return ExitCode.Success\n}\n";
    return text;
}

}  // namespace

TEST_CASE("mcp tools: seven tools with the exact input schemas of the reference") {
    const Scratch scratch;
    azri::Workspace workspace(Scratch::directory());
    const std::vector<azri::ToolSpec> tools = azri::mcp_tools(workspace);
    const std::vector<ExpectedSchema> expected = {
        {"read", {"file", "symbol", "lines"}, {"file"}, {}},
        {"edit", {"file", "op", "symbol", "hash", "text"}, {"file", "op"},
         {"create", "replace", "insert_after", "delete"}},
        {"transaction", {"op", "author", "task"}, {"op"}, {"begin", "commit", "rollback"}},
        {"check", {"file"}, {}, {}},
        {"test", {"file"}, {"file"}, {}},
        {"run", {"file", "args"}, {"file"}, {}},
        {"explain", {"file", "symbol"}, {"file", "symbol"}, {}},
    };
    REQUIRE(tools.size() == expected.size());
    for (std::size_t i = 0; i < tools.size(); ++i) {
        const azri::ToolSpec& tool = tools[i];
        const ExpectedSchema& want = expected[i];
        CAPTURE(want.name);
        CHECK(tool.name == want.name);
        CHECK_FALSE(tool.description.empty());
        CHECK(tool.description.size() < 400);
        const Json& schema = tool.input_schema;
        REQUIRE(schema.is_object());
        CHECK(schema.find("type")->as_string() == std::optional<std::string_view>("object"));
        const Json* closed = schema.find("additionalProperties");
        REQUIRE(closed != nullptr);
        CHECK(closed->as_bool() == std::optional<bool>(false));
        const Json* properties = schema.find("properties");
        REQUIRE(properties != nullptr);
        CHECK(keys_of(properties) == want.properties);
        CHECK(strings_of(schema.find("required")) == want.required);
        if (want.name == "check") {
            CHECK(schema.find("required") == nullptr);  // no required argument at all
        }
        const Json* op = properties != nullptr ? properties->find("op") : nullptr;
        CHECK(strings_of(op != nullptr ? op->find("enum") : nullptr) == want.op_enum);
        for (const auto& [key, property] : properties->members()) {
            CAPTURE(key);
            const std::string_view type = key == "args" ? "array" : "string";
            CHECK(property.find("type")->as_string() == std::optional<std::string_view>(type));
        }
    }
    const Json* args = tools[5].input_schema.find("properties")->find("args");
    CHECK(args->find("items")->find("type")->as_string() == std::optional<std::string_view>("string"));
}

TEST_CASE("mcp tools end to end: initialize, list, read, stale and current edit, test, run, step limit") {
    const Scratch scratch;
    Session session(Scratch::directory());

    const Json initialized = session.call(
        R"({"jsonrpc":"2.0","id":0,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":"e2e-host","version":"1"}}})");
    const Json* info = initialized.find("result")->find("serverInfo");
    REQUIRE(info != nullptr);
    CHECK(info->find("name")->as_string() == std::optional<std::string_view>("azri"));
    CHECK(info->find("version")->as_string() == std::optional<std::string_view>(azri::version));

    const Json listed = session.call(R"({"jsonrpc":"2.0","id":1,"method":"tools/list"})");
    std::vector<std::string> names;
    for (const Json& tool : listed.find("result")->find("tools")->items()) {
        names.emplace_back(tool.find("name")->as_string().value_or(std::string_view{}));
        CHECK(tool.find("inputSchema") != nullptr);
    }
    CHECK(names == std::vector<std::string>{"read", "edit", "transaction", "check", "test", "run",
                                            "explain"});

    const ToolReply outline = session.tool("read", R"({"file":"calculator.azr"})");
    CAPTURE(outline.text);
    CHECK_FALSE(outline.is_error);
    CHECK(outline.text.rfind("calculator.azr ", 0) == 0);
    REQUIRE(lines_of(outline.text).size() > 2);
    CHECK(lines_of(outline.text)[1].rfind("module Calculator 1-1 ", 0) == 0);
    const std::string hash = item_hash(outline.text, "fn is_digit");
    CHECK(hash.size() == 16);

    const std::string edit = std::string(R"({"file":"calculator.azr","op":"replace","symbol":"fn is_digit",)") +
                             R"("text":)" + quote(kIsDigit) + R"(,"hash":)";
    const fs::path calculator = Scratch::directory() / "calculator.azr";
    const std::string before = read_bytes(calculator);
    const ToolReply stale = session.tool("edit", edit + R"("0000000000000000"})");
    CAPTURE(stale.text);
    CHECK(stale.is_error);
    CHECK(stale.text.rfind("refused: stale: fn is_digit changed\n", 0) == 0);
    CHECK(read_bytes(calculator) == before);

    const ToolReply committed = session.tool("edit", edit + quote(hash) + "}");
    CAPTURE(committed.text);
    CHECK_FALSE(committed.is_error);
    CHECK(committed.text.rfind("committed r1\nfn is_digit ", 0) == 0);
    const std::vector<std::string> receipts =
        lines_of(read_bytes(Scratch::directory() / ".azri" / "receipts.jsonl"));
    REQUIRE(receipts.size() == 1);
    CHECK(receipts[0].rfind(R"({"id":"r1",)", 0) == 0);
    CHECK(receipts[0].find(R"("author":"e2e-host")") != std::string::npos);
    CHECK(receipts[0].find(R"("path":"calculator.azr")") != std::string::npos);

    // The old hash is stale now.
    CHECK(session.tool("edit", edit + quote(hash) + "}").is_error);

    const ToolReply tested = session.tool("test", R"({"file":"calculator.azr"})");
    CHECK_FALSE(tested.is_error);
    CHECK(tested.text == "exit 0\n" + std::string(kCalculatorReport));
    const ToolReply ran = session.tool("run", R"({"file":"calculator.azr","args":["ignored"]})");
    CHECK_FALSE(ran.is_error);
    CHECK(ran.text == "exit 0\n" + std::string(kCalculatorStdout));

    const ToolReply created =
        session.tool("edit", R"({"file":"spin.azr","op":"create","text":)" + quote(kSpin) + "}");
    CAPTURE(created.text);
    REQUIRE(created.text.rfind("committed r2\n", 0) == 0);
    session.workspace().set_step_limit(100'000);
    const ToolReply spun = session.tool("run", R"({"file":"spin.azr"})");
    CAPTURE(spun.text);
    CHECK_FALSE(spun.is_error);
    CHECK(spun.text.rfind("exit 4\n--- stderr\npanic[AZ-P0010]: spin.azr:", 0) == 0);
    CHECK(spun.text.find(": step limit exceeded\n") != std::string::npos);
}

TEST_CASE("workspace step limit: the production default is pinned at 100,000,000") {
    static_assert(azri::Workspace::default_step_limit == 100'000'000);
    CHECK(azri::Workspace::default_step_limit == 100'000'000);
    azri::Workspace workspace(Scratch::directory());
    CHECK(workspace.step_limit() == azri::Workspace::default_step_limit);
    workspace.set_step_limit(5);
    CHECK(workspace.step_limit() == 5);
}

TEST_CASE("mcp tools: AZ-W0002 under run names the workspace path") {
    const Scratch scratch;
    Session session(Scratch::directory());
    const ToolReply created =
        session.tool("edit", R"({"file":"spin.azr","op":"create","text":)" + quote(kSpinDone) + "}");
    CAPTURE(created.text);
    REQUIRE(created.text.rfind("committed r1\n", 0) == 0);
    CHECK(session.tool("run", R"({"file":"spin.azr"})").text == "exit 0\n");
    // Changed outside the edit API, keeping the committed (canonical) layout: main now fails.
    std::string changed = read_bytes(Scratch::directory() / "spin.azr");
    REQUIRE(changed.find("Success") != std::string::npos);
    changed.replace(changed.find("Success"), 7, "Failure");
    write_bytes(Scratch::directory() / "spin.azr", changed);
    const ToolReply ran = session.tool("run", R"({"file":"spin.azr"})");
    CAPTURE(ran.text);
    CHECK_FALSE(ran.is_error);
    CHECK(ran.text.rfind("reloaded spin.azr\nexit 1\n--- stderr\n", 0) == 0);
    CHECK(ran.text.find("AZ-W0002") != std::string::npos);
    CHECK(ran.text.find("spin.azr:") != std::string::npos);
    CHECK(ran.text.find("since receipt r1") != std::string::npos);
    CHECK(ran.text.find(AZRI_SOURCE_DIR) == std::string::npos);
}

TEST_CASE("mcp tools: run and test are refused during a transaction") {
    const Scratch scratch;
    Session session(Scratch::directory());
    CHECK(session.tool("transaction", R"({"op":"begin","task":"T-1"})").text == "begun\n");
    for (const char* tool : {"run", "test"}) {
        CAPTURE(tool);
        const ToolReply refused = session.tool(tool, R"({"file":"calculator.azr"})");
        CHECK(refused.is_error);
        CHECK(refused.text == "refused: commit or roll back first\n");
    }
    CHECK(session.tool("check", R"({"file":"calculator.azr"})").text == "ok\n");
    CHECK(session.tool("transaction", R"({"op":"rollback"})").text == "rolled back\n");
    const ToolReply tested = session.tool("test", R"({"file":"calculator.azr"})");
    CHECK_FALSE(tested.is_error);
    CHECK(tested.text == "exit 0\n" + std::string(kCalculatorReport));
}

TEST_CASE("mcp tools: bad arguments and refusals are error results") {
    const Scratch scratch;
    Session session(Scratch::directory());
    const ToolReply bad_op = session.tool("edit", R"({"file":"calculator.azr","op":"move"})");
    CHECK(bad_op.is_error);
    CHECK(bad_op.text ==
          "invalid arguments: argument op must be one of create, replace, insert_after, delete");
    const ToolReply unknown = session.tool("run", R"({"file":"calculator.azr","entry":"main"})");
    CHECK(unknown.is_error);
    CHECK(unknown.text == "invalid arguments: unknown argument entry");
    const ToolReply missing = session.tool("explain", R"({"file":"calculator.azr"})");
    CHECK(missing.is_error);
    CHECK(missing.text == "invalid arguments: missing required argument symbol");
    const ToolReply escape = session.tool("read", R"({"file":"../calculator.azr"})");
    CHECK(escape.is_error);
    CHECK(escape.text == "refused: invalid path: ../calculator.azr\n");
    const ToolReply absent = session.tool("test", R"({"file":"absent.azr"})");
    CHECK(absent.is_error);
    CHECK(absent.text == "refused: no such file: absent.azr\n");
}

TEST_CASE("mcp tools: run keeps at most 16384 bytes of stdout and counts the rest") {
    const Scratch scratch;
    Session session(Scratch::directory());
    const std::vector<std::pair<std::string, std::string>> files = {
        {"flood", printer("Flood", 2000, "0123456789abcdefghi", "")},
        {"exact", printer("Exact", 1024, "0123456789abcde", "")},
        {"accent", printer("Accent", 1023, "0123456789abcde", "abcdefghijklmno\xC3\xA9")},
    };
    for (std::size_t i = 0; i < files.size(); ++i) {
        const ToolReply created =
            session.tool("edit", R"({"file":")" + files[i].first + R"(.azr","op":"create","text":)" +
                                     quote(files[i].second) + "}");
        CAPTURE(created.text);
        REQUIRE(created.text.rfind("committed r" + std::to_string(i + 1) + "\n", 0) == 0);
    }

    // 2000 lines of 20 bytes: 16384 kept (819 lines and `0123`), 40000 - 16384 dropped.
    const ToolReply flood = session.tool("run", R"({"file":"flood.azr"})");
    CHECK_FALSE(flood.is_error);
    CHECK(flood.text == "exit 0\n" + repeat_lines("0123456789abcdefghi", 819) +
                            "0123\n... 23616 more bytes not shown\n");
    CHECK(flood.text.size() < 20'000);

    // Exactly 16384 bytes fit: no marker.
    const ToolReply exact = session.tool("run", R"({"file":"exact.azr"})");
    CHECK_FALSE(exact.is_error);
    CHECK(exact.text == "exit 0\n" + repeat_lines("0123456789abcde", 1024));
    CHECK(exact.text.find("more bytes not shown") == std::string::npos);

    // The lead byte of the last `é` is byte 16383: the kept prefix ends before it, and
    // the dropped count includes it (C3 A9 LF).
    const ToolReply accent = session.tool("run", R"({"file":"accent.azr"})");
    CHECK_FALSE(accent.is_error);
    CHECK(accent.text == "exit 0\n" + repeat_lines("0123456789abcde", 1023) +
                             "abcdefghijklmno\n... 3 more bytes not shown\n");
    CHECK(accent.text.find('\xC3') == std::string::npos);
}

TEST_CASE("bounded output: keeps the cap, counts the rest, cuts at a UTF-8 boundary") {
    azri::BoundedOutput none(4);
    CHECK(none.empty());
    CHECK(none.text().empty());

    azri::BoundedOutput full(3);
    full.stream() << "abc";
    CHECK(full.text() == "abc");

    azri::BoundedOutput cut(4);
    cut.stream() << "ab";
    cut.stream().put('c');
    cut.stream() << "\xF0\x9F\x98\x80" << "tail\n";  // a 4-byte sequence crossing the cap
    CHECK(cut.stream().good());
    CHECK_FALSE(cut.empty());
    CHECK(cut.text() == "abc\n... 9 more bytes not shown\n");

    azri::BoundedOutput line(4);
    line.stream() << "abc\nd";
    CHECK(line.text() == "abc\n... 1 more bytes not shown\n");
}
