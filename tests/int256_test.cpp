// INT-2: Int256 and UInt256 as AZRI built-in integer types (reference §1.4, §4.1,
// §4.6, §6.2). First the checker's literal, operand and built-in rules; then whole
// programs through `azri run`, their printed output and panic codes; then the VM's
// cells, observed as tests/vm_alloc_test.cpp observes them (cell identity,
// Value::cell): the result of an operator goes into its left operand's cell when that
// is unshared, else into a recycled cell; a literal is one constant cell built at
// decode; and last the compiled image, which keeps every constant exactly.

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <doctest.h>

#include "azri/cli.hpp"
#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/image_codec.hpp"
#include "azri/ir.hpp"
#include "azri/lexer.hpp"
#include "azri/lower.hpp"
#include "azri/parser.hpp"
#include "azri/program.hpp"
#include "azri/resolve.hpp"
#include "azri/source.hpp"
#include "azri/typecheck.hpp"
#include "azri/vm.hpp"
#include "azri/vm_decode.hpp"

namespace {

namespace ir = azri::ir;
namespace vm = azri::vm_detail;

constexpr bool kRecycling = vm::kCellCache > 0;

constexpr std::string_view kMaxI =
    "57896044618658097711785492504343953926634992332820282019728792003956564819967";
constexpr std::string_view kMinI =
    "-57896044618658097711785492504343953926634992332820282019728792003956564819968";
constexpr std::string_view kMaxU =
    "115792089237316195423570985008687907853269984665640564039457584007913129639935";
constexpr std::string_view kTwo255 =
    "57896044618658097711785492504343953926634992332820282019728792003956564819968";

// The text with MAXI, MINI, MAXU and TWO255 spelled out (Int256 MAX and MIN, UInt256
// MAX, 2^255).
std::string expand(std::string text) {
    const std::pair<std::string_view, std::string_view> names[] = {
        {"MAXI", kMaxI}, {"MINI", kMinI}, {"MAXU", kMaxU}, {"TWO255", kTwo255}};
    for (const auto& [name, value] : names) {
        for (std::size_t at = text.find(name); at != std::string::npos; at = text.find(name, at)) {
            text.replace(at, name.size(), value);
            at += value.size();
        }
    }
    return text;
}

// Each line of `lines` (separated by '\n') indented by four spaces.
std::string indented(std::string_view lines) {
    std::string out;
    while (!lines.empty()) {
        const std::size_t end = lines.find('\n');
        out += "    ";
        out += lines.substr(0, end);
        out += '\n';
        lines = end == std::string_view::npos ? std::string_view{} : lines.substr(end + 1);
    }
    return out;
}

// The error codes of check_types on `items` and a function whose body is `body`.
std::vector<std::string> check_codes(std::string_view items, std::string_view body) {
    const std::string text = expand("module Test\n\n" + std::string(items) +
                                    "fn f() -> Unit\neffects: none\n{\n" + indented(body) + "}\n");
    const azri::SourceFile source("test.azr", text);
    azri::DiagnosticSink early;
    const std::vector<azri::Token> tokens = azri::lex(source, early);
    const azri::ast::File file = azri::parse(source, tokens, early);
    const azri::ResolvedProgram program = azri::resolve(source, file, early);
    azri::DiagnosticSink sink;
    static_cast<void>(azri::check_types(source, file, program, sink));
    std::vector<std::string> codes;
    const std::vector<const azri::DiagnosticSink*> sinks{&early, &sink};
    for (const azri::DiagnosticSink* each : sinks) {
        for (const azri::Diagnostic& diagnostic : each->all()) {
            if (diagnostic.severity != azri::Severity::warning) {
                codes.push_back(diagnostic.code);
            }
        }
    }
    return codes;
}

struct CheckRow {
    std::string_view items;
    std::string_view body;
    std::string_view code;  // empty: clean
};

}  // namespace

