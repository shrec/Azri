// Typed holes (reference §5.2; toolchain §7.4: AZ-H0001, AZ-E0111, AZ-E0112): the
// task text and JSON, expected types, the scope list, the refusal of `run`,
// `test` and their MCP tools, and the formatter. Files a test writes live under
// `.scratch/hole_test-<process id>-<counter>/` of the source tree, one directory
// per test, and are removed when the test ends.

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

#include <doctest.h>

#include "azri/ast.hpp"
#include "azri/cli.hpp"
#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/format.hpp"
#include "azri/holes.hpp"
#include "azri/lexer.hpp"
#include "azri/parser.hpp"
#include "azri/resolve.hpp"
#include "azri/source.hpp"
#include "azri/token.hpp"
#include "azri/typecheck.hpp"
#include "azri/workspace.hpp"

namespace {

namespace fs = std::filesystem;

std::string program(std::initializer_list<std::string_view> lines) {
    std::string text;
    for (const std::string_view line : lines) {
        text += line;
        text += '\n';
    }
    return text;
}

// The acceptance program: `f` has the body `hole`; `main` calls it, so no
// AZ-W0001 joins the one task. The hole is on line 6, columns 5 to 9.
std::string f_program(const std::string& module_name) {
    std::string text = "module " + module_name + "\n";
    text += program({"",
                     "fn f(a: Int64) -> Int64",
                     "effects: none",
                     "{",
                     "    hole",
                     "}",
                     "",
                     "entry main() -> ExitCode",
                     "effects: none",
                     "{",
                     "    let x: Int64 = f(a: 1)",
                     "    return ExitCode.Success",
                     "}"});
    return text;
}

const std::string kTaskLine =
    "hole[AZ-H0001]: f.azr:6:5-6:9: expected Int64; in scope: a: Int64; effects: none\n";

struct Outcome {
    int code = 0;
    std::string out;
    std::string err;
};

Outcome command(azri::Command which, const std::string& text, bool json = false) {
    const azri::SourceFile source("f.azr", text);
    std::ostringstream out;
    std::ostringstream err;
    Outcome outcome;
    outcome.code = azri::run_command(which, source, {}, json, out, err);
    outcome.out = out.str();
    outcome.err = err.str();
    return outcome;
}

std::size_t count_code(const std::vector<azri::Diagnostic>& diagnostics, std::string_view code) {
    return static_cast<std::size_t>(
        std::count_if(diagnostics.begin(), diagnostics.end(),
                      [code](const azri::Diagnostic& diagnostic) {
                          return std::string_view(diagnostic.code) == code;
                      }));
}

std::vector<azri::Diagnostic> check(const std::string& text) {
    const azri::SourceFile source("f.azr", text);
    return azri::check_source(source).diagnostics;
}

// The stages up to the type checker, without the layout stage, so a test does
// not depend on the canonical layout of its program.
struct Staged {
    std::unique_ptr<azri::SourceFile> source;
    std::unique_ptr<azri::ast::File> file;
    azri::DiagnosticSink sink;
    azri::ResolvedProgram resolved;
    azri::TypedProgram typed;
};

Staged stage(const std::string& text, bool type_check = true) {
    Staged staged;
    staged.source = std::make_unique<azri::SourceFile>("s.azr", text);
    const std::vector<azri::Token> tokens = azri::lex(*staged.source, staged.sink);
    staged.file =
        std::make_unique<azri::ast::File>(azri::parse(*staged.source, tokens, staged.sink));
    staged.resolved = azri::resolve(*staged.source, *staged.file, staged.sink);
    if (type_check) {
        staged.typed =
            azri::check_types(*staged.source, *staged.file, staged.resolved, staged.sink);
    }
    return staged;
}

// The message of each AZ-H0001 task, in source order.
std::vector<std::string> tasks(const Staged& staged) {
    azri::DiagnosticSink holes;
    azri::report_holes(staged.resolved, staged.typed, holes);
    std::vector<std::string> out;
    for (const azri::Diagnostic& diagnostic : holes.all()) {
        CHECK(diagnostic.code == "AZ-H0001");
        CHECK(diagnostic.severity == azri::Severity::hole);
        out.push_back(diagnostic.message);
    }
    return out;
}

// `.scratch/hole_test-<process id>-<counter>/`, unique per instance and removed
// with its files, so a directory still pending deletion never blocks the next.
class Scratch {
public:
    Scratch() : directory_(make_directory()) {
        std::error_code ignored;
        fs::remove_all(directory_, ignored);
        fs::create_directories(directory_);
    }
    Scratch(const Scratch&) = delete;
    Scratch& operator=(const Scratch&) = delete;
    ~Scratch() {
        std::error_code ignored;
        fs::remove_all(directory_, ignored);
    }

