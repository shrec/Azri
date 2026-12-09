// The call rules behind AZRI_CALL_RULE (Docs/specs/2026-12-09-azri-regularity.md §3):
// named-user (today's rule), named-all and optional-names. Experiment only.

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <system_error>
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
#include "azri/typecheck.hpp"

namespace {

using azri::CallRule;
using azri::CheckOptions;

CheckOptions rule_options(CallRule rule) {
    CheckOptions options;
    options.call_rule = rule;
    return options;
}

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

Outcome check(const std::string& text, CallRule rule) {
    Outcome outcome;
    outcome.text = canonical(text);
    const azri::SourceFile source("main.azr", outcome.text);
    outcome.diagnostics = azri::check_source(source, rule_options(rule)).diagnostics;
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
    bool user;               // a user function: named already under named-user
};

const std::vector<Kind>& kinds() {
    static const std::vector<Kind> table{
        {"user function", "", "let total: Int64 = add(1, 2)", "let total: Int64 = add(a: 1, b: 2)",
         "none", true},
        {"built-in function", "let x: Int64 = 1\nlet y: Int64 = 2",
         "let sum: Option<Int64> = checked_add(x, y)",
         "let sum: Option<Int64> = checked_add(a: x, b: y)", "none", false},
        {"unary built-in function", "let x: Int64 = 1", "let flipped: Int64 = wrapping_neg(x)",
         "let flipped: Int64 = wrapping_neg(a: x)", "none", false},
        {"built-in function with an effect", "", "print(\"hi\")", "print(text: \"hi\")",
         "io.stdout", false},
        {"is_ascii function", "let code: Int64 = 65", "let digit: Bool = is_ascii_digit(code)",
         "let digit: Bool = is_ascii_digit(byte: code)", "none", false},
        {"string method", "let text: String = \"hello world\"",
         "let part: String = text.slice(0, 5)", "let part: String = text.slice(start: 0, end: 5)",
         "none", false},
        {"string method with a string", "let text: String = \"hello\"",
         "let both: String = text.concat(\" world\")",
         "let both: String = text.concat(other: \" world\")", "none", false},
        {"vector method", "let mut v: Vector<Int64> = Vector<Int64>.empty()", "v.push(1)",
         "v.push(x: 1)", "none", false},
        {"type-qualified operation", "let small: Int32 = 7",
         "let wide: Int64 = Int64.from(small)", "let wide: Int64 = Int64.from(x: small)", "none",
         false},
        {"checked_from", "let big: Int64 = 5", "let small: Option<Int32> = Int32.checked_from(big)",
         "let small: Option<Int32> = Int32.checked_from(x: big)", "none", false},
    };
    return table;
}

std::string statements_of(const Kind& kind, bool named) {
    return std::string(kind.setup) + "\n" + (named ? kind.named : kind.positional);
}

Outcome check_kind(const Kind& kind, bool named, CallRule rule) {
    return check(program(statements_of(kind, named), kind.effects), rule);
}

// A call written wrongly, and the text its fix must produce (empty: no fix expected).
struct Wrong {
    const char* name;
    const char* setup;
    const char* written;
    const char* fixed;
};

}  // namespace

TEST_CASE("call rule: named-user is the transitional rule and the default") {
    for (const Kind& kind : kinds()) {
        INFO(kind.name);
        const Outcome positional = check_kind(kind, false, CallRule::named_user);
        const Outcome named = check_kind(kind, true, CallRule::named_user);
        if (kind.user) {
            CHECK_MESSAGE(!has_errors(named), describe(named));
            const azri::Diagnostic* wrong = find_code(positional, "AZ-E0107");
            REQUIRE_MESSAGE(wrong != nullptr, describe(positional));
            CHECK(wrong->message.find("takes named arguments") != std::string::npos);
        } else {
            // A built-in call is all positional or all named.
            CHECK_MESSAGE(!has_errors(positional), describe(positional));
            CHECK_MESSAGE(!has_errors(named), describe(named));
        }
    }
    // A mix of the two forms is refused on each built-in kind that takes two arguments.
    const std::vector<Wrong> mixed{
        {"built-in function", "let x: Int64 = 1\nlet y: Int64 = 2",
         "let sum: Option<Int64> = checked_add(x, b: y)", ""},
        {"string method", "let text: String = \"hello world\"",
         "let part: String = text.slice(0, end: 5)", ""},
    };
    for (const Wrong& wrong : mixed) {
        INFO(wrong.name);
        const Outcome outcome =
            check(program(std::string(wrong.setup) + "\n" + wrong.written), CallRule::named_user);
        const azri::Diagnostic* diagnostic = find_code(outcome, "AZ-E0107");
        REQUIRE_MESSAGE(diagnostic != nullptr, describe(outcome));
        CHECK(diagnostic->message.find("takes all positional or all named arguments") !=
              std::string::npos);
    }
    // No options at all is the same check as named-user.
    const std::string text = canonical(program("let total: Int64 = add(1, 2)"));
    const azri::SourceFile source("main.azr", text);
    const std::vector<azri::Diagnostic> defaulted = azri::check_source(source).diagnostics;
    const std::vector<azri::Diagnostic> explicit_rule =
        azri::check_source(source, rule_options(CallRule::named_user)).diagnostics;
    REQUIRE(defaulted.size() == explicit_rule.size());
    for (std::size_t i = 0; i < defaulted.size(); ++i) {
        CHECK(defaulted[i].code == explicit_rule[i].code);
        CHECK(defaulted[i].message == explicit_rule[i].message);
    }
}