TEST_CASE("the checker: 256-bit literals, operand rules, keys, semantic bases and built-ins") {
    const CheckRow rows[] = {
        {"", "let a: Int256 = MAXI", ""},
        {"", "let a: Int256 = MINI", ""},
        {"", "let a: UInt256 = MAXU", ""},
        {"", "let a: UInt256 = 0xFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF", ""},
        {"", "let a: UInt256 = 0b1", ""},
        {"", "let a: Int256 = TWO255", "AZ-E0305"},
        {"", "let a: Int256 = MINI9", "AZ-E0305"},
        {"", "let a: UInt256 = 115792089237316195423570985008687907853269984665640564039457584007913129639936",
         "AZ-E0305"},
        {"", "let a: UInt256 = 0x10000000000000000000000000000000000000000000000000000000000000000",
         "AZ-E0305"},
        {"", "let a: UInt256 = -1", "AZ-E0305"},
        {"", "let a: UInt64 = 18446744073709551616", "AZ-E0305"},
        {"", "let a: Int64 = 0x8000000000000000", "AZ-E0305"},
        {"", "let a: Int256 = 1\nlet b: Int64 = 2\nlet c: Int256 = a + b", "AZ-E0303"},
        {"", "let a: Int256 = 1\nlet c: Int256 = a << a", "AZ-E0303"},
        {"", "let a: UInt256 = 1\nlet s: UInt64 = 2\nlet c: UInt256 = a << s", "AZ-E0303"},
        {"", "let a: UInt256 = 1\nlet c: UInt256 = -a", "AZ-E0303"},
        {"", "let a: UInt256 = 1\nlet c: UInt256 = (a << 3) | ~a", ""},
        {"", "let a: Int256 = -1\nlet c: Bool = a < 0", ""},
        {"", "let d: Dictionary<UInt256, Int64> = Dictionary<UInt256, Int64>.empty()", ""},
        {"", "let d: Dictionary<Int256, Int64> = Dictionary<Int256, Int64>.empty()", ""},
        {"type H = semantic UInt256\n\n", "let h: H = H.from(x: 5)\nlet r: UInt256 = h.raw()", ""},
        {"", "let a: Int256 = Int256.from(x: 5)", "AZ-E0306"},
        {"", "let a: Int32 = 1\nlet b: Int256 = Int256.from(x: a)", ""},
        {"", "let a: UInt256 = 1\nlet b: Int256 = Int256.from(x: a)", "AZ-E0301"},
        {"", "let a: Int32 = 1\nlet b: UInt256 = UInt256.from(x: a)", "AZ-E0301"},
        {"", "let a: Int64 = 1\nlet b: Int256 = a", "AZ-E0301"},
        {"", "let a: Int256 = 1\nlet g: Float64 = Float64.round_from(x: a)", ""},
        {"", "let a: Int256 = 1\nlet b: Option<UInt256> = UInt256.checked_from(x: a)", ""},
        {"", "let a: UInt256 = 1\nlet b: Option<UInt256> = checked_add(a: a, b: 2)", ""},
        {"", "let s: String = \"1\"\nlet a: Option<Int256> = s.to_int256()", ""},
        {"", "let s: String = \"1\"\nlet a: Option<UInt256> = s.to_uint256()", ""},
        {"", "let a: UInt256 = 1\nlet s: String = a.to_string()", ""},
    };
    for (const CheckRow& row : rows) {
        CAPTURE(row.body);
        const std::vector<std::string> codes = check_codes(row.items, row.body);
        if (row.code.empty()) {
            CHECK(codes.empty());
        } else {
            CHECK(codes == std::vector<std::string>{std::string(row.code)});
        }
    }
}

