// EXIT-1 (reference §4.6, §5.2, §5.3, §6.1; toolchain §7.5, §8.2): the built-in
// `exit(code: Int32)` ends `azri run` with exactly `code` after the program's
// output, panics AZ-P0014 outside 0..255, ends control flow like `panic`, needs
// `process`, is a reserved value name, and survives `azri fmt`.

#include <fstream>
#include <ios>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <doctest.h>

#include "azri/ast.hpp"
#include "azri/cli.hpp"
#include "azri/diag.hpp"
#include "azri/format.hpp"
#include "azri/lexer.hpp"
#include "azri/parser.hpp"
#include "azri/source.hpp"
#include "azri/token.hpp"
#include "azri/workspace.hpp"
#include "scratch_dir.hpp"

namespace {

struct Outcome {
    int code;
    std::string out;
    std::string err;
};

// `azri <command> quit.azr` on `text`, read from memory.
Outcome command(azri::Command which, const std::string& text) {
    const azri::SourceFile source("quit.azr", text);
    std::ostringstream out;
    std::ostringstream err;
    const int code = azri::run_command(which, source, {}, false, out, err);
    return Outcome{code, out.str(), err.str()};
}

// `main` prints two lines, then calls `exit(code: <code>)`.
std::string exiting(const std::string& code) {
    return "module Quit\n"
           "\n"
           "entry main() -> ExitCode\n"
           "effects: io.stdout, process\n"
           "{\n"
           "    print(text: \"before\")\n"
           "    print(text: \"exit\")\n"
           "    exit(code: " +
           code +
           ")\n"
           "}\n";
}

bool mentions(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

// `azri fmt` of `text`, which must lex and parse.
std::string formatted(const std::string& text) {
    const azri::SourceFile source("quit.azr", text);
    azri::DiagnosticSink sink;
    const std::vector<azri::Token> tokens = azri::lex(source, sink);
    const azri::ast::File tree = azri::parse(source, tokens, sink);
    REQUIRE_FALSE(sink.has_errors());
    return azri::format_file(source, tree);
}

}  // namespace

TEST_CASE("exit(code:) ends azri run with exactly that code, after the program's output") {
    for (const int value : {0, 3, 10, 255}) {
        CAPTURE(value);
        const Outcome run = command(azri::Command::run, exiting(std::to_string(value)));
        CHECK(run.code == value);
        CHECK(run.out == "before\nexit\n");
        CHECK(run.err.empty());
    }
}

TEST_CASE("exit with a code outside 0..255 panics AZ-P0014 with exit code 4") {
    for (const char* value : {"256", "-1"}) {
        CAPTURE(value);
        const Outcome run = command(azri::Command::run, exiting(value));
        CHECK(run.code == 4);
        CHECK(run.out == "before\nexit\n");
        CHECK(mentions(run.err, "panic[AZ-P0014]"));
    }
}

TEST_CASE("exit needs the process effect (AZ-E0501)") {
    const std::string text = "module Quit\n"
                             "\n"
                             "entry main() -> ExitCode\n"
                             "effects: io.stdout\n"
                             "{\n"
                             "    print(text: \"before\")\n"
                             "    exit(code: 3)\n"
                             "}\n";
    const Outcome check = command(azri::Command::check, text);
    CHECK(check.code == 3);
    CHECK(mentions(check.err, "AZ-E0501"));
}

TEST_CASE("exit ends control flow: it satisfies AZ-E0312, a statement after it is AZ-E0313") {
    // A non-Unit function whose last statement is `exit`; nothing after the call runs.
    const std::string ends = "module Quit\n"
                             "\n"
                             "fn stop(code: Int32) -> Int64\n"
                             "effects: process\n"
                             "{\n"
                             "    exit(code: code)\n"
                             "}\n"
                             "\n"
                             "entry main() -> ExitCode\n"
                             "effects: io.stdout, process\n"
                             "{\n"
                             "    print(text: \"before\")\n"
                             "    let stopped: Int64 = stop(code: 10)\n"
                             "    print(text: \"after\")\n"
                             "    return ExitCode.Success\n"
                             "}\n";
    const Outcome run = command(azri::Command::run, ends);
    CHECK(run.code == 10);
    CHECK(run.out == "before\n");
    CHECK(run.err.empty());

    const std::string after = "module Quit\n"
                              "\n"
                              "entry main() -> ExitCode\n"
                              "effects: io.stdout, process\n"
                              "{\n"
                              "    exit(code: 2)\n"
                              "    print(text: \"never\")\n"
                              "}\n";
    const Outcome check = command(azri::Command::check, after);
    CHECK(check.code == 3);
    CHECK(mentions(check.err, "AZ-E0313"));
    CHECK_FALSE(mentions(check.err, "AZ-E0312"));
}

TEST_CASE("exit is a built-in value: a local or parameter named exit is AZ-E0203, an item AZ-E0202") {
    const std::string local = "module Quit\n"
                              "\n"
                              "entry main() -> ExitCode\n"
                              "effects: none\n"
                              "{\n"
                              "    let exit: Int64 = 1\n"
                              "    return ExitCode.Success\n"
                              "}\n";
    const Outcome shadowed = command(azri::Command::check, local);
    CHECK(shadowed.code == 3);
    CHECK(mentions(shadowed.err, "AZ-E0203"));

    const std::string parameter = "module Quit\n"
                                  "\n"
                                  "fn twice(exit: Int64) -> Int64\n"
                                  "effects: none\n"
                                  "{\n"
                                  "    return exit * 2\n"
                                  "}\n"
                                  "\n"
                                  "entry main() -> ExitCode\n"
                                  "effects: none\n"
                                  "{\n"
                                  "    let doubled: Int64 = twice(exit: 2)\n"
                                  "    return ExitCode.Success\n"
                                  "}\n";
    const Outcome param = command(azri::Command::check, parameter);
    CHECK(param.code == 3);
    CHECK(mentions(param.err, "AZ-E0203"));

    const std::string item = "module Quit\n"
                             "\n"
                             "fn exit() -> Unit\n"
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

TEST_CASE("a test case cannot call exit: it may not use process (AZ-E0501)") {
    const std::string text = "module Quit\n"
                             "\n"
                             "fn twice(x: Int64) -> Int64\n"
                             "effects: none\n"
                             "{\n"
                             "    return x * 2\n"
                             "}\n"
                             "\n"
                             "test twice {\n"
                             "    case \"doubles\":\n"
                             "        expect twice(x: 2) == 4\n"
                             "        exit(code: 0)\n"
                             "}\n";
    const Outcome test = command(azri::Command::test, text);
    CHECK(test.code == 3);
    CHECK(mentions(test.err, "AZ-E0501"));
    CHECK(test.out.empty());
}

TEST_CASE("azri fmt keeps an exit call and lays it out canonically") {
    const std::string canonical = exiting("3");
    CHECK(formatted(canonical) == canonical);
    std::string loose = canonical;
    const std::string call = "exit(code: 3)";
    loose.replace(loose.find(call), call.size(), "exit( code:3 )");
    CHECK(formatted(loose) == canonical);
}

TEST_CASE("the run tool of azri mcp replies the exit code the program chose") {
    const azri_test::ScratchDir scratch("exit_builtin_test");
    {
        std::ofstream file(scratch.path() / "quit.azr", std::ios::binary);
        file << exiting("10");
    }
    azri::Workspace workspace(scratch.path());
    const azri::Reply reply = workspace.run("quit.azr", {});
    CAPTURE(reply.text);
    // `exit <code>` is the first line, after any `reloaded <file>` line.
    CHECK((reply.text.rfind("exit 10\n", 0) == 0 || mentions(reply.text, "\nexit 10\n")));
    CHECK(mentions(reply.text, "before\nexit\n"));
}