TEST_CASE("call rule: parse_call_rule knows exactly three values") {
    CHECK(azri::parse_call_rule("named-user") == CallRule::named_user);
    CHECK(azri::parse_call_rule("named-all") == CallRule::named_all);
    CHECK(azri::parse_call_rule("optional-names") == CallRule::optional_names);
    for (const char* unknown : {"", "named", "named_all", "Named-All", "named-all ", "positional"}) {
        CHECK_FALSE(azri::parse_call_rule(unknown).has_value());
    }
}

TEST_CASE("call rule: named-all takes named arguments on every kind of call") {
    for (const Kind& kind : kinds()) {
        INFO(kind.name);
        const Outcome named = check_kind(kind, true, CallRule::named_all);
        CHECK_MESSAGE(!has_errors(named), describe(named));
        const Outcome positional = check_kind(kind, false, CallRule::named_all);
        const azri::Diagnostic* wrong = find_code(positional, "AZ-E0107");
        REQUIRE_MESSAGE(wrong != nullptr, describe(positional));
        CHECK(wrong->message.find("takes named arguments") != std::string::npos);
        // The fix adds the parameter names: exactly the named spelling.
        CHECK(apply_first_fix(positional, "AZ-E0107") == canonical(program(statements_of(kind, true), kind.effects)));
    }
}

TEST_CASE("call rule: named-all reports wrong names as AZ-E0108 and keeps AZ-E0308 for the count") {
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
    };
    for (const CallRule rule : {CallRule::named_all, CallRule::optional_names}) {
        for (const Wrong& wrong : cases) {
            INFO(wrong.name);
            const Outcome outcome =
                check(program(std::string(wrong.setup) + "\n" + wrong.written), rule);
            CHECK_MESSAGE(find_code(outcome, "AZ-E0108") != nullptr, describe(outcome));
            CHECK(find_code(outcome, "AZ-E0107") == nullptr);
            if (std::string_view(wrong.fixed).empty()) {
                continue;
            }
            const std::string expected =
                canonical(program(std::string(wrong.setup) + "\n" + wrong.fixed));
            CHECK(apply_first_fix(outcome, "AZ-E0108") == expected);
        }
        const Outcome count = check(program("let total: Int64 = add(a: 1)"), rule);
        CHECK_MESSAGE(find_code(count, "AZ-E0308") != nullptr, describe(count));
    }
    // A positional call with the wrong count is the form error first under named-all.
    const Outcome form = check(program("let total: Int64 = add(1)"), CallRule::named_all);
    CHECK_MESSAGE(find_code(form, "AZ-E0107") != nullptr, describe(form));
}

TEST_CASE("call rule: variant constructors and patterns stay positional under every rule") {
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
    for (const CallRule rule : {CallRule::named_user, CallRule::named_all, CallRule::optional_names}) {
        const Outcome outcome = check(text, rule);
        CHECK_MESSAGE(!has_errors(outcome), describe(outcome));
    }
}

TEST_CASE("call rule: optional-names accepts all-positional and all-named calls of every kind") {
    for (const Kind& kind : kinds()) {
        INFO(kind.name);
        for (const bool named : {false, true}) {
            const Outcome outcome = check_kind(kind, named, CallRule::optional_names);
            CHECK_MESSAGE(!has_errors(outcome), describe(outcome));
        }
    }
}