namespace {

// The Option printers the program rows use; a row that uses none still runs (an
// unreachable function is only warning W0001).
constexpr std::string_view kShowFunctions =
    "fn show_i(o: Option<Int256>) -> String\neffects: none\n{\n    match o {\n"
    "        Some(v) => return v.to_string()\n        None => return \"None\"\n    }\n}\n\n"
    "fn show_u(o: Option<UInt256>) -> String\neffects: none\n{\n    match o {\n"
    "        Some(v) => return v.to_string()\n        None => return \"None\"\n    }\n}\n\n"
    "fn show_64(o: Option<Int64>) -> String\neffects: none\n{\n    match o {\n"
    "        Some(v) => return v.to_string()\n        None => return \"None\"\n    }\n}\n\n"
    "fn show_u64(o: Option<UInt64>) -> String\neffects: none\n{\n    match o {\n"
    "        Some(v) => return v.to_string()\n        None => return \"None\"\n    }\n}\n\n"
    "fn show_32(o: Option<Int32>) -> String\neffects: none\n{\n    match o {\n"
    "        Some(v) => return v.to_string()\n        None => return \"None\"\n    }\n}\n\n";

// `module Wide` with the printers and an entry that runs `setup`, then prints `shown`
// unless it is empty. The entry declares io.stdout only when it prints (AZ-E0502).
std::string program(std::string_view setup, std::string_view shown) {
    const std::string effects = shown.empty() ? "none" : "io.stdout";
    std::string text = "module Wide\n\n" + std::string(kShowFunctions) +
                       "entry main() -> ExitCode\neffects: " + effects + "\n{\n" + indented(setup);
    if (!shown.empty()) {
        text += "    print(text: " + std::string(shown) + ")\n";
    }
    text += "    return ExitCode.Success\n}\n";
    return expand(text);
}

struct Ran {
    int code = -1;
    std::string out;
    std::string err;
};

// `azri run wide.azr` on `text`, read from memory.
Ran run_text(const std::string& text) {
    const azri::SourceFile source("wide.azr", text);
    std::ostringstream out;
    std::ostringstream err;
    const int code = azri::run_command(azri::Command::run, source, {}, false, out, err);
    return Ran{code, out.str(), err.str()};
}

struct OutputRow {
    std::string_view setup;
    std::string_view shown;
    std::string_view printed;  // MAXI, MINI, MAXU and TWO255 spelled out by expand
};

}  // namespace

TEST_CASE("azri run: Int256 and UInt256 operators print their exact results") {
    const OutputRow rows[] = {
        {"let x: Int256 = MAXI", "x.to_string()", "MAXI"},
        {"let x: Int256 = MINI", "x.to_string()", "MINI"},
        {"let x: UInt256 = MAXU", "x.to_string()", "MAXU"},
        {"let x: UInt256 = 0xFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF",
         "x.to_string()", "MAXU"},
        {"let x: Int256 = 18446744073709551616", "(x * x).to_string()",
         "340282366920938463463374607431768211456"},
        {"let x: Int256 = -18446744073709551616", "(x * x * x).to_string()",
         "-6277101735386680763835789423207666416102355444464034512896"},
        {"let x: Int256 = -7\nlet y: Int256 = 2",
         "(x / y).to_string().concat(other: \" \").concat(other: (x % y).to_string())", "-3 -1"},
        {"let x: Int256 = 7\nlet y: Int256 = -2",
         "(x / y).to_string().concat(other: \" \").concat(other: (x % y).to_string())", "-3 1"},
        {"let x: Int256 = MINI\nlet y: Int256 = 1", "(x + y).to_string()",
         "-57896044618658097711785492504343953926634992332820282019728792003956564819967"},
        {"let x: Int256 = 5", "(-x).to_string()", "-5"},
        {"let x: UInt256 = MAXU\nlet y: UInt256 = 18446744073709551616",
         "(x / y).to_string().concat(other: \" \").concat(other: (x % y).to_string())",
         "6277101735386680763835789423207666416102355444464034512895 18446744073709551615"},
        {"let u: UInt256 = 0xFF00\nlet v: UInt256 = 0x0FF0",
         "(u & v).to_string().concat(other: (u | v).to_string()).concat(other: (u ^ v).to_string())",
         "38406552061680"},
        {"let u: UInt256 = 0", "(~u).to_string()", "MAXU"},
        {"let u: UInt256 = 1", "(u << 255).to_string()", "TWO255"},
        {"let u: UInt256 = MAXU", "(u >> 255).to_string()", "1"},
        {"let u: UInt256 = MAXU", "(u << 1).to_string()",
         "115792089237316195423570985008687907853269984665640564039457584007913129639934"},
        {"let a: Int256 = MINI\nlet b: Int256 = MAXI", "(a < b).to_string()", "true"},
        {"let a: Int256 = -1\nlet b: Int256 = 0", "(a < b).to_string()", "true"},
        {"let a: UInt256 = MAXU\nlet b: UInt256 = 1", "(a > b).to_string()", "true"},
        {"let a: Int256 = 3\nlet b: Int256 = 3", "(a == b).to_string()", "true"},
        {"let mut x: UInt256 = 0\nlet y: UInt256 = 18446744073709551616\nlet mut i: Int64 = 0\n"
         "while i < 1000 {\n    x = x + y\n    i = i + 1\n}",
         "x.to_string()", "18446744073709551616000"},
    };
    for (const OutputRow& row : rows) {
        CAPTURE(row.setup);
        const Ran ran = run_text(program(row.setup, row.shown));
        CAPTURE(ran.err);
        CHECK(ran.code == 0);
        CHECK(ran.out == expand(std::string(row.printed)) + "\n");
    }
}

