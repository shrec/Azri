// Tests of the command line (reference §8), in-process through run_cli. Files a
// test writes live under `.scratch/cli_test/` of the source tree and are removed
// when the test ends.

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <regex>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <doctest.h>

#include "azri/ast.hpp"
#include "azri/cli.hpp"
#include "azri/diag.hpp"
#include "azri/format.hpp"
#include "azri/hash.hpp"
#include "azri/json.hpp"
#include "azri/lexer.hpp"
#include "azri/parser.hpp"
#include "azri/receipts.hpp"
#include "azri/source.hpp"
#include "azri/token.hpp"
#include "azri/version.hpp"
#include "scratch_dir.hpp"

namespace {

namespace fs = std::filesystem;

constexpr std::string_view kUsage =
    "usage: azri --version\n"
    "       azri check [--json] <file.azr>\n"
    "       azri run [--json] <file.azr> [program-args...]\n"
    "       azri test [--json] <file.azr>\n"
    "       azri fmt <file.azr>\n"
    "       azri fix [--json] <file.azr>\n";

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

struct Outcome {
    int code = 0;
    std::string out;
    std::string err;
};

// Runs the CLI with `words`, which stay alive for the whole call.
Outcome cli(const std::vector<std::string>& words) {
    const std::vector<std::string_view> args(words.begin(), words.end());
    std::ostringstream out;
    std::ostringstream err;
    Outcome outcome;
    outcome.code = azri::run_cli(args, out, err);
    outcome.out = out.str();
    outcome.err = err.str();
    return outcome;
}

std::string example(const char* name) {
    return std::string(AZRI_SOURCE_DIR "/examples/") + name;
}

std::string program(std::initializer_list<std::string_view> lines) {
    std::string text;
    for (const std::string_view line : lines) {
        text += line;
        text += '\n';
    }
    return text;
}

std::string read_bytes(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

// A unique directory of the source tree's `.scratch/` per instance (scratch_dir.hpp),
// removed with its files.
class Scratch {
public:
    Scratch() : dir_("cli_test") {}

    std::string directory() const { return dir_.path().generic_string(); }

    std::string path(const std::string& name) const { return directory() + "/" + name; }

    std::string write(const std::string& name, const std::string& content) const {
        const std::string target = path(name);
        std::ofstream file(target, std::ios::binary | std::ios::trunc);
        file.write(content.data(), static_cast<std::streamsize>(content.size()));
        return target;
    }

private:
    azri_test::ScratchDir dir_;
};

std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> lines;
    std::istringstream stream(text);
    std::string line;
    while (std::getline(stream, line)) {
        lines.push_back(line);
    }
    return lines;
}

// The canonical layout of `text` as the file `name`, which must lex and parse
// without a diagnostic.
std::string canonical(const std::string& name, const std::string& text) {
    const azri::SourceFile source(name, text);
    azri::DiagnosticSink sink;
    const std::vector<azri::Token> tokens = azri::lex(source, sink);
    const azri::ast::File tree = azri::parse(source, tokens, sink);
    REQUIRE_FALSE(sink.has_errors());
    return azri::format_file(source, tree);
}

// Each fixture's module line is the stem of the file it is written to (§5.1).
const std::string kHello = program({
    "module Hello",
    "",
    "entry main() -> ExitCode",
    "effects: io.stdout",
    "{",
    "    print(text: \"hello\")",
    "    return ExitCode.Success",
    "}",
});

const std::string kFailure = program({
    "module Failure",
    "",
    "entry main() -> ExitCode",
    "effects: none",
    "{",
    "    return ExitCode.Failure",
    "}",
});

const std::string kTypeError = program({
    "module TypeError",
    "",
    "entry main() -> ExitCode",
    "effects: io.stdout",
    "{",
    "    print(text: \"before\")",
    "    let value: Int64 = \"text\"",
    "    return ExitCode.Success",
    "}",
});

const std::string kOverflow = program({
    "module Overflow",
    "",
    "entry main() -> ExitCode",
    "effects: io.stdout",
    "{",
    "    print(text: \"before\")",
    "    let big: Int64 = 9223372036854775807",
    "    let more: Int64 = big + 1",
    "    print(text: more.to_string())",
    "    return ExitCode.Success",
    "}",
});

const std::string kTwoCases = program({
    "module TwoCases",
    "",
    "fn double(value: Int64) -> Int64",
    "effects: none",
    "{",
    "    return value * 2",
    "}",
    "",
    "test double {",
    "    case \"right\":",
    "        let two: Int64 = 2",
    "        expect double(value: two) == 4",
    "    case \"wrong\":",
    "        let one: Int64 = 1",
    "        expect double(value: one) == 3",
    "}",
});

}  // namespace

