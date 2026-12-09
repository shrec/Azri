// The one call rule (Docs/specs/2026-12-09-azri-regularity.md §3, Docs/plans/2026-12-09-azri-r1-3-named-all.md):
// every call of a user function, built-in function, built-in method or string method
// names its arguments in declaration order. Variant constructors and patterns stay
// positional.

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <doctest.h>

#include "azri/ast.hpp"
#include "azri/cli.hpp"
#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/format.hpp"
#include "azri/lexer.hpp"
#include "azri/parser.hpp"
#include "azri/source.hpp"
#include "azri/token.hpp"

namespace {

// The canonical layout of `text` (reference §1.8), so a program written here is
// never rejected for its layout; unchanged when it does not parse.
std::string canonical(const std::string& text) {
    const azri::SourceFile source("main.azr", text);
    azri::DiagnosticSink sink;
    const std::vector<azri::Token> tokens = azri::lex(source, sink);
    const azri::ast::File tree = azri::parse(source, tokens, sink);
    return sink.has_errors() ? text : azri::format_file(source, tree);
}

struct Outcome {
    std::string text;  // the canonical text that was checked
    std::vector<azri::Diagnostic> diagnostics;
};

Outcome check(const std::string& text) {
    Outcome outcome;
    outcome.text = canonical(text);
    const azri::SourceFile source("main.azr", outcome.text);
    outcome.diagnostics = azri::check_source(source).diagnostics;
    return outcome;
}

const azri::Diagnostic* find_code(const Outcome& outcome, std::string_view code) {
    for (const azri::Diagnostic& diagnostic : outcome.diagnostics) {
        if (diagnostic.code == code) {
            return &diagnostic;
        }
    }
    return nullptr;
}

bool has_errors(const Outcome& outcome) {
    return std::any_of(outcome.diagnostics.begin(), outcome.diagnostics.end(),
                       [](const azri::Diagnostic& diagnostic) {
                           return diagnostic.severity == azri::Severity::error;
                       });
}

std::string describe(const Outcome& outcome) {
    std::string out;
    for (const azri::Diagnostic& diagnostic : outcome.diagnostics) {
        out += diagnostic.code + ": " + diagnostic.message + "; ";
    }
    return out.empty() ? "no diagnostics" : out;
}

// The text after the fix of the first diagnostic with `code`; empty when it has none.
std::string apply_first_fix(const Outcome& outcome, std::string_view code) {
    const azri::Diagnostic* diagnostic = find_code(outcome, code);
    if (diagnostic == nullptr || !diagnostic->fix) {
        return {};
    }
    return azri::apply_fix(outcome.text, *diagnostic->fix);
}

// A module with the user function `add(a, b)` and an `entry main` that runs `statements`.
std::string program(const std::string& statements, const std::string& effects = "none") {
    return "module Main\n\nfn add(a: Int64, b: Int64) -> Int64\neffects: none\n{\n"
           "    return a + b\n}\n\nentry main() -> ExitCode\neffects: " +
           effects + "\n{\n" + statements + "\n    return ExitCode.Success\n}\n";
}

// One kind of call, written positionally and with names.
struct Kind {
    const char* name;
    const char* setup;       // statements before the call
    const char* positional;  // the call statement written positionally
    const char* named;       // the same call statement written with names
    const char* effects;
};

const std::vector<Kind>& kinds() {
    static const std::vector<Kind> table{
        {"user function", "", "let total: Int64 = add(1, 2)", "let total: Int64 = add(a: 1, b: 2)",
         "none"},
        {"built-in function", "let x: Int64 = 1\nlet y: Int64 = 2",
         "let sum: Option<Int64> = checked_add(x, y)",
         "let sum: Option<Int64> = checked_add(a: x, b: y)", "none"},
        {"unary built-in function", "let x: Int64 = 1", "let flipped: Int64 = wrapping_neg(x)",
         "let flipped: Int64 = wrapping_neg(a: x)", "none"},
        {"built-in function with an effect", "", "print(\"hi\")", "print(text: \"hi\")",
         "io.stdout"},
        {"is_ascii function", "let code: Int64 = 65", "let digit: Bool = is_ascii_digit(code)",
         "let digit: Bool = is_ascii_digit(byte: code)", "none"},
        {"string method", "let text: String = \"hello world\"",
         "let part: String = text.slice(0, 5)", "let part: String = text.slice(start: 0, end: 5)",
         "none"},
        {"string method with a string", "let text: String = \"hello\"",
         "let both: String = text.concat(\" world\")",
         "let both: String = text.concat(other: \" world\")", "none"},
        {"vector method", "let mut v: Vector<Int64> = Vector<Int64>.empty()", "v.push(1)",
         "v.push(x: 1)", "none"},
        {"type-qualified operation", "let small: Int32 = 7",
         "let wide: Int64 = Int64.from(small)", "let wide: Int64 = Int64.from(x: small)", "none"},
        {"checked_from", "let big: Int64 = 5", "let small: Option<Int32> = Int32.checked_from(big)",
         "let small: Option<Int32> = Int32.checked_from(x: big)", "none"},
    };
    return table;
}

std::string statements_of(const Kind& kind, bool named) {
    return std::string(kind.setup) + "\n" + (named ? kind.named : kind.positional);
}

Outcome check_kind(const Kind& kind, bool named) {
    return check(program(statements_of(kind, named), kind.effects));
}

// A call written wrongly, and the text its fix must produce (empty: no fix expected).
struct Wrong {
    const char* name;
    const char* setup;
    const char* written;
    const char* fixed;
};

}  // namespace

