// STDIN-1 (reference §1.3, §4.6, §5.3; azri-mcp.md §3, §8): the built-in
// `read_stdin()` reads the whole standard input once, its bytes unchanged (CRLF and
// Ctrl-Z included), as a Result<String, IoError>; a later call reads "". It needs
// `process`, so a test case cannot call it; it is a reserved value name, survives
// `azri fmt`, and the `azri mcp` run tool feeds its optional `stdin` text to it.

#include <chrono>
#include <filesystem>
#include <fstream>
#include <ios>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <doctest.h>

#include "ai/process.hpp"
#include "azri/ast.hpp"
#include "azri/cli.hpp"
#include "azri/diag.hpp"
#include "azri/format.hpp"
#include "azri/json.hpp"
#include "azri/lexer.hpp"
#include "azri/mcp.hpp"
#include "azri/mcp_tools.hpp"
#include "azri/parser.hpp"
#include "azri/source.hpp"
#include "azri/token.hpp"
#include "azri/version.hpp"
#include "azri/vm.hpp"
#include "azri/workspace.hpp"
#include "scratch_dir.hpp"

namespace {

using namespace std::chrono_literals;

// `main` reads stdin twice. The first result prints `ok <length>` and one line per
// byte in decimal, or the IoError name; the second prints `second <length>`.
// Printing byte values keeps the checks independent of how stdout ends its lines.
const std::string echo =
    "module Echo\n"
    "\n"
    "fn show(text: Ref<String>) -> Unit\n"
    "effects: io.stdout\n"
    "{\n"
    "    print(text: \"ok \".concat(other: text.length().to_string()))\n"
    "    let mut index: Int64 = 0\n"
    "    while index < text.length() {\n"
    "        print(text: text.byte_at(index: index).to_string())\n"
    "        index = index + 1\n"
    "    }\n"
    "}\n"
    "\n"
    "entry main() -> ExitCode\n"
    "effects: io.stdout, process\n"
    "{\n"
    "    match read_stdin() {\n"
    "        Ok(first) => show(text: ref first)\n"
    "        Error(problem) => print(text: problem.name())\n"
    "    }\n"
    "    match read_stdin() {\n"
    "        Ok(second) => print(text: \"second \".concat(other: second.length().to_string()))\n"
    "        Error(problem) => print(text: problem.name())\n"
    "    }\n"
    "    return ExitCode.Success\n"
    "}\n";

struct Outcome {
    int code;
    std::string out;
    std::string err;
};

// `azri <command> echo.azr` on `text`, read from memory, with `hooks`.
Outcome command(azri::Command which, const std::string& text, const azri::RunHooks& hooks = {}) {
    const azri::SourceFile source("echo.azr", text);
    std::ostringstream out;
    std::ostringstream err;
    const int code = azri::run_command(which, source, {}, false, out, err, hooks);
    return Outcome{code, out.str(), err.str()};
}

// Hooks whose reader hands `bytes` (nullopt: a read failure) to the program.
azri::RunHooks feeding(std::optional<std::string> bytes) {
    azri::RunHooks hooks;
    hooks.read_stdin = [bytes] { return bytes; };
    return hooks;
}

std::string without_cr(const std::string& text) {
    std::string out;
    for (const char c : text) {
        if (c != '\r') {
            out.push_back(c);
        }
    }
    return out;
}

bool mentions(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

// `azri fmt` of `text`, which must lex and parse.
std::string formatted(const std::string& text) {
    const azri::SourceFile source("echo.azr", text);
    azri::DiagnosticSink sink;
    const std::vector<azri::Token> tokens = azri::lex(source, sink);
    const azri::ast::File tree = azri::parse(source, tokens, sink);
    REQUIRE_FALSE(sink.has_errors());
    return azri::format_file(source, tree);
}

// A unique scratch directory (scratch_dir.hpp) holding echo.azr.
class EchoDir {
public:
    EchoDir() : dir_("read_stdin_test") {
        std::ofstream file(dir_.path() / "echo.azr", std::ios::binary);
        file << echo;
    }

    const std::filesystem::path& path() const { return dir_.path(); }

private:
    azri_test::ScratchDir dir_;
};

// `azri run echo.azr` as a child process, `bytes` written to its stdin.
azri::ai::ProcessResult run_piped(const EchoDir& dir, const std::string& bytes) {
    const std::vector<std::string> argv{AZRI_EXE, "run", azri::ai::path_utf8(dir.path() / "echo.azr")};
    return azri::ai::run_process(argv, dir.path(), bytes, 60s);
}

struct ToolReply {
    bool is_error = true;
    std::string text;
};

// One tools/call of the run tool with `arguments` (a JSON object text) through
// serve_mcp, so the input schema is checked as a host would meet it.
ToolReply call_run(azri::Workspace& workspace, const std::string& arguments) {
    std::istringstream in(
        R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"run","arguments":)" +
        arguments + "}}\n");
    std::ostringstream out;
    const int code = azri::serve_mcp(in, out, azri::mcp_tools(workspace),
                                     azri::ServerInfo{"azri", std::string(azri::version)},
                                     azri::mcp_on_initialize(workspace));
    CHECK(code == 0);
    const std::string reply = out.str();
    REQUIRE_FALSE(reply.empty());
    const std::optional<azri::Json> parsed =
        azri::parse_json(std::string_view(reply).substr(0, reply.size() - 1));
    REQUIRE(parsed.has_value());
    const azri::Json* result = parsed->find("result");
    REQUIRE(result != nullptr);
    const azri::Json* is_error = result->find("isError");
    const azri::Json* content = result->find("content");
    REQUIRE(is_error != nullptr);
    REQUIRE(content != nullptr);
    REQUIRE(content->items().size() == 1);
    const azri::Json* text = content->items()[0].find("text");
    REQUIRE(text != nullptr);
    return ToolReply{is_error->as_bool().value_or(true),
                     std::string(text->as_string().value_or(std::string_view{}))};
}

}  // namespace