TEST_CASE("call rule: optional-names rejects a mix of positional and named arguments") {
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
        const Outcome outcome =
            check(program(std::string(wrong.setup) + "\n" + wrong.written), CallRule::optional_names);
        const azri::Diagnostic* mixed = find_code(outcome, "AZ-E0107");
        REQUIRE_MESSAGE(mixed != nullptr, describe(outcome));
        CHECK(mixed->message.find("all positional or all named") != std::string::npos);
        const std::string expected = canonical(program(std::string(wrong.setup) + "\n" + wrong.fixed));
        CHECK(apply_first_fix(outcome, "AZ-E0107") == expected);
    }
    const Outcome count = check(program("let total: Int64 = add(1)"), CallRule::optional_names);
    CHECK_MESSAGE(find_code(count, "AZ-E0308") != nullptr, describe(count));
    CHECK(find_code(count, "AZ-E0107") == nullptr);
}

namespace {

// Calls of every kind of built-in; the user function is named under every rule.
std::string run_statements(bool named) {
    const auto call = [named](const char* positional, const char* by_name) {
        return std::string(named ? by_name : positional);
    };
    std::string out;
    out += "let text: String = \"  hello, world  \"\n";
    out += "let trimmed: String = text.trim()\n";
    out += "let size: Int64 = trimmed.length()\n";
    out += "let part: String = trimmed.slice(" + call("0, 5", "start: 0, end: 5") + ")\n";
    out += "let joined: String = part.concat(" + call("\", azri\"", "other: \", azri\"") + ")\n";
    out += "let at: Option<Int64> = joined.find(" + call("\"azri\"", "part: \"azri\"") + ")\n";
    out += "let code: Int64 = trimmed.byte_at(" + call("1", "index: 1") + ")\n";
    out += "let digit: Bool = is_ascii_digit(" + call("code", "byte: code") + ")\n";
    out += "let x: Int64 = 40\n";
    out += "let y: Int64 = 2\n";
    out += "let sum: Option<Int64> = checked_add(" + call("x, y", "a: x, b: y") + ")\n";
    out += "let flipped: Int64 = wrapping_neg(" + call("x", "a: x") + ")\n";
    out += "let small: Int32 = 7\n";
    out += "let wide: Int64 = Int64.from(" + call("small", "x: small") + ")\n";
    out += "let narrow: Option<Int32> = Int32.checked_from(" + call("wide", "x: wide") + ")\n";
    out += "let csv: String = \"a,b,c\"\n";
    out += "let pieces: Vector<String> = csv.split(" + call("\",\"", "separator: \",\"") + ")\n";
    out += "let mut v: Vector<Int64> = Vector<Int64>.empty()\n";
    out += "v.push(" + call("1", "x: 1") + ")\n";
    out += "v.push(" + call("2", "x: 2") + ")\n";
    out += "let last: Option<Int64> = v.pop()\n";
    out += "let total: Int64 = add(a: 10, b: 32)\n";
    out += "print(" + call("joined", "text: joined") + ")\n";
    out += "print(" + call("size.to_string()", "text: size.to_string()") + ")\n";
    out += "print(" + call("pieces.join(\"-\")", "text: pieces.join(separator: \"-\")") + ")\n";
    out += "print(" + call("digit.to_string()", "text: digit.to_string()") + ")\n";
    out += "print(" + call("flipped.to_string()", "text: flipped.to_string()") + ")\n";
    out += "print(" + call("total.to_string()", "text: total.to_string()") + ")\n";
    const std::vector<std::pair<const char*, const char*>> options{
        {"at", "found"}, {"sum", "added"}, {"narrow", "converted"}, {"last", "popped"}};
    for (const auto& [name, binder] : options) {
        const std::string shown = std::string(binder) + ".to_string()";
        out += std::string("match ") + name + " {\n    Some(" + binder + ") => print(" +
               (named ? "text: " : "") + shown + ")\n    None => print(" +
               (named ? "text: " : "") + "\"none\")\n}\n";
    }
    return out;
}

struct Run {
    int code;
    std::string out;
    std::string err;
};

Run run_program(const std::string& text, CallRule rule) {
    const std::string canonical_text = canonical(text);
    const azri::SourceFile source("main.azr", canonical_text);
    std::ostringstream out;
    std::ostringstream err;
    const int code = azri::run_command(azri::Command::run, source,
                                       std::span<const std::string_view>{}, false, out, err, {},
                                       rule_options(rule));
    return Run{code, out.str(), err.str()};
}

}  // namespace