TEST_CASE("azri run: checked_*, wrapping_*, conversions, text and Dictionary keys") {
    const OutputRow rows[] = {
        {"let a: Int256 = MAXI\nlet b: Int256 = 1", "show_i(o: checked_add(a: a, b: b))", "None"},
        {"let a: Int256 = 40\nlet b: Int256 = 2", "show_i(o: checked_add(a: a, b: b))", "42"},
        {"let a: Int256 = MINI\nlet b: Int256 = -1",
         "show_i(o: checked_div(a: a, b: b)).concat(other: show_i(o: checked_rem(a: a, b: b)))",
         "NoneNone"},
        {"let a: Int256 = 1\nlet b: Int256 = 0", "show_i(o: checked_div(a: a, b: b))", "None"},
        {"let a: Int256 = MINI", "show_i(o: checked_neg(a: a))", "None"},
        {"let a: UInt256 = 0", "show_u(o: checked_neg(a: a))", "0"},
        {"let a: UInt256 = 1", "show_u(o: checked_neg(a: a))", "None"},
        {"let a: UInt256 = 0\nlet b: UInt256 = 1", "show_u(o: checked_sub(a: a, b: b))", "None"},
        {"let a: UInt256 = MAXU\nlet b: UInt256 = 2", "show_u(o: checked_mul(a: a, b: b))", "None"},
        {"let a: Int256 = MAXI\nlet b: Int256 = 1", "wrapping_add(a: a, b: b).to_string()", "MINI"},
        {"let a: Int256 = MINI\nlet b: Int256 = 1", "wrapping_sub(a: a, b: b).to_string()", "MAXI"},
        {"let a: UInt256 = MAXU", "wrapping_mul(a: a, b: a).to_string()", "1"},
        {"let a: Int256 = MINI", "wrapping_neg(a: a).to_string()", "MINI"},
        {"let a: UInt256 = 1", "wrapping_neg(a: a).to_string()", "MAXU"},
        {"let a: UInt256 = MAXU\nlet b: UInt256 = 1", "wrapping_add(a: a, b: b).to_string()", "0"},
        {"let a: Int32 = -5", "Int256.from(x: a).to_string()", "-5"},
        {"let a: Int64 = -9223372036854775808", "Int256.from(x: a).to_string()",
         "-9223372036854775808"},
        {"let a: UInt64 = 18446744073709551615",
         "Int256.from(x: a).to_string().concat(other: UInt256.from(x: a).to_string())",
         "1844674407370955161518446744073709551615"},
        {"let a: Int256 = -9223372036854775808", "show_64(o: Int64.checked_from(x: a))",
         "-9223372036854775808"},
        {"let a: Int256 = 9223372036854775808", "show_64(o: Int64.checked_from(x: a))", "None"},
        {"let a: Int256 = -2147483648", "show_32(o: Int32.checked_from(x: a))", "-2147483648"},
        {"let a: Int256 = 2147483648", "show_32(o: Int32.checked_from(x: a))", "None"},
        {"let a: Int256 = -1", "show_u64(o: UInt64.checked_from(x: a))", "None"},
        {"let a: UInt256 = 18446744073709551615", "show_u64(o: UInt64.checked_from(x: a))",
         "18446744073709551615"},
        {"let a: UInt256 = 18446744073709551616", "show_u64(o: UInt64.checked_from(x: a))", "None"},
        {"let a: UInt256 = 9223372036854775807", "show_64(o: Int64.checked_from(x: a))",
         "9223372036854775807"},
        {"let a: UInt256 = MAXU", "show_64(o: Int64.checked_from(x: a))", "None"},
        {"let a: Int256 = -1", "show_u(o: UInt256.checked_from(x: a))", "None"},
        {"let a: Int256 = MAXI", "show_u(o: UInt256.checked_from(x: a))", "MAXI"},
        {"let a: UInt256 = TWO255", "show_i(o: Int256.checked_from(x: a))", "None"},
        {"let a: UInt256 = MAXI", "show_i(o: Int256.checked_from(x: a))", "MAXI"},
        {"let a: Int64 = -1", "show_u(o: UInt256.checked_from(x: a))", "None"},
        {"let a: Int32 = -7", "show_i(o: Int256.checked_from(x: a))", "-7"},
        {"let a: UInt64 = 18446744073709551615", "show_i(o: Int256.checked_from(x: a))",
         "18446744073709551615"},
        {"let z: Float64 = 0.0\nlet f: Float64 = z / z", "show_i(o: Int256.checked_from(x: f))",
         "None"},
        {"let z: Float64 = 0.0\nlet f: Float64 = 1.0 / z", "show_u(o: UInt256.checked_from(x: f))",
         "None"},
        {"let z: Float64 = 0.0\nlet f: Float64 = -1.0 / z", "show_i(o: Int256.checked_from(x: f))",
         "None"},
        {"let f: Float64 = -2.5", "show_i(o: Int256.checked_from(x: f))", "-2"},
        {"let f: Float64 = -0.5", "show_u(o: UInt256.checked_from(x: f))", "0"},
        {"let f: Float64 = -1.5", "show_u(o: UInt256.checked_from(x: f))", "None"},
        {"let f: Float64 = 1.0e30", "show_i(o: Int256.checked_from(x: f))",
         "1000000000000000019884624838656"},
        {"let u: UInt256 = TWO255\nlet f: Float64 = Float64.round_from(x: u)",
         "show_i(o: Int256.checked_from(x: f)).concat(other: \" \").concat(other: show_u(o: "
         "UInt256.checked_from(x: f))).concat(other: \" \").concat(other: show_i(o: "
         "Int256.checked_from(x: -f)))",
         "None TWO255 MINI"},
        {"let u: UInt256 = MAXU\nlet f: Float64 = Float64.round_from(x: u)",
         "show_u(o: UInt256.checked_from(x: f))", "None"},
        {"let u: UInt256 = 9007199254740993", "Float64.round_from(x: u).to_string()",
         "9007199254740992"},
        {"let u: UInt256 = 9007199254740995", "Float64.round_from(x: u).to_string()",
         "9007199254740996"},
        {"let i: Int256 = -9007199254740993", "Float64.round_from(x: i).to_string()",
         "-9007199254740992"},
        {"let tie: UInt256 = 18446744073709553664\nlet low: UInt256 = 18446744073709551616",
         "(Float64.round_from(x: tie) == Float64.round_from(x: low)).to_string()", "true"},
        {"let tie: UInt256 = 18446744073709557760\nlet high: UInt256 = 18446744073709559808",
         "(Float64.round_from(x: tie) == Float64.round_from(x: high)).to_string()", "true"},
        {"let s: String = \"MINI\"", "show_i(o: s.to_int256())", "MINI"},
        {"let s: String = \"TWO255\"", "show_i(o: s.to_int256())", "None"},
        {"let s: String = \"-1\"", "show_u(o: s.to_uint256())", "None"},
        {"let s: String = \"MAXU\"", "show_u(o: s.to_uint256())", "MAXU"},
        {"let s: String = \"115792089237316195423570985008687907853269984665640564039457584007913129639936\"",
         "show_u(o: s.to_uint256())", "None"},
        {"let s: String = \"12a\"", "show_i(o: s.to_int256())", "None"},
        {"let s: String = \"\"", "show_i(o: s.to_int256())", "None"},
        {"let s: String = \"+5\"", "show_i(o: s.to_int256())", "None"},
        {"let mut d: Dictionary<UInt256, Int64> = Dictionary<UInt256, Int64>.empty()\n"
         "let k: UInt256 = MAXU\nlet j: UInt256 = 1\nd.add(key: k, value: 7)\n"
         "d.add(key: j, value: 9)\n"
         "let mut e: Dictionary<Int256, Int64> = Dictionary<Int256, Int64>.empty()\n"
         "let m: Int256 = MINI\ne.add(key: m, value: 3)",
         "d[k].to_string().concat(other: d[j].to_string()).concat(other: e[m].to_string())"
         ".concat(other: e.contains_key(key: m).to_string())",
         "793true"},
    };
    for (const OutputRow& row : rows) {
        CAPTURE(row.setup);
        const Ran ran = run_text(program(row.setup, row.shown));
        CAPTURE(ran.err);
        CHECK(ran.code == 0);
        CHECK(ran.out == expand(std::string(row.printed)) + "\n");
    }
}