TEST_CASE("read_stdin reads the stdin piped to azri run with its bytes unchanged") {
    struct Piped {
        std::string input;
        std::string expected;
    };
    const std::vector<Piped> cases{
        {"hi", "ok 2\n104\n105\nsecond 0\n"},                          // ASCII
        {"a\r\nb\r\n", "ok 6\n97\n13\n10\n98\n13\n10\nsecond 0\n"},    // CRLF stays CRLF
        {std::string("a\x1A") + "b", "ok 3\n97\n26\n98\nsecond 0\n"},  // Ctrl-Z is data
        {"", "ok 0\nsecond 0\n"},                                      // empty, closed
        {"\xFF\xFE", "InvalidUtf8\nsecond 0\n"},                       // not UTF-8
    };
    const EchoDir dir;
    for (const Piped& piped : cases) {
        CAPTURE(piped.expected);
        const azri::ai::ProcessResult result = run_piped(dir, piped.input);
        CAPTURE(result.err);
        CHECK_FALSE(result.timed_out);
        CHECK(result.exit_code == 0);
        CHECK(without_cr(result.out) == piped.expected);
    }
}

TEST_CASE("read_stdin reads once: a later call is Ok(\"\"), a failed read Other, no reader empty") {
    const Outcome crlf = command(azri::Command::run, echo, feeding(std::string("x\r\ny")));
    CHECK(crlf.code == 0);
    CHECK(crlf.out == "ok 4\n120\n13\n10\n121\nsecond 0\n");
    CHECK(crlf.err.empty());

    const Outcome failed = command(azri::Command::run, echo, feeding(std::nullopt));
    CHECK(failed.code == 0);
    CHECK(failed.out == "Other\nsecond 0\n");

    const Outcome invalid = command(azri::Command::run, echo, feeding(std::string("\xC3")));
    CHECK(invalid.out == "InvalidUtf8\nsecond 0\n");

    const Outcome none = command(azri::Command::run, echo);
    CHECK(none.code == 0);
    CHECK(none.out == "ok 0\nsecond 0\n");

    int calls = 0;
    azri::RunHooks counted;
    counted.read_stdin = [&calls] {
        ++calls;
        return std::optional<std::string>("abc");
    };
    const Outcome once = command(azri::Command::run, echo, counted);
    CHECK(once.out == "ok 3\n97\n98\n99\nsecond 0\n");
    CHECK(calls == 1);
}

