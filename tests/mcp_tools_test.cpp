// End-to-end tests of the `azri mcp` tools (Docs/reference/azri-mcp.md), driven
// through serve_mcp with string streams over one Workspace. Each test works on a
// copy of examples/calculator.azr under `.scratch/mcp_tools_test/` of the source
// tree, which is removed before and after the test.

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <doctest.h>

#include "azri/bounded_output.hpp"
#include "azri/cli.hpp"
#include "azri/json.hpp"
#include "azri/mcp.hpp"
#include "azri/mcp_tools.hpp"
#include "azri/skeleton.hpp"
#include "azri/source.hpp"
#include "azri/version.hpp"
#include "azri/workspace.hpp"
#include "scratch_dir.hpp"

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

// A unique `.scratch/mcp_tools_test-*` directory per instance (scratch_dir.hpp) holding a
// copy of the calculator, removed with its files.
class Scratch {
public:
    Scratch() : dir_("mcp_tools_test") {
        fs::copy_file(fs::path(AZRI_SOURCE_DIR "/examples/calculator.azr"),
                      directory() / "calculator.azr");
    }

    const fs::path& directory() const { return dir_.path(); }

private:
    azri_test::ScratchDir dir_;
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
    text += "        print(text: \"" + std::string(line) + "\")\n";
    text += "        index = index + 1\n    }\n";
    if (!last.empty()) {
        text += "    print(text: \"" + std::string(last) + "\")\n";
    }
    text += "    return ExitCode.Success\n}\n";
    return text;
}

}  // namespace

TEST_CASE("mcp tools: eight tools with the exact input schemas of the reference") {
    const Scratch scratch;
    azri::Workspace workspace(scratch.directory());
    const std::vector<azri::ToolSpec> tools = azri::mcp_tools(workspace);
    const std::vector<ExpectedSchema> expected = {
        {"read", {"file", "symbol", "lines", "view"}, {"file"}, {}},
        {"edit", {"file", "op", "symbol", "hash", "text"}, {"file", "op"},
         {"create", "replace", "insert_after", "delete"}},
        {"transaction", {"op", "author", "task"}, {"op"}, {"begin", "commit", "rollback"}},
        {"check", {"file"}, {}, {}},
        {"test", {"file"}, {"file"}, {}},
        {"run", {"file", "args"}, {"file"}, {}},
        {"explain", {"file", "symbol"}, {"file", "symbol"}, {}},
        {"skeleton", {"file", "function", "template"}, {"file", "function"}, {}},
    };
    REQUIRE(tools.size() == expected.size());
    for (std::size_t i = 0; i < tools.size(); ++i) {
        const azri::ToolSpec& tool = tools[i];
        const ExpectedSchema& want = expected[i];
        CAPTURE(want.name);
        CHECK(tool.name == want.name);
        CHECK_FALSE(tool.description.empty());
        CHECK(tool.description.size() < 400);
        if (want.name == "skeleton") {
            CHECK(tool.description.size() <= 300);
        }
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
    Session session(scratch.directory());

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
                                            "explain", "skeleton"});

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
    const fs::path calculator = scratch.directory() / "calculator.azr";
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
        lines_of(read_bytes(scratch.directory() / ".azri" / "receipts.jsonl"));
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
    const Scratch scratch;
    azri::Workspace workspace(scratch.directory());
    CHECK(workspace.step_limit() == azri::Workspace::default_step_limit);
    workspace.set_step_limit(5);
    CHECK(workspace.step_limit() == 5);
}