TEST_CASE("--version prints name and version") {
    std::ostringstream out, err;
    std::array<std::string_view, 1> args{"--version"};
    CHECK(azri::run_cli(args, out, err) == 0);
    // `azri <project version>+<12 hex of HEAD>[.dirty]`, or `+unknown` without git.
    const std::regex format(R"(azri 0\.0\.0\+([0-9a-f]{12}(\.dirty)?|unknown)\n)");
    CHECK(std::regex_match(out.str(), format));
    CHECK(out.str() == "azri " + std::string(azri::version) + "\n");
    CHECK(err.str().empty());
}

TEST_CASE("no arguments prints usage to stderr and exits 2") {
    std::ostringstream out, err;
    CHECK(azri::run_cli({}, out, err) == 2);
    CHECK(out.str().empty());
    CHECK(err.str() == kUsage);
}

TEST_CASE("unknown command is reported and exits 2") {
    std::ostringstream out, err;
    std::array<std::string_view, 1> args{"frobnicate"};
    CHECK(azri::run_cli(args, out, err) == 2);
    CHECK(out.str().empty());
    CHECK(err.str() == "azri: unknown command 'frobnicate'\n" + std::string(kUsage));
}

TEST_CASE("check examples/calculator.azr prints nothing and exits 0") {
    for (const bool json : {false, true}) {
        std::vector<std::string> words{"check"};
        if (json) {
            words.push_back("--json");
        }
        words.push_back(example("calculator.azr"));
        const Outcome outcome = cli(words);
        CHECK(outcome.code == 0);
        CHECK(outcome.out.empty());
        CHECK(outcome.err.empty());
    }
}

TEST_CASE("run examples/calculator.azr prints exactly the reference 8.4 stdout") {
    const Outcome outcome = cli({"run", example("calculator.azr")});
    CHECK(outcome.code == 0);
    CHECK(outcome.out == kCalculatorStdout);
    CHECK(outcome.err.empty());
}

TEST_CASE("test examples/calculator.azr prints exactly the reference 8.4 report") {
    const Outcome outcome = cli({"test", example("calculator.azr")});
    CHECK(outcome.code == 0);
    CHECK(outcome.out == kCalculatorReport);
    CHECK(outcome.err.empty());
}

TEST_CASE("a type error runs nothing and exits 3 for run and test") {
    const Scratch scratch;
    const std::string path = scratch.write("type_error.azr", kTypeError);
    for (const char* command : {"run", "test"}) {
        CAPTURE(command);
        const Outcome outcome = cli({command, path});
        CHECK(outcome.code == 3);
        CHECK(outcome.out.empty());
        CHECK(outcome.err.find("AZ-E0301") != std::string::npos);
    }
}

TEST_CASE("check --json prints one JSON object per line on stderr") {
    const Scratch scratch;
    const std::string path = scratch.write("type_error.azr", kTypeError);
    const Outcome outcome = cli({"check", "--json", path});
    CHECK(outcome.code == 3);
    CHECK(outcome.out.empty());
    const std::vector<std::string> lines = lines_of(outcome.err);
    REQUIRE_FALSE(lines.empty());
    for (const std::string& line : lines) {
        CAPTURE(line);
        REQUIRE_FALSE(line.empty());
        CHECK(line.front() == '{');
        CHECK(line.back() == '}');
    }
    const Outcome text = cli({"check", path});
    CHECK(text.code == 3);
    CHECK(text.err.find("AZ-E0301") != std::string::npos);
    CHECK(text.err.front() != '{');
}

TEST_CASE("a program that returns ExitCode.Failure exits 1") {
    const Scratch scratch;
    const Outcome outcome = cli({"run", scratch.write("failure.azr", kFailure)});
    CHECK(outcome.code == 1);
    CHECK(outcome.out.empty());
    CHECK(outcome.err.empty());
}