TEST_CASE("call rule: every kind of call takes named arguments") {
    for (const Kind& kind : kinds()) {
        INFO(kind.name);
        const Outcome named = check_kind(kind, true);
        CHECK_MESSAGE(!has_errors(named), describe(named));
        const Outcome positional = check_kind(kind, false);
        const azri::Diagnostic* wrong = find_code(positional, "AZ-E0107");
        REQUIRE_MESSAGE(wrong != nullptr, describe(positional));
        CHECK(wrong->message.find("takes named arguments") != std::string::npos);
        CHECK(wrong->message.find("all positional or all named") == std::string::npos);
        // The fix adds the parameter names: exactly the named spelling.
        CHECK(apply_first_fix(positional, "AZ-E0107") ==
              canonical(program(statements_of(kind, true), kind.effects)));
    }
}

TEST_CASE("call rule: a mix of positional and named arguments is AZ-E0107 and the fix names them") {
    const std::vector<Wrong> cases{
        {"user function, name last", "", "let total: Int64 = add(1, b: 2)",
         "let total: Int64 = add(a: 1, b: 2)"},
        {"user function, name first", "", "let total: Int64 = add(a: 1, 2)",
         "let total: Int64 = add(a: 1, b: 2)"},
        {"string method", "let text: String = \"hello world\"",
         "let part: String = text.slice(0, end: 5)",
         "let part: String = text.slice(start: 0, end: 5)"},
        {"built-in function", "let x: Int64 = 1\nlet y: Int64 = 2",
         "let sum: Option<Int64> = checked_add(x, b: y)",
         "let sum: Option<Int64> = checked_add(a: x, b: y)"},
    };
    for (const Wrong& wrong : cases) {
        INFO(wrong.name);
        const Outcome outcome = check(program(std::string(wrong.setup) + "\n" + wrong.written));
        const azri::Diagnostic* mixed = find_code(outcome, "AZ-E0107");
        REQUIRE_MESSAGE(mixed != nullptr, describe(outcome));
        CHECK(mixed->message.find("takes named arguments") != std::string::npos);
        const std::string expected =
            canonical(program(std::string(wrong.setup) + "\n" + wrong.fixed));
        CHECK(apply_first_fix(outcome, "AZ-E0107") == expected);
    }
}