TEST_CASE("azri run: Int256 and UInt256 panic with the codes of Int64 and UInt64") {
    const std::pair<std::string_view, std::string_view> rows[] = {
        {"let x: Int256 = MAXI\nlet y: Int256 = x + 1", "AZ-P0001"},
        {"let x: Int256 = MINI\nlet y: Int256 = x - 1", "AZ-P0001"},
        {"let x: Int256 = MAXI\nlet y: Int256 = x * 2", "AZ-P0001"},
        {"let x: Int256 = MINI\nlet m: Int256 = -1\nlet y: Int256 = x / m", "AZ-P0001"},
        {"let x: Int256 = MINI\nlet m: Int256 = -1\nlet y: Int256 = x % m", "AZ-P0001"},
        {"let x: Int256 = MINI\nlet y: Int256 = -x", "AZ-P0001"},
        {"let x: Int256 = 1\nlet y: Int256 = x / 0", "AZ-P0002"},
        {"let x: Int256 = 1\nlet y: Int256 = x % 0", "AZ-P0002"},
        {"let x: UInt256 = MAXU\nlet y: UInt256 = x + 1", "AZ-P0001"},
        {"let x: UInt256 = 0\nlet y: UInt256 = x - 1", "AZ-P0001"},
        {"let x: UInt256 = 1\nlet y: UInt256 = x / 0", "AZ-P0002"},
        {"let x: UInt256 = 1\nlet y: UInt256 = x << 256", "AZ-P0008"},
        {"let x: UInt256 = 1\nlet y: UInt256 = x >> 256", "AZ-P0008"},
        {"let x: UInt256 = 1\nlet s: UInt256 = MAXU\nlet y: UInt256 = x << s", "AZ-P0008"},
        {"let mut x: Int256 = MAXI\nlet y: Int256 = 1\nx = x + y", "AZ-P0001"},
    };
    for (const auto& [setup, panic] : rows) {
        CAPTURE(setup);
        const Ran ran = run_text(program(setup, ""));
        CAPTURE(ran.err);
        CHECK(ran.code == 4);
        CHECK(ran.err.find(panic) != std::string::npos);
    }
}