TEST_CASE("a panic exits 4 with the report on stderr and the output before it on stdout") {
    const Scratch scratch;
    const Outcome outcome = cli({"run", scratch.write("overflow.azr", kOverflow)});
    CHECK(outcome.code == 4);
    CHECK(outcome.out == "before\n");
    CHECK(outcome.err.find("[AZ-P0001]") != std::string::npos);
    CHECK(outcome.err.find("integer overflow") != std::string::npos);
}

TEST_CASE("run passes the words after the path to the program") {
    const Scratch scratch;
    const Outcome outcome = cli({"run", scratch.write("hello.azr", kHello), "--json", "x"});
    CHECK(outcome.code == 0);
    CHECK(outcome.out == "hello\n");
    CHECK(outcome.err.empty());
}

TEST_CASE("run without an entry exits 3 with AZ-E0701, test and check accept it") {
    const Scratch scratch;
    const std::string path = scratch.write("two_cases.azr", kTwoCases);
    const Outcome run = cli({"run", path});
    CHECK(run.code == 3);
    CHECK(run.out.empty());
    CHECK(run.err.find("AZ-E0701") != std::string::npos);
    CHECK(cli({"check", path}).code == 0);
}

TEST_CASE("test reports a failed case with its location and exits 1") {
    const Scratch scratch;
    const std::string path = scratch.write("two_cases.azr", kTwoCases);
    const azri::SourceFile source(path, kTwoCases);
    const azri::LineColumn at = source.location(
        static_cast<std::uint32_t>(kTwoCases.find("expect double(value: one)")));
    const Outcome outcome = cli({"test", path});
    CHECK(outcome.code == 1);
    CHECK(outcome.out == "pass double \"right\"\n"
                         "fail double \"wrong\" at " +
                             path + ":" + std::to_string(at.line) + ":" +
                             std::to_string(at.column) +
                             "\n"
                             "test result: 1 passed, 1 failed, 2 executed\n");
    CHECK(outcome.err.empty());
}

TEST_CASE("test with zero executed cases is not a pass") {
    const Scratch scratch;
    const Outcome outcome = cli({"test", scratch.write("hello.azr", kHello)});
    CHECK(outcome.code == 1);
    CHECK(outcome.out == "test result: 0 passed, 0 failed, 0 executed\n");
    CHECK(outcome.err.empty());
}

TEST_CASE("a path without the .azr extension is a usage error") {
    const Outcome outcome = cli({"check", "notes.txt"});
    CHECK(outcome.code == 2);
    CHECK(outcome.out.empty());
    CHECK(outcome.err == "azri: file 'notes.txt' does not end in .azr\n" + std::string(kUsage));
}

TEST_CASE("a missing file is a usage error with a reason line") {
    const Scratch scratch;
    const std::string path = scratch.path("absent.azr");
    for (const char* command : {"check", "run", "test", "fmt"}) {
        CAPTURE(command);
        const Outcome outcome = cli({command, path});
        CHECK(outcome.code == 2);
        CHECK(outcome.out.empty());
        CHECK(outcome.err ==
              "azri: cannot read '" + path + "': no such file\n" + std::string(kUsage));
    }
}

TEST_CASE("a directory named like a source file is unreadable") {
    const Scratch scratch;
    const std::string path = scratch.path("directory.azr");
    fs::create_directories(path);
    const Outcome outcome = cli({"check", path});
    CHECK(outcome.code == 2);
    CHECK(outcome.out.empty());
    CHECK(outcome.err ==
          "azri: cannot read '" + path + "': not a regular file\n" + std::string(kUsage));
}

TEST_CASE("wrong arguments are usage errors") {
    const Scratch scratch;
    const std::string path = scratch.write("hello.azr", kHello);
    const Outcome missing = cli({"check"});
    CHECK(missing.code == 2);
    CHECK(missing.err == "azri: missing file argument\n" + std::string(kUsage));
    const Outcome extra = cli({"check", path, "extra"});
    CHECK(extra.code == 2);
    CHECK(extra.err == "azri: unexpected argument 'extra'\n" + std::string(kUsage));
    const Outcome fmt_json = cli({"fmt", "--json", path});
    CHECK(fmt_json.code == 2);
    CHECK(fmt_json.err == "azri: unknown option '--json'\n" + std::string(kUsage));
    const Outcome unknown = cli({"test", "--verbose", path});
    CHECK(unknown.code == 2);
    CHECK(unknown.err == "azri: unknown option '--verbose'\n" + std::string(kUsage));
    CHECK(unknown.out.empty());
}