TEST_CASE("call rule: wrong or misordered names are AZ-E0108; AZ-E0308 keeps the count") {
    const std::vector<Wrong> cases{
        {"user function, unknown names", "", "let total: Int64 = add(x: 1, y: 2)", ""},
        {"user function, misordered", "", "let total: Int64 = add(b: 2, a: 1)",
         "let total: Int64 = add(a: 1, b: 2)"},
        {"user function, duplicate", "", "let total: Int64 = add(a: 1, a: 2)", ""},
        {"string method, unknown name", "let text: String = \"hello world\"",
         "let part: String = text.slice(begin: 0, end: 5)", ""},
        {"string method, misordered", "let text: String = \"hello world\"",
         "let part: String = text.slice(end: 5, start: 0)",
         "let part: String = text.slice(start: 0, end: 5)"},
        {"built-in function, unknown name", "let x: Int64 = 1\nlet y: Int64 = 2",
         "let sum: Option<Int64> = checked_add(a: x, c: y)", ""},
        {"built-in function, misordered", "let x: Int64 = 1\nlet y: Int64 = 2",
         "let sum: Option<Int64> = checked_add(b: y, a: x)",
         "let sum: Option<Int64> = checked_add(a: x, b: y)"},
    };
    for (const Wrong& wrong : cases) {
        INFO(wrong.name);
        const Outcome outcome = check(program(std::string(wrong.setup) + "\n" + wrong.written));
        CHECK_MESSAGE(find_code(outcome, "AZ-E0108") != nullptr, describe(outcome));
        CHECK(find_code(outcome, "AZ-E0107") == nullptr);
        if (std::string_view(wrong.fixed).empty()) {
            CHECK_FALSE(find_code(outcome, "AZ-E0108")->fix.has_value());
            continue;
        }
        const std::string expected =
            canonical(program(std::string(wrong.setup) + "\n" + wrong.fixed));
        CHECK(apply_first_fix(outcome, "AZ-E0108") == expected);
    }
    const Outcome count = check(program("let total: Int64 = add(a: 1)"));
    CHECK_MESSAGE(find_code(count, "AZ-E0308") != nullptr, describe(count));
    // A positional call with the wrong count is the form error first, and has no fix.
    const Outcome form = check(program("let total: Int64 = add(1)"));
    const azri::Diagnostic* wrong_form = find_code(form, "AZ-E0107");
    REQUIRE_MESSAGE(wrong_form != nullptr, describe(form));
    CHECK_FALSE(wrong_form->fix.has_value());
    CHECK(find_code(form, "AZ-E0308") == nullptr);
}

TEST_CASE("call rule: variant constructors and patterns stay positional") {
    const std::string statements =
        "let shape: Shape = Shape.Circle(4)\n"
        "let found: Option<Int64> = Some(3)\n"
        "let outcome: Result<Int64, Int64> = Ok(5)\n"
        "match shape {\n"
        "    Shape.Circle(radius) => {\n"
        "        let first: Int64 = add(a: radius, b: 1)\n"
        "    }\n"
        "    Shape.Empty => {\n"
        "        let second: Int64 = 0\n"
        "    }\n"
        "}\n"
        "match found {\n"
        "    Some(item) => {\n"
        "        let third: Int64 = item\n"
        "    }\n"
        "    None => {\n"
        "        let fourth: Int64 = 0\n"
        "    }\n"
        "}\n"
        "match outcome {\n"
        "    Ok(value) => {\n"
        "        let fifth: Int64 = value\n"
        "    }\n"
        "    Error(reason) => {\n"
        "        let sixth: Int64 = reason\n"
        "    }\n"
        "}";
    std::string text = program(statements);
    text.insert(text.find("fn add"), "enum Shape { Circle(Int64), Empty }\n\n");
    const Outcome outcome = check(text);
    CHECK_MESSAGE(!has_errors(outcome), describe(outcome));
}