namespace {

vm::Value wide(vm::Value::Kind kind, std::uint64_t low) {
    const std::uint64_t limbs[4] = {low, 0, 0, 0};
    return vm::make_wide(kind, limbs);
}

}  // namespace

TEST_CASE("x = x + y on an unshared UInt256 takes no new cell after the first iteration") {
    const vm::CellRecycling recycling;
    const ir::Instruction add = ir::make(ir::Op::add);
    vm::Value x = wide(vm::Value::Kind::uint256, 1);
    const vm::Value y = wide(vm::Value::Kind::uint256, 2);
    // The fused store `x = x + y` (kLocalsStore, op_into_local): x's own cell takes
    // every result.
    const void* own = x.cell();
    for (int step = 0; step < 1000; ++step) {
        REQUIRE(vm::wide_into(add, x, x, y));
    }
    CHECK(x.cell() == own);
    CHECK(x.limbs()[0] == 2001U);
    // The plain sequence: load_local shares x's cell, so add takes a recycled cell and
    // store_local releases the old one; after the first iteration two cells alternate.
    std::set<const void*> cells;
    for (int step = 0; step < 1000; ++step) {
        vm::Value left = x;
        vm::Value sum = vm::apply_binary(add, std::move(left), y);
        x = std::move(sum);
        if (step > 0) {
            cells.insert(x.cell());
        }
    }
    if constexpr (kRecycling) {
        CHECK(cells.size() <= 2U);
    }
    CHECK(x.limbs()[0] == 4001U);
    CHECK(x.cell_refs() == 1U);
    // A temporary that owns its cell takes the next result in place: (x + y) + y.
    vm::Value temp = vm::apply_binary(add, x, y);
    const void* temp_cell = temp.cell();
    const vm::Value again = vm::apply_binary(add, std::move(temp), y);
    CHECK(again.cell() == temp_cell);
    CHECK(again.limbs()[0] == 4005U);
    CHECK(x.limbs()[0] == 4001U);  // the shared operand kept its value
}