TEST_CASE("call rule: named built-in calls run with the results of positional ones") {
    const std::string positional = program(run_statements(false), "io.stdout");
    const std::string named = program(run_statements(true), "io.stdout");
    const Run baseline = run_program(positional, CallRule::named_user);
    INFO(baseline.err);
    REQUIRE(baseline.code == 0);
    CHECK_FALSE(baseline.out.empty());
    for (const CallRule rule : {CallRule::named_all, CallRule::optional_names}) {
        const Run by_name = run_program(named, rule);
        INFO(by_name.err);
        CHECK(by_name.code == 0);
        CHECK(by_name.out == baseline.out);
    }
    const Run optional_positional = run_program(positional, CallRule::optional_names);
    INFO(optional_positional.err);
    CHECK(optional_positional.code == 0);
    CHECK(optional_positional.out == baseline.out);
    // Each rule refuses the other's spelling before running anything.
    const Run refused = run_program(positional, CallRule::named_all);
    CHECK(refused.code == 3);
    CHECK(refused.out.empty());
    CHECK(refused.err.find("AZ-E0107") != std::string::npos);
}

TEST_CASE("call rule: azri check and run go through the configured rule") {
    const std::string text = canonical(program("print(\"hi\")", "io.stdout"));
    const azri::SourceFile source("main.azr", text);
    for (const azri::Command command : {azri::Command::check, azri::Command::run}) {
        std::ostringstream out;
        std::ostringstream err;
        const int by_reference =
            azri::run_command(command, source, std::span<const std::string_view>{}, false, out, err);
        CHECK(by_reference == 0);
        std::ostringstream out_all;
        std::ostringstream err_all;
        const int named_all =
            azri::run_command(command, source, std::span<const std::string_view>{}, false, out_all,
                              err_all, {}, rule_options(CallRule::named_all));
        CHECK(named_all == 3);
        CHECK(err_all.str().find("AZ-E0107") != std::string::npos);
    }
}

TEST_CASE("call rule: an unknown AZRI_CALL_RULE value is a usage error") {
    const std::vector<std::string_view> args{"check", AZRI_SOURCE_DIR "/examples/calculator.azr"};
    for (const char* unknown : {"bogus", "", "Named-All", "named_all"}) {
        std::ostringstream out;
        std::ostringstream err;
        CHECK(azri::run_cli(args, out, err, std::string_view(unknown)) == 2);
        CHECK(err.str().find("AZRI_CALL_RULE") != std::string::npos);
        CHECK(out.str().empty());
    }
    for (const char* known : {"named-user", "named-all", "optional-names"}) {
        std::ostringstream out;
        std::ostringstream err;
        CHECK(azri::run_cli(args, out, err, std::string_view(known)) != 2);
    }
    std::ostringstream out;
    std::ostringstream err;
    CHECK(azri::run_cli(args, out, err) == 0);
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

TEST_CASE("call rule: applying the AZ-E0107 fixes converts each bench project program to named-all") {
    const std::vector<std::filesystem::path> programs = bench_programs();
    REQUIRE_FALSE(programs.empty());
    constexpr std::size_t max_passes = 4000;
    std::size_t total_fixes = 0;
    for (const std::filesystem::path& path : programs) {
        INFO(path.string());
        std::string text = read_text(path);
        REQUIRE_FALSE(text.empty());
        const Outcome before = check(text, CallRule::named_user);
        CHECK_MESSAGE(!has_errors(before), describe(before));
        bool converged = false;
        std::size_t fixes = 0;
        for (std::size_t pass = 0; pass < max_passes && !converged; ++pass) {
            const azri::SourceFile source("main.azr", text);
            const azri::CheckResult checked =
                azri::check_source(source, rule_options(CallRule::named_all));
            const azri::Diagnostic* next = nullptr;
            for (const azri::Diagnostic& diagnostic : checked.diagnostics) {
                if (diagnostic.code == "AZ-E0107" && diagnostic.fix) {
                    next = &diagnostic;
                    break;
                }
            }
            if (next == nullptr) {
                converged = true;
                continue;
            }
            std::string fixed = azri::apply_fix(text, *next->fix);
            REQUIRE_MESSAGE(fixed != text, ("a fix that changes nothing: " + next->message));
            text = std::move(fixed);
            ++fixes;
        }
        REQUIRE_MESSAGE(converged,
                        ("AZ-E0107 fixes still pending after " + std::to_string(max_passes)));
        const Outcome after = check(text, CallRule::named_all);
        CHECK_MESSAGE(!has_errors(after), describe(after));
        CHECK(after.text == text);  // the converted program is already in canonical layout
        total_fixes += fixes;
    }
    CHECK(total_fixes == 0);  // convert-calls (R1-3) already made the projects named-all
}