namespace {

// Calls of every kind of built-in, written with names; the user function too.
std::string run_statements() {
    std::string out;
    out += "let text: String = \"  hello, world  \"\n";
    out += "let trimmed: String = text.trim()\n";
    out += "let size: Int64 = trimmed.length()\n";
    out += "let part: String = trimmed.slice(start: 0, end: 5)\n";
    out += "let joined: String = part.concat(other: \", azri\")\n";
    out += "let at: Option<Int64> = joined.find(part: \"azri\")\n";
    out += "let code: Int64 = trimmed.byte_at(index: 1)\n";
    out += "let digit: Bool = is_ascii_digit(byte: code)\n";
    out += "let x: Int64 = 40\n";
    out += "let y: Int64 = 2\n";
    out += "let sum: Option<Int64> = checked_add(a: x, b: y)\n";
    out += "let flipped: Int64 = wrapping_neg(a: x)\n";
    out += "let small: Int32 = 7\n";
    out += "let wide: Int64 = Int64.from(x: small)\n";
    out += "let narrow: Option<Int32> = Int32.checked_from(x: wide)\n";
    out += "let csv: String = \"a,b,c\"\n";
    out += "let pieces: Vector<String> = csv.split(separator: \",\")\n";
    out += "let mut v: Vector<Int64> = Vector<Int64>.empty()\n";
    out += "v.push(x: 1)\n";
    out += "v.push(x: 2)\n";
    out += "let last: Option<Int64> = v.pop()\n";
    out += "let total: Int64 = add(a: 10, b: 32)\n";
    out += "print(text: joined)\n";
    out += "print(text: size.to_string())\n";
    out += "print(text: pieces.join(separator: \"-\"))\n";
    out += "print(text: digit.to_string())\n";
    out += "print(text: flipped.to_string())\n";
    out += "print(text: total.to_string())\n";
    const std::vector<std::pair<const char*, const char*>> options{
        {"at", "found"}, {"sum", "added"}, {"narrow", "converted"}, {"last", "popped"}};
    for (const auto& [name, binder] : options) {
        out += std::string("match ") + name + " {\n    Some(" + binder +
               ") => print(text: " + binder + ".to_string())\n    None => print(text: \"none\")\n}\n";
    }
    return out;
}

struct Run {
    int code;
    std::string out;
    std::string err;
};

Run run_program(const std::string& text) {
    const std::string canonical_text = canonical(text);
    const azri::SourceFile source("main.azr", canonical_text);
    std::ostringstream out;
    std::ostringstream err;
    const int code = azri::run_command(azri::Command::run, source,
                                       std::span<const std::string_view>{}, false, out, err);
    return Run{code, out.str(), err.str()};
}

}  // namespace

TEST_CASE("call rule: named built-in calls run, and a positional call is refused before running") {
    const Run named = run_program(program(run_statements(), "io.stdout"));
    INFO(named.err);
    CHECK(named.code == 0);
    CHECK_FALSE(named.out.empty());
    const Run refused = run_program(program("print(\"hi\")", "io.stdout"));
    CHECK(refused.code == 3);
    CHECK(refused.out.empty());
    CHECK(refused.err.find("AZ-E0107") != std::string::npos);
}

TEST_CASE("call rule: azri check and run go through the one rule") {
    const std::string positional = canonical(program("print(\"hi\")", "io.stdout"));
    const std::string named = canonical(program("print(text: \"hi\")", "io.stdout"));
    for (const azri::Command command : {azri::Command::check, azri::Command::run}) {
        std::ostringstream out;
        std::ostringstream err;
        const azri::SourceFile good("main.azr", named);
        CHECK(azri::run_command(command, good, std::span<const std::string_view>{}, false, out,
                                err) == 0);
        std::ostringstream out_bad;
        std::ostringstream err_bad;
        const azri::SourceFile bad("main.azr", positional);
        CHECK(azri::run_command(command, bad, std::span<const std::string_view>{}, false, out_bad,
                                err_bad) == 3);
        CHECK(err_bad.str().find("AZ-E0107") != std::string::npos);
    }
}

namespace {

std::string read_text(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string out;
    for (const char c : text) {
        if (c != '\r') {
            out.push_back(c);
        }
    }
    return out;
}

// bench/ai/projects/*/main.azr, in path order (read only).
std::vector<std::filesystem::path> bench_programs() {
    std::vector<std::filesystem::path> found;
    const std::filesystem::path root =
        std::filesystem::path(AZRI_SOURCE_DIR) / "bench" / "ai" / "projects";
    std::error_code error;
    std::filesystem::directory_iterator it(root, error);
    for (; !error && it != std::filesystem::directory_iterator(); it.increment(error)) {
        const std::filesystem::path candidate = it->path() / "main.azr";
        std::error_code status_error;
        if (std::filesystem::is_regular_file(candidate, status_error)) {
            found.push_back(candidate);
        }
    }
    std::sort(found.begin(), found.end());
    return found;
}

}  // namespace

TEST_CASE("call rule: each bench project program already names every argument") {
    const std::vector<std::filesystem::path> programs = bench_programs();
    REQUIRE_FALSE(programs.empty());
    for (const std::filesystem::path& path : programs) {
        INFO(path.string());
        const std::string text = read_text(path);
        REQUIRE_FALSE(text.empty());
        const Outcome outcome = check(text);
        CHECK_MESSAGE(!has_errors(outcome), describe(outcome));
        CHECK(find_code(outcome, "AZ-E0107") == nullptr);
        CHECK(outcome.text == text);  // the program is already in canonical layout
    }
}