TEST_CASE("a wide literal is one constant cell built at decode; running it copies the cell") {
    ir::FunctionBuilder builder("main", ir::make_type(ir::TypeKind::unit));
    builder.emit(ir::push_wide(ir::Num::int256, std::string(kMinI)));
    builder.emit(ir::push_wide(ir::Num::uint256, std::string(kMaxU)));
    builder.emit(ir::make(ir::Op::pop));
    builder.emit(ir::make(ir::Op::pop));
    builder.emit(ir::make(ir::Op::push_unit));
    builder.emit(ir::make(ir::Op::ret));
    const ir::Function function = builder.finish();
    for (const bool fuse : {false, true}) {
        std::vector<vm::Decoded> code = vm::decode(function, fuse);
        std::deque<vm::Value> pool;
        vm::bind_wide_constants(function, code, pool);
        REQUIRE(pool.size() == 2U);
        CHECK(code[0].code == vm::kPushWide);
        CHECK(code[1].code == vm::kPushWide);
        CHECK(&vm::wide_constant(code[0]) == &pool[0]);
        CHECK(pool[0].kind() == vm::Value::Kind::int256);
        CHECK(pool[0].limbs()[3] == (std::uint64_t{1} << 63));
        CHECK((pool[0].limbs()[0] | pool[0].limbs()[1] | pool[0].limbs()[2]) == 0U);
        CHECK(pool[1].kind() == vm::Value::Kind::uint256);
        CHECK((pool[1].limbs()[0] & pool[1].limbs()[1] & pool[1].limbs()[2] &
               pool[1].limbs()[3]) == ~std::uint64_t{0});
        const vm::Value pushed = vm::wide_constant(code[1]);  // what kPushWide pushes
        CHECK(pushed.cell() == pool[1].cell());
        CHECK(pool[1].cell_refs() == 2U);
    }
}

TEST_CASE("an image round trip keeps Int256 and UInt256 constants exactly") {
    const std::string text = program("let a: Int256 = MINI\nlet b: Int256 = MAXI\n"
                                     "let c: UInt256 = MAXU\nprint(text: a.to_string())\n"
                                     "print(text: b.to_string())",
                                     "c.to_string()");
    const azri::SourceFile root("wide.azr", text);
    const azri::Program checked = azri::check_program(root, azri::CheckMode::run);
    REQUIRE_FALSE(checked.has_errors());
    const ir::Module module = azri::lower_program(checked);
    const std::string bytes = azri::encode_image(module);
    const std::optional<ir::Module> decoded = azri::decode_image(bytes);
    REQUIRE(decoded.has_value());
    CHECK(azri::encode_image(*decoded) == bytes);
    std::vector<std::string> constants;
    for (const ir::Function& function : decoded->functions) {
        for (const ir::Instruction& in : function.code) {
            if (in.op == ir::Op::push_int && ir::is_wide(in.num)) {
                constants.push_back(in.text);
            }
        }
    }
    CHECK(constants == std::vector<std::string>{std::string(kMinI), std::string(kMaxI),
                                                std::string(kMaxU)});
    const std::string expected = expand("MINI\nMAXI\nMAXU\n");
    for (const std::uint64_t step_limit : {std::uint64_t{0}, std::uint64_t{1000000}}) {
        azri::RunHooks hooks;
        hooks.step_limit = step_limit;  // nonzero: the counted loop, decoded without fusion
        std::ostringstream out;
        std::ostringstream err;
        static_cast<void>(azri::run_module(*decoded, {}, out, err, hooks));
        CAPTURE(err.str());
        CHECK(out.str() == expected);
    }
}