TEST_CASE("fmt leaves a file with a syntax error byte-identical") {
    const Scratch scratch;
    const std::string text = program({"module Broken", "", "fn (", ""});
    const std::string path = scratch.write("broken.azr", text);
    const Outcome outcome = cli({"fmt", path});
    CHECK(outcome.code == 3);
    CHECK(outcome.out.empty());
    CHECK_FALSE(outcome.err.empty());
    CHECK(read_bytes(path) == text);
}

TEST_CASE("fmt rewrites a misformatted file and prints nothing") {
    const Scratch scratch;
    const std::string text = program({
        "module Misformatted",
        "",
        "entry main() -> ExitCode",
        "effects: none",
        "{",
        "  return ExitCode.Failure",
        "}",
    });
    const std::string expected = canonical("misformatted.azr", text);
    REQUIRE(expected != text);
    const std::string path = scratch.write("misformatted.azr", text);
    const Outcome first = cli({"fmt", path});
    CHECK(first.code == 0);
    CHECK(first.out.empty());
    CHECK(first.err.empty());
    CHECK(read_bytes(path) == expected);
    const Outcome second = cli({"fmt", path});
    CHECK(second.code == 0);
    CHECK(second.out.empty());
    CHECK(second.err.empty());
    CHECK(read_bytes(path) == expected);
}

TEST_CASE("AZ-E0106 a module line that does not match the file stem fails check through the CLI") {
    const Scratch scratch;
    const std::string text = program({
        "module Test",
        "",
        "entry main() -> ExitCode",
        "effects: none",
        "{",
        "    return ExitCode.Success",
        "}",
    });
    const Outcome outcome = cli({"check", scratch.write("mismatch.azr", text)});
    CHECK(outcome.code == 3);
    CHECK(outcome.out.empty());
    CHECK(outcome.err.find("AZ-E0106") != std::string::npos);
}

TEST_CASE("AZ-E0007 a misformatted file exits 3 for check, run and test and executes nothing") {
    const Scratch scratch;
    // kHello with a two-space indent; the module line matches the stem (§5.1).
    const std::string text = program({
        "module Layout",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout",
        "{",
        "  print(text: \"hello\")",
        "  return ExitCode.Success",
        "}",
    });
    const std::string path = scratch.write("layout.azr", text);
    for (const char* command : {"check", "run", "test"}) {
        CAPTURE(command);
        const Outcome outcome = cli({command, path});
        CHECK(outcome.code == 3);
        CHECK(outcome.out.empty());
        CHECK(outcome.err.find("AZ-E0007") != std::string::npos);
    }
    CHECK(read_bytes(path) == text);
    // `fmt` repairs it and every command then accepts the file.
    CHECK(cli({"fmt", path}).code == 0);
    CHECK(cli({"check", path}).code == 0);
    const Outcome run = cli({"run", path});
    CHECK(run.code == 0);
    CHECK(run.out == "hello\n");
}

TEST_CASE("run --json writes the panic report as one JSON line on stderr") {
    const Scratch scratch;
    const std::string path = scratch.write("overflow.azr", kOverflow);
    const Outcome outcome = cli({"run", "--json", path});
    CHECK(outcome.code == 4);
    CHECK(outcome.out == "before\n");
    const std::vector<std::string> lines = lines_of(outcome.err);
    REQUIRE(lines.size() == 1);
    CHECK(lines.front().front() == '{');
    CHECK(lines.front().back() == '}');
    CHECK(lines.front().find("AZ-P0001") != std::string::npos);
    CHECK(lines.front().find("\"severity\":\"panic\"") != std::string::npos);
    CHECK(lines.front().find("\"notes\":[{\"message\":\"at main\"") != std::string::npos);
    // Without --json the text report is unchanged.
    const Outcome text = cli({"run", path});
    CHECK(text.code == 4);
    CHECK(text.err.find("panic[AZ-P0001]") != std::string::npos);
    CHECK(text.err.front() != '{');
}