TEST_CASE("mcp tools: AZ-W0002 under run names the workspace path") {
    const Scratch scratch;
    Session session(scratch.directory());
    const ToolReply created =
        session.tool("edit", R"({"file":"spin.azr","op":"create","text":)" + quote(kSpinDone) + "}");
    CAPTURE(created.text);
    REQUIRE(created.text.rfind("committed r1\n", 0) == 0);
    CHECK(session.tool("run", R"({"file":"spin.azr"})").text == "exit 0\n");
    // Changed outside the edit API, keeping the committed (canonical) layout: main now fails.
    std::string changed = read_bytes(scratch.directory() / "spin.azr");
    REQUIRE(changed.find("Success") != std::string::npos);
    changed.replace(changed.find("Success"), 7, "Failure");
    write_bytes(scratch.directory() / "spin.azr", changed);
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
    Session session(scratch.directory());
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
    Session session(scratch.directory());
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
    Session session(scratch.directory());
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

namespace {

// The CLI's answer to `words`, for comparison with the same request over MCP.
struct CliResult {
    int code = 0;
    std::string out;
    std::string err;
};

CliResult run_cli_words(const std::vector<std::string>& words) {
    const std::vector<std::string_view> args(words.begin(), words.end());
    std::ostringstream out;
    std::ostringstream err;
    CliResult result;
    result.code = azri::run_cli(args, out, err);
    result.out = out.str();
    result.err = err.str();
    return result;
}

std::string joined(std::initializer_list<std::string_view> lines) {
    std::string text;
    for (const std::string_view line : lines) {
        text += line;
        text += '\n';
    }
    return text;
}

bool contains(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

// The `hole[AZ-H0001]` lines of `text`, in order.
std::vector<std::string> hole_lines(const std::string& text) {
    std::vector<std::string> out;
    for (const std::string& line : lines_of(text)) {
        if (line.rfind("hole[AZ-H0001]: ", 0) == 0) {
            out.push_back(line);
        }
    }
    return out;
}

// A one-function module whose function `f` has `body`; the module name is the stem.
std::string one_fn(std::string_view module_name, std::string_view body) {
    return "module " + std::string(module_name) + "\n\nfn f(a: Int64) -> Int64\neffects: none\n{\n    " +
           std::string(body) + "\n}\n";
}

// Each program is one function whose whole body is `hole`, which one catalog template fits
// (file `prog.azr`, module Prog); the hole is on line 8 of the first, column 5-9.
const std::string kParseProgram = joined({
    "module Prog",
    "",
    "struct Entry { number: Int64, text: String }",
    "",
    "fn load(source: Ref<String>) -> Result<Vector<Entry>, String>",
    "effects: none",
    "{",
    "    hole",
    "}",
});

const std::string kReadProgram = joined({
    "module Prog",
    "",
    "fn load(path: String) -> ExitCode",
    "effects: io.stdout, io.stderr, io.fs",
    "{",
    "    hole",
    "}",
});

const std::string kReportProgram = joined({
    "module Prog",
    "",
    "struct Row { name: String }",
    "",
    "fn show(rows: Ref<Vector<Row>>) -> ExitCode",
    "effects: io.stdout",
    "{",
    "    hole",
    "}",
});

struct SkeletonCase {
    std::string template_name;
    std::string source;
    std::string function;
    std::string part;     // the part function the insertion adds
    std::string expected; // `expected <Type>` of its hole
    std::string effects;  // `effects: ...` of its hole
};

std::vector<SkeletonCase> skeleton_cases() {
    return {{"parse_lines", kParseProgram, "load", "load_record", "expected Result<Unit", "none"},
            {"read_file", kReadProgram, "load", "load_text", "expected ExitCode",
             "io.stdout, io.stderr, io.fs"},
            {"report", kReportProgram, "show", "show_line", "expected String", "io.stdout"}};
}

// Writes `source` as `<dir>/<file>` and as `<dir>/cli/<file>`, the copy for the command.
std::string write_pair(const fs::path& dir, const std::string& file, const std::string& source) {
    fs::create_directories(dir / "cli");
    write_bytes(dir / file, source);
    write_bytes(dir / "cli" / file, source);
    return (dir / "cli" / file).generic_string();
}

}  // namespace

TEST_CASE("mcp skeleton: each catalog template is inserted exactly as `azri skeleton` does") {
    const std::vector<SkeletonCase> cases = skeleton_cases();
    REQUIRE(cases.size() == azri::embedded_templates().size());
    for (const SkeletonCase& entry : cases) {
        CAPTURE(entry.template_name);
        REQUIRE(azri::find_template(azri::embedded_templates(), entry.template_name) != nullptr);
        const Scratch scratch;
        const fs::path dir = scratch.directory();
        const std::string cli_path = write_pair(dir, "prog.azr", entry.source);
        const CliResult cli = run_cli_words({"skeleton", cli_path, entry.function});
        REQUIRE(cli.code == 0);
        Session session(dir);
        const ToolReply inserted =
            session.tool("skeleton", R"({"file":"prog.azr","function":")" + entry.function + R"("})");
        CAPTURE(inserted.text);
        REQUIRE_FALSE(inserted.is_error);
        CHECK(read_bytes(dir / "prog.azr") == read_bytes(dir / "cli" / "prog.azr"));
        CHECK(read_bytes(dir / "prog.azr") != entry.source);
        CHECK(inserted.text.rfind("committed r1\n" + cli.out, 0) == 0);
        CHECK(cli.out == "inserted template " + entry.template_name + ": " + entry.part + "\n");
        CHECK(contains(inserted.text, "\nfn " + entry.function + " "));
        CHECK(contains(inserted.text, "\nfn " + entry.part + " "));
        const std::vector<std::string> holes = hole_lines(inserted.text);
        REQUIRE(holes.size() == 1);
        CHECK(holes[0].rfind("hole[AZ-H0001]: prog.azr:", 0) == 0);
        CHECK(contains(holes[0], entry.expected));
        CHECK(contains(holes[0], "; in scope: "));
        CHECK(contains(holes[0], "; effects: " + entry.effects));
        CHECK(holes == hole_lines(session.tool("check", R"({"file":"prog.azr"})").text));
        const std::vector<std::string> receipts =
            lines_of(read_bytes(dir / ".azri" / "receipts.jsonl"));
        CHECK(receipts.size() == 1);
    }
}

TEST_CASE("mcp skeleton: inside a transaction the insertion is staged, and committed with the command's bytes") {
    const Scratch scratch;
    const fs::path dir = scratch.directory();
    const std::string cli_path = write_pair(dir, "prog.azr", kParseProgram);
    REQUIRE(run_cli_words({"skeleton", cli_path, "load"}).code == 0);
    Session session(dir);
    CHECK(session.tool("transaction", R"({"op":"begin"})").text == "begun\n");
    const ToolReply staged = session.tool("skeleton", R"({"file":"prog.azr","function":"load","template":"parse_lines"})");
    CAPTURE(staged.text);
    CHECK_FALSE(staged.is_error);
    CHECK(staged.text.rfind("staged\ninserted template parse_lines: load_record\n", 0) == 0);
    CHECK(read_bytes(dir / "prog.azr") == kParseProgram);
    const ToolReply committed = session.tool("transaction", R"({"op":"commit"})");
    CHECK(committed.text.rfind("committed r1\n", 0) == 0);
    CHECK(read_bytes(dir / "prog.azr") == read_bytes(dir / "cli" / "prog.azr"));
}

namespace {

// A refused skeleton request: an error result that starts with `refused: <reason>`, the
// same text (candidate lines included) as the command's refusal on a copy of the file,
// the file byte-identical and nothing written under `.azri/`.
void expect_refusal(Session& session, const fs::path& dir, const std::string& file,
                    const std::string& source, const std::string& function,
                    const std::optional<std::string>& template_name, const std::string& reason) {
    CAPTURE(file);
    CAPTURE(function);
    const std::string cli_path = write_pair(dir, file, source);
    std::vector<std::string> words = {"skeleton", cli_path, function};
    std::string arguments = R"({"file":")" + file + R"(","function":")" + function + "\"";
    if (template_name) {
        words.push_back("--template");
        words.push_back(*template_name);
        arguments += R"(,"template":")" + *template_name + "\"";
    }
    const CliResult cli = run_cli_words(words);
    CHECK(cli.code == 1);
    const ToolReply refused = session.tool("skeleton", arguments + "}");
    CAPTURE(refused.text);
    CHECK(refused.is_error);
    constexpr std::string_view mcp_head = "refused: ";
    constexpr std::string_view cli_head = "azri: skeleton refused: ";
    REQUIRE(refused.text.rfind(mcp_head, 0) == 0);
    REQUIRE(cli.err.rfind(cli_head, 0) == 0);
    CHECK(refused.text.substr(mcp_head.size()).rfind(reason, 0) == 0);
    CHECK(refused.text.substr(mcp_head.size()) == cli.err.substr(cli_head.size()));
    CHECK(read_bytes(dir / file) == source);
    CHECK_FALSE(fs::exists(dir / ".azri"));
}

}  // namespace