TEST_CASE("read_stdin needs the process effect (AZ-E0501)") {
    const std::string text = "module Echo\n"
                             "\n"
                             "entry main() -> ExitCode\n"
                             "effects: io.stdout\n"
                             "{\n"
                             "    let input: Result<String, IoError> = read_stdin()\n"
                             "    print(text: \"read\")\n"
                             "    return ExitCode.Success\n"
                             "}\n";
    const Outcome check = command(azri::Command::check, text);
    CHECK(check.code == 3);
    CHECK(mentions(check.err, "AZ-E0501"));
    CHECK(mentions(check.err, "read_stdin"));
}

TEST_CASE("read_stdin is a built-in value: a local named read_stdin is AZ-E0203, an item AZ-E0202") {
    const std::string local = "module Echo\n"
                              "\n"
                              "entry main() -> ExitCode\n"
                              "effects: none\n"
                              "{\n"
                              "    let read_stdin: Int64 = 1\n"
                              "    return ExitCode.Success\n"
                              "}\n";
    const Outcome shadowed = command(azri::Command::check, local);
    CHECK(shadowed.code == 3);
    CHECK(mentions(shadowed.err, "AZ-E0203"));

    const std::string item = "module Echo\n"
                             "\n"
                             "fn read_stdin() -> Unit\n"
                             "effects: none\n"
                             "{\n"
                             "}\n"
                             "\n"
                             "entry main() -> ExitCode\n"
                             "effects: none\n"
                             "{\n"
                             "    return ExitCode.Success\n"
                             "}\n";
    const Outcome declared = command(azri::Command::check, item);
    CHECK(declared.code == 3);
    CHECK(mentions(declared.err, "AZ-E0202"));
}

TEST_CASE("a test case cannot call read_stdin: it may not use process (AZ-E0501)") {
    const std::string text = "module Echo\n"
                             "\n"
                             "fn twice(x: Int64) -> Int64\n"
                             "effects: none\n"
                             "{\n"
                             "    return x * 2\n"
                             "}\n"
                             "\n"
                             "test twice {\n"
                             "    case \"doubles\":\n"
                             "        let input: Result<String, IoError> = read_stdin()\n"
                             "        expect twice(x: 2) == 4\n"
                             "}\n";
    const Outcome test = command(azri::Command::test, text);
    CHECK(test.code == 3);
    CHECK(mentions(test.err, "AZ-E0501"));
    CHECK(test.out.empty());
}

TEST_CASE("azri fmt keeps a read_stdin call and lays it out canonically") {
    CHECK(formatted(echo) == echo);
    std::string loose = echo;
    const std::string call = "read_stdin()";
    loose.replace(loose.find(call), call.size(), "read_stdin( )");
    CHECK(formatted(loose) == echo);
}

TEST_CASE("the run tool of azri mcp feeds its stdin argument to read_stdin; absent is empty") {
    const EchoDir dir;
    azri::Workspace workspace(dir.path());

    const ToolReply fed = call_run(workspace, R"({"file":"echo.azr","stdin":"a\r\nb"})");
    CAPTURE(fed.text);
    CHECK_FALSE(fed.is_error);
    CHECK(mentions(fed.text, "exit 0\nok 4\n97\n13\n10\n98\nsecond 0\n"));

    const ToolReply absent = call_run(workspace, R"({"file":"echo.azr"})");
    CAPTURE(absent.text);
    CHECK_FALSE(absent.is_error);
    CHECK(mentions(absent.text, "exit 0\nok 0\nsecond 0\n"));

    const ToolReply wrong = call_run(workspace, R"({"file":"echo.azr","stdin":["a"]})");
    CHECK(wrong.is_error);
    CHECK(mentions(wrong.text, "argument stdin must be a string"));

    const azri::Reply direct = workspace.run("echo.azr", {}, "hi");
    CAPTURE(direct.text);
    CHECK(mentions(direct.text, "exit 0\nok 2\n104\n105\nsecond 0\n"));
}