TEST_CASE("run --json lists the call stack innermost first as notes") {
    const Scratch scratch;
    const std::string text = program({
        "module NestedPanic",
        "",
        "fn divide(left: Int64, right: Int64) -> Int64",
        "effects: none",
        "{",
        "    return left / right",
        "}",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout",
        "{",
        "    let quotient: Int64 = divide(left: 10, right: 0)",
        "    print(text: quotient.to_string())",
        "    return ExitCode.Success",
        "}",
    });
    const Outcome outcome = cli({"run", "--json", scratch.write("nested_panic.azr", text)});
    CHECK(outcome.code == 4);
    const std::vector<std::string> lines = lines_of(outcome.err);
    REQUIRE(lines.size() == 1);
    CHECK(lines.front().find("AZ-P0002") != std::string::npos);
    const std::size_t inner = lines.front().find("\"message\":\"at divide\"");
    const std::size_t outer = lines.front().find("\"message\":\"at main\"");
    REQUIRE(inner != std::string::npos);
    REQUIRE(outer != std::string::npos);
    CHECK(inner < outer);
}

// A receipt r1 in `.azri/receipts.jsonl` of the scratch directory listing `file`
// with the hash of `text` as its `after`.
static void write_receipt(const Scratch& scratch, const std::string& file,
                          const std::string& text) {
    azri::Json::Object entry;
    entry.emplace_back("path", azri::Json::make_string(file));
    entry.emplace_back("before", azri::Json::make_null());
    entry.emplace_back("after", azri::Json::make_string(azri::hash16(text)));
    for (const char* list : {"added", "changed", "removed"}) {
        entry.emplace_back(list, azri::Json::make_array());
    }
    azri::Json::Object receipt;
    receipt.emplace_back("author", azri::Json::make_string("tester"));
    receipt.emplace_back("task", azri::Json::make_null());
    receipt.emplace_back("files", azri::Json::make_array({azri::Json::make_object(entry)}));
    receipt.emplace_back("diff", azri::Json::make_string(""));
    azri::append_receipt(fs::path(scratch.directory()), azri::Json::make_object(receipt));
}

TEST_CASE("AZ-W0002 a file changed outside the edit API warns and never changes the exit code") {
    const Scratch scratch;
    const std::string path = scratch.write("hello.azr", kHello);
    const std::string other = scratch.write("failure.azr", kFailure);
    // No receipt yet: nothing to report.
    CHECK(cli({"check", path}).err.empty());
    write_receipt(scratch, "hello.azr", kHello);
    const Outcome unchanged = cli({"check", path});
    CHECK(unchanged.code == 0);
    CHECK(unchanged.err.empty());

    // A byte change outside the edit API; the file stays canonical and error-free.
    std::string changed = kHello;
    changed.replace(changed.find("hello"), 5, "hullo");
    scratch.write("hello.azr", changed);
    const std::optional<azri::Diagnostic> warning = azri::receipt_warning(path);
    REQUIRE(warning.has_value());
    CHECK(warning->code == "AZ-W0002");
    CHECK(warning->severity == azri::Severity::warning);
    CHECK(warning->message == "file changed outside the edit API since receipt r1");
    CHECK(warning->span.start == 0);
    CHECK(warning->span.end == 0);
    const std::string expected = azri::render_text(azri::SourceFile(path, changed), {*warning});

    const Outcome check = cli({"check", path});
    CHECK(check.code == 0);
    CHECK(check.out.empty());
    CHECK(check.err == expected);
    const Outcome run = cli({"run", path});
    CHECK(run.code == 0);
    CHECK(run.out == "hullo\n");
    CHECK(run.err == expected);
    const Outcome test = cli({"test", path});
    CHECK(test.code == 1);  // no case executed, as for any file without tests
    CHECK(test.err == expected);
    const Outcome json = cli({"check", "--json", path});
    CHECK(json.code == 0);
    CHECK(json.err.front() == '{');
    CHECK(json.err.find("AZ-W0002") != std::string::npos);
    // A file no receipt lists stays silent.
    CHECK(cli({"check", other}).err.empty());
}

namespace {

// Programs of several modules (modules M1-3, reference §8.1).
constexpr std::string_view kBookshopStdout =
    "novel 1080 sold\n"
    "poetry 800 sold\n"
    "poetry 720 out of stock\n"
    "no book 7\n"
    "copies of book 1 left: 1\n";

// The root `main.azr` of a program below the source tree, spelled with the
// platform's separator (`\` on Windows, `/` elsewhere), and the directory prefix
// that every module path of its program starts with.
struct Root {
    std::string path;
    std::string prefix;
};

Root module_root(std::initializer_list<const char*> directories) {
    fs::path path(AZRI_SOURCE_DIR);
    for (const char* directory : directories) {
        path /= directory;
    }
    path /= "main.azr";
    const std::string text = path.string();
    return Root{text, text.substr(0, text.size() - std::string_view("main.azr").size())};
}

}  // namespace