TEST_CASE("mcp skeleton: refusals change nothing and say what the command says") {
    const Scratch scratch;
    const fs::path dir = scratch.directory();
    Session session(dir);
    const std::string hole_fn = one_fn("Nomatch", "hole");
    expect_refusal(session, dir, "nomatch.azr", hole_fn, "f", std::nullopt,
                   "no template matches 'f'\n  parse_lines: (Ref<String>) -> Result<Vector<Item>, String>; "
                   "effects: none\n  read_file: ");
    expect_refusal(session, dir, "filled.azr", one_fn("Filled", "return a"), "f", std::nullopt,
                   "the body of 'f' is not exactly `hole`\n");
    expect_refusal(session, dir, "nofn.azr", one_fn("Nofn", "hole"), "g", std::nullopt,
                   "no fn named 'g' in the file\n");
    expect_refusal(session, dir, "wrong.azr", one_fn("Wrong", "hole"), "f",
                   std::optional<std::string>("report"), "template 'report' does not match 'f': ");

    const ToolReply unknown =
        session.tool("skeleton", R"({"file":"nomatch.azr","function":"f","template":"nope"})");
    CHECK(unknown.is_error);
    CHECK(unknown.text == "refused: " + azri::unknown_template_reason("nope") + "\n");
    CHECK(unknown.text == "refused: unknown template 'nope' (`azri skeleton --list` names the templates)\n");
    const CliResult cli = run_cli_words({"skeleton", (dir / "cli" / "nomatch.azr").generic_string(), "f",
                                         "--template", "nope"});
    CHECK(cli.code == 2);
    CHECK(cli.err.rfind("azri: " + unknown.text.substr(std::string("refused: ").size()), 0) == 0);
    CHECK(read_bytes(dir / "nomatch.azr") == hole_fn);

    const ToolReply absent = session.tool("skeleton", R"({"file":"absent.azr","function":"f"})");
    CHECK(absent.is_error);
    CHECK(absent.text == "refused: no such file: absent.azr\n");
    const ToolReply missing = session.tool("skeleton", R"({"file":"nomatch.azr"})");
    CHECK(missing.is_error);
    CHECK(missing.text == "invalid arguments: missing required argument function");
    CHECK_FALSE(fs::exists(dir / ".azri"));
}