    const fs::path& directory() const { return directory_; }

private:
    static fs::path make_directory() {
        static std::atomic<unsigned> counter{0};
#ifdef _WIN32
        const unsigned long process = static_cast<unsigned long>(_getpid());
#else
        const unsigned long process = static_cast<unsigned long>(getpid());
#endif
        const std::string name = "hole_test-" + std::to_string(process) + "-" +
                                 std::to_string(counter.fetch_add(1));
        return fs::path(AZRI_SOURCE_DIR "/.scratch") / name;
    }

    fs::path directory_;
};

void write_bytes(const fs::path& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

}  // namespace

TEST_CASE("`hole` is a keyword, no longer a reserved word (reference §1.3)") {
    const azri::SourceFile source("f.azr", "hole\n");
    azri::DiagnosticSink sink;
    const std::vector<azri::Token> tokens = azri::lex(source, sink);
    CHECK(sink.all().empty());
    REQUIRE(tokens.size() == 3);
    CHECK(tokens[0].kind == azri::TokenKind::kw_hole);
}

TEST_CASE("a body of `hole` checks with exactly one AZ-H0001 line and exit 0") {
    const std::string text = f_program("F");
    const azri::SourceFile source("f.azr", text);
    const azri::CheckResult checked = azri::check_source(source);
    CHECK_FALSE(checked.has_errors());
    REQUIRE(checked.diagnostics.size() == 1);
    CHECK(azri::render_text(source, checked.diagnostics) == kTaskLine);

    const Outcome text_run = command(azri::Command::check, text);
    CHECK(text_run.code == 0);
    CHECK(text_run.out.empty());
    CHECK(text_run.err == kTaskLine);
}

TEST_CASE("the --json task carries expected, scope and effects as fields") {
    const std::string text = f_program("F");
    const std::size_t start = text.find("    hole\n") + 4;
    const std::string expected =
        "{\"code\":\"AZ-H0001\",\"severity\":\"hole\",\"message\":\"expected Int64; in scope: a: "
        "Int64; effects: none\",\"span\":{\"file\":\"f.azr\",\"start\":" +
        std::to_string(start) + ",\"end\":" + std::to_string(start + 4) +
        ",\"line\":6,\"column\":5,\"end_line\":6,\"end_column\":9},\"notes\":[],\"expected\":"
        "\"Int64\",\"scope\":[{\"name\":\"a\",\"type\":\"Int64\"}],\"effects\":[]}\n";
    const azri::SourceFile source("f.azr", text);
    const azri::CheckResult checked = azri::check_source(source);
    CHECK(azri::render_json(source, checked.diagnostics) == expected);

    const Outcome json_run = command(azri::Command::check, text, true);
    CHECK(json_run.code == 0);
    CHECK(json_run.err == expected);
}

TEST_CASE("expression holes take their expected type; the scope grows with each `let`") {
    const Staged staged = stage(program({"module S",
                                         "",
                                         "fn g(v: String) -> String",
                                         "effects: none",
                                         "{",
                                         "    return v",
                                         "}",
                                         "",
                                         "fn f(a: Int64) -> String",
                                         "effects: none",
                                         "{",
                                         "    let x: String = hole",
                                         "    let y: String = g(v: hole)",
                                         "    return hole",
                                         "}"}));
    CHECK_FALSE(staged.sink.has_errors());
    const std::vector<std::string> expected = {
        "expected String; in scope: a: Int64; effects: none",
        "expected String; in scope: a: Int64, x: String; effects: none",
        "expected String; in scope: a: Int64, x: String, y: String; effects: none"};
    CHECK(tasks(staged) == expected);
}

TEST_CASE("a hole without an expected type is AZ-E0306") {
    const std::string receiver = program({"module F",
                                          "",
                                          "fn f(a: Int64) -> Int64",
                                          "effects: none",
                                          "{",
                                          "    let n: Int64 = hole.length()",
                                          "    return n",
                                          "}"});
    CHECK(count_code(check(receiver), "AZ-E0306") > 0);
    const std::string untyped = program({"module F",
                                         "",
                                         "fn f(a: Int64) -> Int64",
                                         "effects: none",
                                         "{",
                                         "    let x = hole",
                                         "    return a",
                                         "}"});
    CHECK(count_code(check(untyped), "AZ-E0306") > 0);
}

TEST_CASE("a hole in a contract, or a hole statement that is not last, is AZ-E0112") {
    const std::string requires_hole = program({"module F",
                                               "",
                                               "fn f(a: Int64) -> Int64",
                                               "requires: hole",
                                               "effects: none",
                                               "{",
                                               "    return a",
                                               "}"});
    CHECK(count_code(check(requires_hole), "AZ-E0112") == 1);
    const std::string ensures_hole = program({"module F",
                                              "",
                                              "fn f(a: Int64) -> Int64",
                                              "ensures: hole",
                                              "effects: none",
                                              "{",
                                              "    return a",
                                              "}"});
    CHECK(count_code(check(ensures_hole), "AZ-E0112") == 1);
    const std::string not_last = program({"module F",
                                          "",
                                          "fn f(a: Int64) -> Int64",
                                          "effects: none",
                                          "{",
                                          "    hole",
                                          "    return a",
                                          "}"});
    CHECK(count_code(check(not_last), "AZ-E0112") == 1);
    const std::string nested = program({"module F",
                                        "",
                                        "fn f(a: Int64) -> Int64",
                                        "effects: none",
                                        "{",
                                        "    if a > 0 {",
                                        "        hole",
                                        "    }",
                                        "    return a",
                                        "}"});
    CHECK(count_code(check(nested), "AZ-E0112") == 1);
    const std::string in_case = program({"module F",
                                         "",
                                         "fn f(a: Int64) -> Int64",
                                         "effects: none",
                                         "{",
                                         "    return a",
                                         "}",
                                         "",
                                         "test f {",
                                         "    case \"label\":",
                                         "        hole",
                                         "}"});
    CHECK(count_code(check(in_case), "AZ-E0112") == 1);
}

TEST_CASE("the scope lists the parameters and locals visible at each hole") {
    const Staged staged = stage(program({"module S",
                                         "",
                                         "enum Pick { Num(Int64), Nothing }",
                                         "",
                                         "fn scope(items: Ref<Vector<Int64>>, pick: Pick) -> Int64",
                                         "effects: none",
                                         "{",
                                         "    let first: Int64 = 0",
                                         "    let sum: Int64 = hole",
                                         "    for item: Ref<Int64> in items {",
                                         "        let seen: Int64 = hole",
                                         "    }",
                                         "    match pick {",
                                         "        Pick.Num(n) => {",
                                         "            let again: Int64 = hole",
                                         "        }",
                                         "        Pick.Nothing => {",
                                         "        }",
                                         "    }",
                                         "    let last: Int64 = hole",
                                         "    return first",
                                         "}"}));
    CHECK_FALSE(staged.sink.has_errors());
    const std::string head = "expected Int64; in scope: items: Ref<Vector<Int64>>, pick: Pick, first: Int64";
    const std::vector<std::string> expected = {
        head + "; effects: none",
        head + ", sum: Int64, item: Ref<Int64>; effects: none",
        head + ", sum: Int64, n: Int64; effects: none",
        head + ", sum: Int64; effects: none"};
    CHECK(tasks(staged) == expected);
}

TEST_CASE("a function without names in scope says `in scope: none`") {
    const Staged staged = stage(program({"module S", "", "fn zero() -> Int64", "effects: none",
                                         "{", "    hole", "}"}));
    CHECK_FALSE(staged.sink.has_errors());
    const std::vector<std::string> expected = {"expected Int64; in scope: none; effects: none"};
    CHECK(tasks(staged) == expected);
}

TEST_CASE("only the innermost of shadowed names is listed") {
    // Shadowing is AZ-E0203, so a checked program never has it; the resolver
    // still records the holes, and the list keeps the innermost binding only.
    const Staged staged = stage(program({"module S",
                                         "",
                                         "fn f(a: Int64) -> Int64",
                                         "effects: none",
                                         "{",
                                         "    let b: Int64 = 1",
                                         "    if true {",
                                         "        let a: Int64 = 2",
                                         "        let c: Int64 = hole",
                                         "    }",
                                         "    return b",
                                         "}"}),
                                false);
    REQUIRE(staged.resolved.holes.size() == 1);
    const std::vector<std::uint32_t>& visible = staged.resolved.holes.front().locals;
    REQUIRE(visible.size() == 2);
    CHECK(staged.resolved.locals[visible[0]].name == "b");
    CHECK(staged.resolved.locals[visible[1]].name == "a");
    CHECK(staged.resolved.locals[visible[1]].kind == azri::LocalKind::let);
}

TEST_CASE("a hole statement is allowed in a Unit function and lists the declared effects") {
    const Staged staged = stage(program({"module S",
                                         "",
                                         "fn p(path: String) -> Unit",
                                         "effects: io.stdout, io.fs",
                                         "{",
                                         "    hole",
                                         "}"}));
    // A hole may use the declared effects, so they are not AZ-E0502.
    CHECK_FALSE(staged.sink.has_errors());
    const std::vector<std::string> expected = {
        "expected Unit; in scope: path: String; effects: io.stdout, io.fs"};
    CHECK(tasks(staged) == expected);
}

TEST_CASE("run and test refuse a program with a hole: AZ-E0111 per hole, nothing runs") {
    const std::string text = f_program("F");
    const std::string refusal =
        "error[AZ-E0111]: f.azr:6:5-6:9: unfilled hole: expected Int64; `azri run` and `azri "
        "test` need a program without holes\n";
    for (const azri::Command which : {azri::Command::run, azri::Command::test}) {
        const Outcome refused = command(which, text);
        CHECK(refused.code == 3);
        CHECK(refused.out.empty());
        CHECK(refused.err == refusal);
    }
}

TEST_CASE("a file with holes round-trips through the formatter unchanged") {
    const std::string text = f_program("F");
    const azri::SourceFile source("f.azr", text);
    azri::DiagnosticSink sink;
    const std::vector<azri::Token> tokens = azri::lex(source, sink);
    const azri::ast::File tree = azri::parse(source, tokens, sink);
    CHECK_FALSE(sink.has_errors());
    CHECK(azri::format_file(source, tree) == text);
}

TEST_CASE("the MCP check tool shows the hole line; run and test refuse") {
    const Scratch scratch;
    write_bytes(scratch.directory() / "holey.azr", f_program("Holey"));
    azri::Workspace workspace(scratch.directory());

    const azri::Reply checked = workspace.check("holey.azr");
    CHECK(checked.ok);
    CHECK(checked.text ==
          "hole[AZ-H0001]: holey.azr:6:5-6:9: expected Int64; in scope: a: Int64; effects: none\n");

    const azri::Reply run = workspace.run("holey.azr", {});
    CHECK(run.ok);
    CHECK(run.text.rfind("exit 3\n", 0) == 0);
    CHECK(run.text.find("error[AZ-E0111]: holey.azr:6:5-6:9: unfilled hole") != std::string::npos);

    const azri::Reply test = workspace.test("holey.azr");
    CHECK(test.ok);
    CHECK(test.text.rfind("exit 3\n", 0) == 0);
    CHECK(test.text.find("error[AZ-E0111]: holey.azr:6:5-6:9: unfilled hole") != std::string::npos);
}