TEST_CASE("run examples/bookshop/main.azr links its modules and prints the expected stdout") {
    const Root root = module_root({"examples", "bookshop"});
    const Outcome outcome = cli({"run", root.path});
    CHECK(outcome.code == 0);
    CHECK(outcome.out == kBookshopStdout);
    CHECK(outcome.err.empty());
    const Outcome check = cli({"check", root.path});
    CHECK(check.code == 0);
    CHECK(check.out.empty());
    CHECK(check.err.empty());
}

TEST_CASE("test examples/bookshop/main.azr runs every module's cases, dependencies first") {
    // Program::order: Pricing, then Catalog (which uses Pricing), then Stock, then
    // the root; each module's cases in source order, each line naming its file.
    const Root root = module_root({"examples", "bookshop"});
    const std::string pricing = root.prefix + "pricing.azr";
    const std::string catalog = root.prefix + "catalog.azr";
    const std::string stock = root.prefix + "stock.azr";
    const Outcome outcome = cli({"test", root.path});
    CHECK(outcome.code == 0);
    CHECK(outcome.out ==
          "pass price_for \"regular pays the list price\" in " + pricing + "\n" +
              "pass price_for \"a member saves ten percent\" in " + pricing + "\n" +
              "pass book_by_id \"an unknown id finds nothing\" in " + catalog + "\n" +
              "pass sale_price \"a member pays less\" in " + catalog + "\n" +
              "pass sell \"the last copy sells once\" in " + stock + "\n" +
              "pass on_hand \"an unknown id has none\" in " + stock + "\n" +
              "pass outcome_text \"names a sale\" in " + root.path + "\n" +
              "test result: 7 passed, 0 failed, 7 executed\n");
    CHECK(outcome.err.empty());
}

TEST_CASE("a panic in a module other than the root gives that module's file:line") {
    const Root root = module_root({"tests", "modules", "run_panic"});
    const std::string tally = root.prefix + "tally.azr";
    const Outcome text = cli({"run", root.path});
    CHECK(text.code == 4);
    CHECK(text.out == "before\n");
    CAPTURE(text.err);
    CHECK(text.err.find("panic[AZ-P0002]: " + tally + ":6:") == 0);
    CHECK(text.err.find("\n  at Tally.share " + tally + ":6:") != std::string::npos);
    CHECK(text.err.find("\n  at main " + root.path + ":9:") != std::string::npos);
    // Under --json each frame's note spans its own file.
    const Outcome json = cli({"run", "--json", root.path});
    CHECK(json.code == 4);
    const std::vector<std::string> lines = lines_of(json.err);
    REQUIRE(lines.size() == 1);
    const std::string& line = lines.front();
    const std::size_t inner = line.find("\"message\":\"at Tally.share\"");
    const std::size_t outer = line.find("\"message\":\"at main\"");
    REQUIRE(inner != std::string::npos);
    REQUIRE(outer != std::string::npos);
    CHECK(line.find("tally.azr\",\"start\"", inner) < outer);
    CHECK(line.find("main.azr\",\"start\"", outer) != std::string::npos);
}

TEST_CASE("a failing case in a module other than the root is reported with its file") {
    const Root root = module_root({"tests", "modules", "test_fail"});
    const std::string gauge = root.prefix + "gauge.azr";
    const std::string text = read_bytes(gauge);
    REQUIRE_FALSE(text.empty());
    const azri::LineColumn at = azri::SourceFile(gauge, text).location(
        static_cast<std::uint32_t>(text.find("expect double(value: 2) == 5")));
    const Outcome outcome = cli({"test", root.path});
    CHECK(outcome.code == 1);
    CHECK(outcome.out == "pass double \"right\" in " + gauge + "\n" + "fail double \"wrong\" at " +
                             gauge + ":" + std::to_string(at.line) + ":" +
                             std::to_string(at.column) + "\n" +
                             "test result: 1 passed, 1 failed, 2 executed\n");
    CHECK(outcome.err.empty());
}