TEST_CASE("mcp skeleton: two matching templates are a refusal that lists both (library, test catalog)") {
    // The embedded catalog has three disjoint shapes, so the tool cannot meet this case: the
    // tool forwards `SkeletonOutcome::refusal` and `candidates` as it does for no match.
    const azri::Template* parse = azri::find_template(azri::embedded_templates(), "parse_lines");
    REQUIRE(parse != nullptr);
    const std::vector<azri::Template> twin = {*parse, *parse};
    const azri::SourceFile source("prog.azr", kParseProgram);
    const azri::SkeletonOutcome several = azri::insert_skeleton(source, "load", std::nullopt, twin);
    CHECK_FALSE(several.inserted);
    CHECK(several.refusal == "several templates match 'load'; name one with --template");
    CHECK(several.candidates.size() == 2);
}

TEST_CASE("check: the AZ-H0001 task of a whole-body hole names the templates that match it") {
    const Scratch scratch;
    const fs::path dir = scratch.directory();
    const std::string path = write_pair(dir, "prog.azr", kParseProgram);
    const CliResult checked = run_cli_words({"check", path});
    CHECK(checked.code == 0);
    const std::vector<std::string> holes = hole_lines(checked.err);
    REQUIRE(holes.size() == 1);
    CHECK(holes[0] == "hole[AZ-H0001]: " + path + ":8:5-8:9: expected Result<Vector<Entry>, String>; "
                      "in scope: source: Ref<String>; effects: none; templates: parse_lines");
    const CliResult json = run_cli_words({"check", "--json", path});
    CHECK(contains(json.out + json.err, R"("effects":[],"templates":["parse_lines"]})"));
    Session session(dir);
    const std::vector<std::string> over_mcp = hole_lines(session.tool("check", R"({"file":"prog.azr"})").text);
    REQUIRE(over_mcp.size() == 1);
    CHECK(over_mcp[0] == "hole[AZ-H0001]: prog.azr" + holes[0].substr(("hole[AZ-H0001]: " + path).size()));
}

TEST_CASE("check: a hole that matches no template, and a hole that is not a whole body, print as before") {
    const Scratch scratch;
    const fs::path dir = scratch.directory();
    const std::string nomatch = write_pair(dir, "nomatch.azr", one_fn("Nomatch", "hole"));
    const CliResult plain = run_cli_words({"check", nomatch});
    CHECK(plain.code == 0);
    CHECK(hole_lines(plain.err) ==
          std::vector<std::string>{"hole[AZ-H0001]: " + nomatch +
                                   ":6:5-6:9: expected Int64; in scope: a: Int64; effects: none"});
    const CliResult plain_json = run_cli_words({"check", "--json", nomatch});
    CHECK_FALSE(contains(plain_json.out + plain_json.err, "templates"));

    // The same shape that matches parse_lines, but the hole is an operand of `return`.
    std::string embedded = kParseProgram;
    embedded.replace(embedded.find("    hole\n"), 9, "    return hole\n");
    const std::string inner = write_pair(dir, "prog.azr", embedded);
    const CliResult operand = run_cli_words({"check", inner});
    CHECK(operand.code == 0);
    const std::vector<std::string> holes = hole_lines(operand.err);
    REQUIRE(holes.size() == 1);
    CHECK(holes[0] == "hole[AZ-H0001]: " + inner + ":8:12-8:16: expected Result<Vector<Entry>, String>; "
                      "in scope: source: Ref<String>; effects: none");
    CHECK_FALSE(contains(holes[0], "templates"));
    const CliResult operand_json = run_cli_words({"check", "--json", inner});
    CHECK_FALSE(contains(operand_json.out + operand_json.err, "templates"));
}
