#include <cstddef>
#include <cstdint>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <doctest.h>

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/ir.hpp"
#include "azri/lexer.hpp"
#include "azri/lower.hpp"
#include "azri/parser.hpp"
#include "azri/resolve.hpp"
#include "azri/source.hpp"
#include "azri/typecheck.hpp"
#include "azri/vm.hpp"

// Lowering (P1-10): inline programs pass lex, parse, resolve and check_types,
// are lowered, and run on the VM (reference §6, §7.5, §8.4).

namespace {

namespace ast = azri::ast;

// The error diagnostics of every stage, and the lowered module when none.
struct Compiled {
    std::vector<azri::Diagnostic> errors;
    azri::ir::Module module;
};

Compiled compile(const std::string& text, const std::string& path = "test.azr") {
    const azri::SourceFile source(path, text);
    azri::DiagnosticSink sink;
    const std::vector<azri::Token> tokens = azri::lex(source, sink);
    const ast::File file = azri::parse(source, tokens, sink);
    const azri::ResolvedProgram resolved = azri::resolve(source, file, sink);
    const azri::TypedProgram typed = azri::check_types(source, file, resolved, sink);
    Compiled out;
    for (const azri::Diagnostic& diagnostic : sink.all()) {
        if (diagnostic.severity == azri::Severity::error) {
            out.errors.push_back(diagnostic);
        }
    }
    if (out.errors.empty()) {
        out.module = azri::lower(source, file, resolved, typed);
    }
    return out;
}

// Compiles `text`, requiring no error and a well-formed module.
azri::ir::Module checked_module(const std::string& text, const std::string& path = "test.azr") {
    Compiled compiled = compile(text, path);
    for (const azri::Diagnostic& diagnostic : compiled.errors) {
        CAPTURE(diagnostic.code);
        CAPTURE(diagnostic.message);
        CHECK(diagnostic.code.empty());
    }
    REQUIRE(compiled.errors.empty());
    const std::optional<std::string> problem = azri::ir::verify(compiled.module);
    CHECK_FALSE(problem.has_value());
    return compiled.module;
}

struct Outcome {
    int exit_code;
    std::optional<azri::Diagnostic> panic;
    std::string out;
    std::string err;
};

Outcome run(const azri::ir::Module& module, const std::vector<std::string_view>& args = {},
            const azri::RunHooks& hooks = {}) {
    std::ostringstream out;
    std::ostringstream err;
    const azri::RunResult result = azri::run_module(module, args, out, err, hooks);
    return Outcome{result.exit_code, result.panic, out.str(), err.str()};
}

std::string program(std::initializer_list<std::string_view> lines) {
    std::string out;
    for (const std::string_view line : lines) {
        out += line;
        out += '\n';
    }
    return out;
}

std::string read_example(const char* name) {
    std::ifstream in(std::string(AZRI_SOURCE_DIR "/examples/") + name, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

azri::Span span_of(const std::string& text, std::string_view needle) {
    const std::size_t start = text.find(needle);
    REQUIRE(start != std::string::npos);
    return azri::Span{static_cast<std::uint32_t>(start),
                      static_cast<std::uint32_t>(start + needle.size())};
}

// `test.azr:line:column` of the first occurrence of `needle`, as the panic
// report's call stack prints it.
std::string where(const std::string& text, std::string_view needle) {
    const azri::SourceFile file("test.azr", text);
    const azri::LineColumn at = file.location(span_of(text, needle).start);
    return "test.azr:" + std::to_string(at.line) + ":" + std::to_string(at.column);
}

void check_panic(const Outcome& outcome, std::string_view code, azri::Span span) {
    CHECK(outcome.exit_code == 4);
    REQUIRE(outcome.panic.has_value());
    CHECK(outcome.panic->code == code);
    CHECK(outcome.panic->span.start == span.start);
    CHECK(outcome.panic->span.end == span.end);
    CHECK(outcome.err.find(std::string("[") + std::string(code) + "]") != std::string::npos);
}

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

}  // namespace

TEST_CASE("examples/calculator.azr lowered prints exactly the reference §8.4 stdout") {
    const std::string text = read_example("calculator.azr");
    REQUIRE_FALSE(text.empty());
    const azri::ir::Module module = checked_module(text, "calculator.azr");
    CHECK(module.path == "calculator.azr");
    REQUIRE(module.entry.has_value());
    CHECK(module.functions[*module.entry].name == "main");
    const Outcome outcome = run(module);
    CHECK(outcome.exit_code == 0);
    CHECK_FALSE(outcome.panic.has_value());
    CHECK(outcome.out == kCalculatorStdout);
    CHECK(outcome.err.empty());
}

TEST_CASE("the test block of examples/calculator.azr runs and every case passes") {
    const azri::ir::Module module = checked_module(read_example("calculator.azr"), "calculator.azr");
    REQUIRE(module.tests.size() == 2);
    CHECK(module.tests[0].target == "calculate");
    CHECK(module.tests[0].label == "precedence");
    CHECK(module.tests[1].target == "calculate");
    CHECK(module.tests[1].label == "division by zero");
    for (std::size_t index = 0; index < module.tests.size(); ++index) {
        CAPTURE(index);
        std::ostringstream out;
        std::ostringstream err;
        const azri::TestCaseResult result = azri::run_test_case(module, index, out, err);
        CHECK(result.status == azri::TestStatus::passed);
        CHECK_FALSE(result.failure.has_value());
        CHECK(out.str().empty());
        CHECK(err.str().empty());
    }
}

TEST_CASE("a false expect fails its case at the expect statement") {
    const std::string text = program({
        "module Test",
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
    const azri::ir::Module module = checked_module(text);
    CHECK_FALSE(module.entry.has_value());
    REQUIRE(module.tests.size() == 2);
    CHECK(module.tests[1].label == "wrong");
    std::ostringstream out;
    std::ostringstream err;
    CHECK(azri::run_test_case(module, 0, out, err).status == azri::TestStatus::passed);
    const azri::TestCaseResult failed = azri::run_test_case(module, 1, out, err);
    CHECK(failed.status == azri::TestStatus::failed);
    REQUIRE(failed.failure.has_value());
    CHECK(failed.failure->start == span_of(text, "expect double(value: one)").start);
}

TEST_CASE("AZ-P0001 Int64 overflow panics with exit code 4") {
    const std::string text = program({
        "module Test",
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
    const Outcome outcome = run(checked_module(text));
    check_panic(outcome, "AZ-P0001", span_of(text, "big + 1"));
    CHECK(outcome.out == "before\n");
    CHECK(outcome.err.find("integer overflow") != std::string::npos);
    CHECK(outcome.err.find("  at main " + where(text, "big + 1") + "\n") != std::string::npos);
}

TEST_CASE("AZ-P0002 division by zero panics with exit code 4 and the call stack") {
    const std::string text = program({
        "module Test",
        "",
        "fn divide(a: Int64, b: Int64) -> Int64",
        "effects: none",
        "{",
        "    return a / b",
        "}",
        "",
        "entry main() -> ExitCode",
        "effects: none",
        "{",
        "    let zero: Int64 = 0",
        "    let quotient: Int64 = divide(a: 7, b: zero)",
        "    return ExitCode.Success",
        "}",
    });
    const Outcome outcome = run(checked_module(text));
    check_panic(outcome, "AZ-P0002", span_of(text, "a / b"));
    CHECK(outcome.out.empty());
    CHECK(outcome.err.find("division by zero") != std::string::npos);
    const std::size_t inner = outcome.err.find("  at divide " + where(text, "a / b") + "\n");
    const std::size_t outer = outcome.err.find("  at main " + where(text, "divide(a: 7") + "\n");
    CHECK(inner != std::string::npos);
    CHECK(outer != std::string::npos);
    CHECK(inner < outer);
}

TEST_CASE("AZ-P0004 a failing requires contract panics with exit code 4") {
    const std::string text = program({
        "module Test",
        "",
        "fn half(value: Int64) -> Int64",
        "requires: value > 0",
        "effects: none",
        "{",
        "    return value / 2",
        "}",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout",
        "{",
        "    let four: Int64 = 4",
        "    print(text: half(value: four).to_string())",
        "    let zero: Int64 = 0",
        "    print(text: half(value: zero).to_string())",
        "    return ExitCode.Success",
        "}",
    });
    const Outcome outcome = run(checked_module(text));
    check_panic(outcome, "AZ-P0004", span_of(text, "value > 0"));
    CHECK(outcome.out == "2\n");
}

TEST_CASE("AZ-P0005 a failing ensures contract panics after the result is computed") {
    const std::string text = program({
        "module Test",
        "",
        "fn positive(value: Int64) -> Int64",
        "ensures: result > 0",
        "effects: none",
        "{",
        "    return value",
        "}",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout",
        "{",
        "    let one: Int64 = 1",
        "    print(text: positive(value: one).to_string())",
        "    let zero: Int64 = 0",
        "    print(text: positive(value: zero).to_string())",
        "    return ExitCode.Success",
        "}",
    });
    const Outcome outcome = run(checked_module(text));
    check_panic(outcome, "AZ-P0005", span_of(text, "result > 0"));
    CHECK(outcome.out == "1\n");
}

TEST_CASE("locals are destroyed in reverse declaration order; moved ones are skipped") {
    const std::string text = program({
        "module Test",
        "",
        "fn consume(text: String) -> Unit",
        "effects: none",
        "{",
        "    let size: Int64 = text.length()",
        "}",
        "",
        "fn order() -> Unit",
        "effects: none",
        "{",
        "    let first: String = \"first\"",
        "    let gone: String = \"gone\"",
        "    let second: Int64 = 2",
        "    if second == 2 {",
        "        let inner: String = \"inner\"",
        "    }",
        "    consume(text: move gone)",
        "    let third: String = \"third\"",
        "}",
        "",
        "entry main() -> ExitCode",
        "effects: none",
        "{",
        "    order()",
        "    return ExitCode.Success",
        "}",
    });
    std::vector<std::string> events;
    azri::RunHooks hooks;
    hooks.on_destroy = [&events](const azri::DestroyEvent& event) {
        events.push_back(std::string(event.function) + "/" + std::string(event.local));
    };
    const Outcome outcome = run(checked_module(text), {}, hooks);
    CHECK(outcome.exit_code == 0);
    const std::vector<std::string> expected{"order/inner", "consume/size", "consume/text",
                                            "order/third", "order/second", "order/first"};
    CHECK(events == expected);
}

TEST_CASE("print writes stdout, print_error writes stderr, ExitCode.Failure exits 1") {
    const std::string text = program({
        "module Test",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout, io.stderr",
        "{",
        "    print(text: \"to stdout\")",
        "    print_error(text: \"to stderr\")",
        "    return ExitCode.Failure",
        "}",
    });
    const Outcome outcome = run(checked_module(text));
    CHECK(outcome.exit_code == 1);
    CHECK_FALSE(outcome.panic.has_value());
    CHECK(outcome.out == "to stdout\n");
    CHECK(outcome.err == "to stderr\n");
}

TEST_CASE("args() gives the program arguments to a read-only for loop") {
    const std::string text = program({
        "module Test",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout, process",
        "{",
        "    let given: Vector<String> = args()",
        "    print(text: given.length().to_string())",
        "    for argument: Ref<String> in given {",
        "        print(text: argument.clone())",
        "    }",
        "    return ExitCode.Success",
        "}",
    });
    const azri::ir::Module module = checked_module(text);
    const Outcome outcome = run(module, {"alpha", "beta"});
    CHECK(outcome.exit_code == 0);
    CHECK(outcome.out == "2\nalpha\nbeta\n");
    CHECK(outcome.err.empty());
    CHECK(run(module).out == "0\n");
}

TEST_CASE("Mut parameters, while, indexing through Ref, Option try and match") {
    const std::string text = program({
        "module Test",
        "",
        "struct Counter { count: Int64 }",
        "",
        "fn bump(counter: Mut<Counter>) -> Unit",
        "effects: none",
        "{",
        "    counter.count = counter.count + 1",
        "}",
        "",
        "fn first_even(values: Ref<Vector<Int64>>) -> Option<Int64>",
        "effects: none",
        "{",
        "    let mut index: Int64 = 0",
        "    while index < values.length() {",
        "        let item: Int64 = values[index]",
        "        if (item % 2) == 0 {",
        "            return Some(item)",
        "        }",
        "        index = index + 1",
        "    }",
        "    return None",
        "}",
        "",
        "fn doubled_first_even(values: Ref<Vector<Int64>>) -> Option<Int64>",
        "effects: none",
        "{",
        "    let found: Int64 = try first_even(values: values)",
        "    return Some(found * 2)",
        "}",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout",
        "{",
        "    let mut counter: Counter = Counter { count: 0 }",
        "    bump(counter: mut counter)",
        "    bump(counter: mut counter)",
        "    print(text: counter.count.to_string())",
        "    let mut values: Vector<Int64> = Vector<Int64>.empty()",
        "    values.push(x: 3)",
        "    values.push(x: 8)",
        "    match doubled_first_even(values: ref values) {",
        "        Some(doubled) => print(text: doubled.to_string())",
        "        None => print(text: \"none\")",
        "    }",
        "    let odd: Vector<Int64> = Vector<Int64>.empty()",
        "    match doubled_first_even(values: ref odd) {",
        "        Some(doubled) => print(text: doubled.to_string())",
        "        None => print(text: \"none\")",
        "    }",
        "    return ExitCode.Success",
        "}",
    });
    const Outcome outcome = run(checked_module(text));
    CHECK(outcome.exit_code == 0);
    CHECK_FALSE(outcome.panic.has_value());
    CHECK(outcome.out == "2\n16\nnone\n");
}

TEST_CASE("string literals decode every §1.4 escape") {
    CHECK(azri::decode_string_literal("\"plain\"") == "plain");
    CHECK(azri::decode_string_literal("\"\"").empty());
    CHECK(azri::decode_string_literal(R"("a\"b\\c\nd\te\rf")") == "a\"b\\c\nd\te\rf");
    CHECK(azri::decode_string_literal(R"("\0")") == std::string(1, '\0'));
    CHECK(azri::decode_string_literal(R"("\u{48}\u{E9}\u{20AC}\u{1F600}")") ==
          "H\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80");
    CHECK(azri::decode_string_literal("\"4 \xC3\x97 2\"") == "4 \xC3\x97 2");
    const std::string text = program({
        "module Test",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout",
        "{",
        "    print(text: \"tab\\there \\\"quoted\\\" \\u{41}\")",
        "    return ExitCode.Success",
        "}",
    });
    CHECK(run(checked_module(text)).out == "tab\there \"quoted\" A\n");
}

namespace {

// The printing helpers of the text-operation programs (reference §4.6), then an
// `entry main` with the effects `effects`, the lines `body` and a success return.
std::string text_program(std::initializer_list<std::string_view> body,
                         std::string_view effects = "io.stdout") {
    std::string out = program({
        "module Test",
        "",
        "fn show(parts: Ref<Vector<String>>) -> Unit",
        "effects: io.stdout",
        "{",
        "    let open: String = \"[\"",
        "    let close: String = \"]\"",
        "    let mut i: Int64 = 0",
        "    while i < parts.length() {",
        "        print(text: open.concat(other: parts[i].clone()).concat(other: close))",
        "        i = i + 1",
        "    }",
        "}",
        "",
        "fn bracket(text: String) -> Unit",
        "effects: io.stdout",
        "{",
        "    let open: String = \"[\"",
        "    let close: String = \"]\"",
        "    print(text: open.concat(other: text).concat(other: close))",
        "}",
        "",
        "fn show_flag(value: Bool) -> Unit",
        "effects: io.stdout",
        "{",
        "    print(text: value.to_string())",
        "}",
        "",
        "fn show_index(found: Option<Int64>) -> Unit",
        "effects: io.stdout",
        "{",
        "    match found {",
        "        Some(at) => print(text: at.to_string())",
        "        None => print(text: \"none\")",
        "    }",
        "}",
        "",
        "entry main() -> ExitCode",
    });
    out += "effects: " + std::string(effects) + "\n{\n";
    for (const std::string_view line : body) {
        out += "    ";
        out += line;
        out += '\n';
    }
    out += "    return ExitCode.Success\n}\n";
    return out;
}

}  // namespace

TEST_CASE("split keeps empty pieces, matches left to right without overlap, byte-wise") {
    const std::string text = text_program({
        "let sep: String = \",\"",
        "let a: String = \"a,,b\"",
        "let one: Vector<String> = a.split(separator: sep)",
        "show(parts: ref one)",
        "print(text: \"--\")",
        "let nothing: String = \"\"",
        "let two: Vector<String> = nothing.split(separator: sep)",
        "show(parts: ref two)",
        "print(text: \"--\")",
        "let c: String = \",a,\"",
        "let three: Vector<String> = c.split(separator: sep)",
        "show(parts: ref three)",
        "print(text: \"--\")",
        "let d: String = \"aaa\"",
        "let pair: String = \"aa\"",
        "let four: Vector<String> = d.split(separator: pair)",
        "show(parts: ref four)",
        "print(text: \"--\")",
        "let e: String = \"abc\"",
        "let five: Vector<String> = e.split(separator: sep)",
        "show(parts: ref five)",
        "print(text: \"--\")",
        "let whole: Vector<String> = e.split(separator: e)",
        "show(parts: ref whole)",
        "print(text: \"--\")",
        "let multi: String = \"x\\u{E9}y\\u{E9}z\"",
        "let accent: String = \"\\u{E9}\"",
        "let six: Vector<String> = multi.split(separator: accent)",
        "show(parts: ref six)",
    });
    const Outcome outcome = run(checked_module(text));
    CHECK(outcome.exit_code == 0);
    CHECK_FALSE(outcome.panic.has_value());
    CHECK(outcome.out ==
          "[a]\n[]\n[b]\n--\n[]\n--\n[]\n[a]\n[]\n--\n[]\n[a]\n--\n[abc]\n--\n[]\n[]\n--\n"
          "[x]\n[y]\n[z]\n");
}

TEST_CASE("AZ-P0011 split with an empty separator panics at the call") {
    const std::string text = text_program({
        "let text: String = \"abc\"",
        "let nothing: String = \"\"",
        "print(text: \"before\")",
        "let parts: Vector<String> = text.split(separator: nothing)",
        "print(text: \"after\")",
    });
    const Outcome outcome = run(checked_module(text));
    CHECK(outcome.exit_code == 4);
    REQUIRE(outcome.panic.has_value());
    CHECK(outcome.panic->code == "AZ-P0011");
    const azri::Span call = span_of(text, "text.split(separator: nothing)");
    CHECK(outcome.panic->span.end == call.end);
    CHECK(outcome.panic->span.start >= call.start);
    CHECK(outcome.panic->span.start <= call.start + 5);
    CHECK(outcome.out == "before\n");
    CHECK(outcome.err.find("[AZ-P0011]") != std::string::npos);
    CHECK(outcome.err.find("empty separator") != std::string::npos);
}

TEST_CASE("find, contains, starts_with and ends_with: byte indexes, empty parts, no match") {
    const std::string text = text_program({
        "let text: String = \"h\\u{E9}llo\"",
        "let part: String = \"llo\"",
        "let nothing: String = \"\"",
        "let missing: String = \"xyz\"",
        "let head: String = \"h\"",
        "let wrong: String = \"e\"",
        "let hell: String = \"hell\"",
        "show_index(found: text.find(part: part))",
        "show_index(found: text.find(part: missing))",
        "show_index(found: text.find(part: nothing))",
        "show_index(found: nothing.find(part: nothing))",
        "show_flag(value: text.contains(part: part))",
        "show_flag(value: text.contains(part: missing))",
        "show_flag(value: text.contains(part: nothing))",
        "show_flag(value: text.starts_with(prefix: nothing))",
        "show_flag(value: text.starts_with(prefix: head))",
        "show_flag(value: text.starts_with(prefix: wrong))",
        "show_flag(value: text.ends_with(suffix: nothing))",
        "show_flag(value: text.ends_with(suffix: part))",
        "show_flag(value: text.ends_with(suffix: hell))",
        "show_flag(value: nothing.contains(part: nothing))",
        "show_flag(value: nothing.starts_with(prefix: missing))",
        "show_flag(value: nothing.ends_with(suffix: nothing))",
    });
    const Outcome outcome = run(checked_module(text));
    CHECK(outcome.exit_code == 0);
    CHECK(outcome.out ==
          "3\nnone\n0\n0\ntrue\nfalse\ntrue\ntrue\ntrue\nfalse\ntrue\ntrue\nfalse\ntrue\nfalse\n"
          "true\n");
}

TEST_CASE("trim removes only ASCII space, tab, CR and LF; join handles empty and single vectors") {
    const std::string text = text_program({
        "let padded: String = \" \\t\\r\\nabc \\n\"",
        "let blank: String = \"  \\n\\t\"",
        "let nothing: String = \"\"",
        "let inner: String = \" a b \"",
        "let odd: String = \" \\u{0B}x\\u{A0} \"",
        "bracket(text: padded.trim())",
        "bracket(text: blank.trim())",
        "bracket(text: nothing.trim())",
        "bracket(text: inner.trim())",
        "print(text: odd.trim().length().to_string())",
        "let comma: String = \", \"",
        "let mut items: Vector<String> = Vector<String>.empty()",
        "let still: Vector<String> = Vector<String>.empty()",
        "bracket(text: items.join(separator: comma))",
        "bracket(text: still.join(separator: comma))",
        "items.push(x: \"a\")",
        "bracket(text: items.join(separator: comma))",
        "items.push(x: \"b\")",
        "items.push(x: \"\")",
        "bracket(text: items.join(separator: comma))",
        "bracket(text: items.join(separator: nothing))",
        "let csv: String = \"x,y,,z\"",
        "let bar: String = \"|\"",
        "let sep: String = \",\"",
        "let pieces: Vector<String> = csv.split(separator: sep)",
        "bracket(text: pieces.join(separator: bar))",
        "print(text: pieces.length().to_string())",
    });
    const Outcome outcome = run(checked_module(text));
    CHECK(outcome.exit_code == 0);
    CHECK_FALSE(outcome.panic.has_value());
    CHECK(outcome.out ==
          "[abc]\n[]\n[]\n[a b]\n4\n[]\n[]\n[a]\n[a, b, ]\n[ab]\n[x|y||z]\n4\n");
}

TEST_CASE("a String place read by a built-in stays usable afterwards (§5.5)") {
    const std::string text = text_program(
        {
            "let s: String = \"twice\"",
            "print(text: s)",
            "print(text: s)",
            "print_error(text: s)",
            "let a: String = \"a\"",
            "let b: String = \"b\"",
            "let c: String = a.concat(other: b)",
            "print(text: c)",
            "print(text: b)",
            "print(text: a.concat(other: b).concat(other: b))",
            "let t: String = \"t\"",
            "print(text: t.clone())",
            "print(text: move t)",
        },
        "io.stdout, io.stderr");
    const Outcome outcome = run(checked_module(text));
    CHECK(outcome.exit_code == 0);
    CHECK(outcome.out == "twice\ntwice\nab\nb\nabb\nt\nt\n");
    CHECK(outcome.err == "twice\n");
}
