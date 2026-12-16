// STD-4 (reference §4.6): `x.to_bits()`, `Float64.from_bits(bits:)` and `I.wrapping_from(x:)`.
// First the VM's two bit casts on the binary64 patterns the card names (both zeros, 1.0,
// -2.5, the smallest subnormal, the largest finite, both infinities, the default quiet NaN
// and NaNs with other payloads); then the checker, each mistake beside the checked_from,
// round_from or `from` call that makes the same mistake; then whole programs: every ordered
// pair of distinct integer types through `azri run`, the same program through its compiled
// image in the fused loop and in the counted loop, and the verifier on the new built-ins.
// NaN bits are only ever checked through from_bits: a NaN an operation computes has the
// platform's sign and payload.

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <iterator>
#include <limits>
#include <optional>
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
#include "azri/vm_verify.hpp"

namespace {

namespace ir = azri::ir;
namespace vm = azri::vm_detail;
using ir::Builtin;
using ir::Num;
using ir::Op;

constexpr std::string_view kMaxI =
    "57896044618658097711785492504343953926634992332820282019728792003956564819967";
constexpr std::string_view kMinI =
    "-57896044618658097711785492504343953926634992332820282019728792003956564819968";
constexpr std::string_view kMaxU =
    "115792089237316195423570985008687907853269984665640564039457584007913129639935";
constexpr std::string_view kTwo255 =
    "57896044618658097711785492504343953926634992332820282019728792003956564819968";

struct Pattern {
    std::string_view hex;  // the UInt64 literal as an AZRI program writes it
    std::uint64_t bits;
};

// 0.0, -0.0, 1.0, -2.5, the smallest subnormal, the largest finite, +inf, -inf, the
// default quiet NaN, and three NaNs with other payloads (one negative).
constexpr std::array<Pattern, 12> kPatterns{{
    {"0x0", 0x0ULL},
    {"0x8000000000000000", 0x8000000000000000ULL},
    {"0x3FF0000000000000", 0x3FF0000000000000ULL},
    {"0xC004000000000000", 0xC004000000000000ULL},
    {"0x1", 0x1ULL},
    {"0x7FEFFFFFFFFFFFFF", 0x7FEFFFFFFFFFFFFFULL},
    {"0x7FF0000000000000", 0x7FF0000000000000ULL},
    {"0xFFF0000000000000", 0xFFF0000000000000ULL},
    {"0x7FF8000000000000", 0x7FF8000000000000ULL},
    {"0x7FF8000000000123", 0x7FF8000000000123ULL},
    {"0xFFF80000DEADBEEF", 0xFFF80000DEADBEEFULL},
    {"0x7FFFFFFFFFFFFFFF", 0x7FFFFFFFFFFFFFFFULL},
}};

// A host built-in on one operand, as Machine::host_builtin hands it to stdlib_builtin.
vm::Value host(Builtin which, vm::Value operand) {
    std::array<vm::Value, 2> operands{std::move(operand), vm::Value{}};
    return vm::stdlib_builtin(ir::make_builtin(which), operands.data());
}

}  // namespace

TEST_CASE("to_bits and from_bits: the binary64 pattern both ways, NaN payloads included") {
    for (const Pattern& pattern : kPatterns) {
        CAPTURE(pattern.hex);
        const vm::Value value = host(Builtin::float_from_bits, vm::make_unsigned(pattern.bits));
        REQUIRE(value.kind() == vm::Value::Kind::float64);
        CHECK(std::bit_cast<std::uint64_t>(value.real()) == pattern.bits);
        const vm::Value back = host(Builtin::float_to_bits, value);
        REQUIRE(back.kind() == vm::Value::Kind::uint64);
        CHECK(back.natural() == pattern.bits);  // to_bits(from_bits(b)) == b
    }
    using limits = std::numeric_limits<double>;
    const std::pair<double, std::uint64_t> known[] = {
        {0.0, 0x0ULL},
        {-0.0, 0x8000000000000000ULL},
        {1.0, 0x3FF0000000000000ULL},
        {-2.5, 0xC004000000000000ULL},
        {limits::denorm_min(), 0x1ULL},
        {limits::max(), 0x7FEFFFFFFFFFFFFFULL},
        {limits::infinity(), 0x7FF0000000000000ULL},
        {-limits::infinity(), 0xFFF0000000000000ULL},
    };
    for (const auto& [real, bits] : known) {
        CAPTURE(bits);
        CHECK(host(Builtin::float_to_bits, vm::make_float(real)).natural() == bits);
        const double found = host(Builtin::float_from_bits, vm::make_unsigned(bits)).real();
        CHECK(std::bit_cast<std::uint64_t>(found) == bits);
    }
    // A receiver that is a place arrives as its address and is read through it.
    vm::Value held = vm::make_float(-2.5);
    CHECK(host(Builtin::float_to_bits, vm::make_address(&held)).natural() == 0xC004000000000000ULL);
}

namespace {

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

// The error codes of the front end on a function whose body is `body`.
std::vector<std::string> check_codes(std::string_view body) {
    const std::string text =
        "module Test\n\nfn probe() -> Unit\neffects: none\n{\n" + indented(body) + "}\n";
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

constexpr std::array<std::string_view, 5> kIntegers{"Int32", "Int64", "UInt64", "Int256",
                                                    "UInt256"};

}  // namespace

TEST_CASE("the checker: wrapping_from between any two distinct integer types; to_bits, from_bits") {
    for (const std::string_view from : kIntegers) {
        for (const std::string_view to : kIntegers) {
            const std::string source = "let a: " + std::string(from) + " = 1\n";
            const std::string body = source + "let b: " + std::string(to) + " = " +
                                     std::string(to) + ".wrapping_from(x: a)";
            CAPTURE(body);
            const std::vector<std::string> codes = check_codes(body);
            if (from != to) {
                CHECK(codes.empty());
                continue;
            }
            // The same type is refused exactly as checked_from refuses it.
            const std::string checked = source + "let b: Option<" + std::string(to) + "> = " +
                                        std::string(to) + ".checked_from(x: a)";
            CHECK_FALSE(codes.empty());
            CHECK(codes == check_codes(checked));
        }
    }
    CHECK(check_codes("let f: Float64 = 1.5\nlet u: UInt64 = f.to_bits()\n"
                      "let g: Float64 = Float64.from_bits(bits: u)")
              .empty());
    CHECK(check_codes("let g: Float64 = Float64.from_bits(bits: 0x7FF8000000000123)").empty());
    CHECK(check_codes("let g: Float64 = Float64.from_bits(bits: 1)\n"
                      "let u: UInt64 = Float64.from_bits(bits: g.to_bits()).to_bits()")
              .empty());
}

namespace {

struct MistakeRow {
    std::string_view body;
    std::string_view analog;  // the same mistake on checked_from, round_from, from or is_nan
    std::string_view code;    // a code the row must report, or empty
};

}  // namespace

TEST_CASE("the checker: each mistake gets the codes of the same mistake on an older built-in") {
    const MistakeRow rows[] = {
        {"let b: Int64 = 1\nlet f: Float64 = Float64.from_bits(bits: b)",
         "let b: Int64 = 1\nlet w: UInt256 = UInt256.from(x: b)", "AZ-E0301"},
        {"let b: Int64 = Int64.wrapping_from(x: 1.5)",
         "let g: Float64 = Float64.round_from(x: 1.5)", ""},
        {"let f: Float64 = 1.5\nlet b: Int64 = Int64.wrapping_from(x: f)",
         "let f: Float64 = 1.5\nlet g: Float64 = Float64.round_from(x: f)", "AZ-E0301"},
        {"let a: Int64 = 1\nlet b: Int64 = Int64.wrapping_from(x: a)",
         "let a: Int64 = 1\nlet b: Option<Int64> = Int64.checked_from(x: a)", "AZ-E0301"},
        {"let a: Int64 = 1\nlet b: Float64 = Float64.wrapping_from(x: a)",
         "let a: Int64 = 1\nlet b: Float64 = Float64.checked_from(x: a)", "AZ-E0303"},
        {"let a: Int64 = 1\nlet b: String = String.wrapping_from(x: a)",
         "let a: Int64 = 1\nlet b: String = String.checked_from(x: a)", "AZ-E0303"},
        {"let a: Int64 = 1\nlet b: Bool = Bool.wrapping_from(x: a)",
         "let a: Int64 = 1\nlet b: Bool = Bool.checked_from(x: a)", "AZ-E0303"},
        {"let u: UInt64 = 1\nlet b: Int64 = Int64.from_bits(bits: u)",
         "let u: UInt64 = 1\nlet b: Int64 = Int64.round_from(x: u)", "AZ-E0303"},
        {"let a: Int64 = 1\nlet u: UInt64 = a.to_bits()",
         "let a: Int64 = 1\nlet u: Bool = a.is_nan()", "AZ-E0303"},
        {"let s: String = \"1\"\nlet u: UInt64 = s.to_bits()",
         "let s: String = \"1\"\nlet u: Bool = s.is_nan()", "AZ-E0303"},
        // The named-argument rule (§5.2): `bits` and `x` are the parameter names.
        {"let u: UInt64 = 1\nlet f: Float64 = Float64.from_bits(u)",
         "let a: Int32 = 1\nlet b: Int64 = Int64.from(a)", "AZ-E0107"},
        {"let a: Int64 = 1\nlet b: Int32 = Int32.wrapping_from(a)",
         "let a: Int64 = 1\nlet b: Option<Int32> = Int32.checked_from(a)", "AZ-E0107"},
        {"let u: UInt64 = 1\nlet f: Float64 = Float64.from_bits(x: u)",
         "let a: Int32 = 1\nlet b: Int64 = Int64.from(y: a)", "AZ-E0108"},
        {"let a: Int64 = 1\nlet b: Int32 = Int32.wrapping_from(y: a)",
         "let a: Int64 = 1\nlet b: Option<Int32> = Int32.checked_from(y: a)", "AZ-E0108"},
        {"let f: Float64 = 1.0\nlet u: UInt64 = f.to_bits(x: f)",
         "let f: Float64 = 1.0\nlet b: Bool = f.is_nan(x: f)", ""},
    };
    for (const MistakeRow& row : rows) {
        CAPTURE(row.body);
        const std::vector<std::string> codes = check_codes(row.body);
        CHECK_FALSE(codes.empty());
        CHECK(codes == check_codes(row.analog));
        if (!row.code.empty()) {
            CHECK(std::find(codes.begin(), codes.end(), row.code) != codes.end());
        }
    }
}

namespace {

struct WrapRow {
    std::string_view from;
    std::string_view value;
    std::string_view to;
    std::string_view printed;
};

// I.wrapping_from(x): the card's cases first, then one more row for every ordered pair they
// leave out, so that each of the 20 pairs runs; values that fit come out unchanged.
const WrapRow kWraps[] = {
    {"Int64", "-1", "UInt64", "18446744073709551615"},
    {"UInt64", "18446744073709551615", "Int64", "-1"},
    {"UInt64", "9223372036854775808", "Int64", "-9223372036854775808"},
    {"Int64", "-9223372036854775808", "Int32", "0"},
    {"Int64", "2147483648", "Int32", "-2147483648"},
    {"Int64", "4294967301", "Int32", "5"},
    {"Int32", "-1", "UInt256", kMaxU},
    {"Int256", kMinI, "Int64", "0"},
    {"UInt256", "18446744073709551623", "Int64", "7"},
    {"UInt256", kMaxU, "Int256", "-1"},
    {"Int32", "-5", "Int64", "-5"},
    {"Int32", "-1", "UInt64", "18446744073709551615"},
    {"Int32", "-2147483648", "Int256", "-2147483648"},
    {"Int32", "2147483647", "UInt256", "2147483647"},
    {"Int64", "-5", "Int256", "-5"},
    {"Int64", "9223372036854775807", "UInt256", "9223372036854775807"},
    {"UInt64", "42", "Int32", "42"},
    {"UInt64", "4294967295", "Int32", "-1"},
    {"UInt64", "18446744073709551615", "Int256", "18446744073709551615"},
    {"UInt64", "18446744073709551615", "UInt256", "18446744073709551615"},
    {"Int256", "-7", "Int32", "-7"},
    {"Int256", "-1", "UInt64", "18446744073709551615"},
    {"Int256", kMinI, "UInt256", kTwo255},
    {"Int256", kMaxI, "UInt256", kMaxI},
    {"UInt256", kMaxU, "Int32", "-1"},
    {"UInt256", "123", "UInt64", "123"},
    {"UInt256", "18446744073709551623", "UInt64", "7"},
    {"UInt256", kTwo255, "Int256", kMinI},
};

std::string text(std::string_view view) {
    return std::string(view);
}

struct Program {
    std::string text;
    std::string expected;  // its standard output
};

// `fn name() -> Unit` with io.stdout running `lines`, each indented by four spaces.
std::string printing_function(std::string_view name, const std::vector<std::string>& lines) {
    std::string out = "fn " + text(name) + "() -> Unit\neffects: io.stdout\n{\n";
    for (const std::string& line : lines) {
        out += "    " + line + "\n";
    }
    return out + "}\n\n";
}

// One program using all three built-ins: `bits` prints the to_bits of computed values and
// of every pattern through from_bits, `wraps` every row of kWraps; `main` calls both.
Program bits_program() {
    std::vector<std::string> bits{
        "let z: Float64 = 0.0",
        "let one: Float64 = 1.0",
        "let neg: Float64 = -2.5",
        "let nz: Float64 = -z",
        "let inf: Float64 = one / z",
        "let ninf: Float64 = -inf",
        "print(text: z.to_bits().to_string())",
        "print(text: nz.to_bits().to_string())",
        "print(text: one.to_bits().to_string())",
        "print(text: neg.to_bits().to_string())",
        "print(text: inf.to_bits().to_string())",
        "print(text: ninf.to_bits().to_string())",
        "let q: Float64 = Float64.from_bits(bits: 0xFFF80000DEADBEEF)",
        "let same: Float64 = Float64.from_bits(bits: q.to_bits())",
        "print(text: same.to_bits().to_string())",
        "print(text: q.is_nan().to_string())",
        "print(text: Float64.from_bits(bits: 0x7FEFFFFFFFFFFFFF).to_string())",
        "print(text: Float64.from_bits(bits: 0x1).to_string())",
        "print(text: Float64.from_bits(bits: 0xC004000000000000).to_string())",
        "let raw: UInt64 = neg.to_bits()",
        "print(text: ((raw >> 52) & 0x7FF).to_string())",
    };
    using limits = std::numeric_limits<double>;
    std::string expected;
    for (const double value : {0.0, -0.0, 1.0, -2.5, limits::infinity(), -limits::infinity()}) {
        expected += std::to_string(std::bit_cast<std::uint64_t>(value)) + "\n";
    }
    expected += std::to_string(0xFFF80000DEADBEEFULL) + "\ntrue\n";
    expected += vm::float_to_string(limits::max()) + "\n";
    expected += vm::float_to_string(limits::denorm_min()) + "\n-2.5\n1024\n";
    for (const Pattern& pattern : kPatterns) {
        bits.push_back("print(text: Float64.from_bits(bits: " + text(pattern.hex) +
                       ").to_bits().to_string())");
        expected += std::to_string(pattern.bits) + "\n";
    }
    std::vector<std::string> wraps;
    for (std::size_t index = 0; index < std::size(kWraps); ++index) {
        const WrapRow& row = kWraps[index];
        const std::string local = "a" + std::to_string(index);
        wraps.push_back("let " + local + ": " + text(row.from) + " = " + text(row.value));
        wraps.push_back("print(text: " + text(row.to) + ".wrapping_from(x: " + local +
                        ").to_string())");
        expected += text(row.printed) + "\n";
    }
    Program out;
    out.text = "module Bits\n\n" + printing_function("bits", bits) +
               printing_function("wraps", wraps) +
               "entry main() -> ExitCode\neffects: io.stdout\n{\n    bits()\n    wraps()\n"
               "    return ExitCode.Success\n}\n";
    out.expected = std::move(expected);
    return out;
}

struct Ran {
    int code = -1;
    std::string out;
    std::string err;
};

// `azri run bits.azr` on `source`, read from memory.
Ran run_text(const std::string& source) {
    const azri::SourceFile file("bits.azr", source);
    std::ostringstream out;
    std::ostringstream err;
    const int code = azri::run_command(azri::Command::run, file, {}, false, out, err);
    return Ran{code, out.str(), err.str()};
}

}  // namespace

TEST_CASE("azri run: every ordered pair of integer types wraps; to_bits and from_bits print") {
    const Program program = bits_program();
    const Ran ran = run_text(program.text);
    CAPTURE(ran.err);
    CHECK(ran.code == 0);
    CHECK(ran.out == program.expected);
}

TEST_CASE("the same program runs alike in the fused loop and the counted loop of its image") {
    const Program program = bits_program();
    const azri::SourceFile root("bits.azr", program.text);
    const azri::Program checked = azri::check_program(root, azri::CheckMode::run);
    REQUIRE_FALSE(checked.has_errors());
    const ir::Module module = azri::lower_program(checked);
    // The verifier models the new built-ins: no function of the program fails it.
    for (const ir::Function& function : module.functions) {
        CAPTURE(function.name);
        const vm::Verdict verdict = vm::verify_function(module, function).verdict;
        CHECK(verdict != vm::Verdict::underflow);
        CHECK(verdict != vm::Verdict::merge_depth);
        CHECK(verdict != vm::Verdict::short_call);
        CHECK(verdict != vm::Verdict::scope);
    }
    // The image keeps the built-ins' numbers: it decodes and encodes to the same bytes.
    const std::string bytes = azri::encode_image(module);
    const std::optional<ir::Module> decoded = azri::decode_image(bytes);
    REQUIRE(decoded.has_value());
    CHECK(azri::encode_image(*decoded) == bytes);
    std::vector<std::string> outputs;
    for (const std::uint64_t step_limit : {std::uint64_t{0}, std::uint64_t{10000000}}) {
        azri::RunHooks hooks;
        hooks.step_limit = step_limit;  // nonzero: the counted loop, decoded without fusion
        std::ostringstream out;
        std::ostringstream err;
        const azri::RunResult result = azri::run_module(*decoded, {}, out, err, hooks);
        CAPTURE(err.str());
        CHECK(result.exit_code == 0);
        outputs.push_back(out.str());
    }
    CHECK(outputs[0] == program.expected);
    CHECK(outputs[1] == outputs[0]);
}

namespace {

ir::Module module_of(std::vector<ir::Instruction> code) {
    ir::Function main;
    main.name = "main";
    main.result = ir::make_type(ir::TypeKind::exit_code);
    main.code = std::move(code);
    ir::Module module;
    module.path = "bits.azr";
    module.text = "\n";
    module.functions.push_back(std::move(main));
    module.entry = 0;
    return module;
}

}  // namespace

TEST_CASE("a verified function runs the three built-ins, scalar and wide, in both loops") {
    ir::Instruction narrow = ir::make_builtin(Builtin::wrapping_from, Num::int32);
    ir::Instruction wide = ir::make_builtin(Builtin::wrapping_from, Num::int64);
    wide.b = ir::kWideOperands;  // a UInt256 operand: vm_wide.cpp's path
    const std::vector<ir::Instruction> code{
        ir::push_uint(0xFFF80000DEADBEEFULL),
        ir::make_builtin(Builtin::float_from_bits),
        ir::make_builtin(Builtin::float_to_bits),
        ir::make_builtin(Builtin::to_string),
        ir::make_builtin(Builtin::print),
        ir::make(Op::pop),
        ir::push_uint(0x1'0000'0005ULL),
        narrow,
        ir::make_builtin(Builtin::to_string),
        ir::make_builtin(Builtin::print),
        ir::make(Op::pop),
        ir::push_wide(Num::uint256, std::string(kMaxU)),
        wide,
        ir::make_builtin(Builtin::to_string),
        ir::make_builtin(Builtin::print),
        ir::make(Op::pop),
        ir::make_variant(ir::kExitSuccessTag, false),
        ir::make(Op::ret),
    };
    const ir::Module module = module_of(code);
    CHECK(vm::verify_function(module, module.functions[0]).verified());
    for (const std::uint64_t step_limit : {std::uint64_t{0}, std::uint64_t{1000000}}) {
        azri::RunHooks hooks;
        hooks.step_limit = step_limit;
        std::ostringstream out;
        std::ostringstream err;
        const azri::RunResult result = azri::run_module(module, {}, out, err, hooks);
        CAPTURE(err.str());
        CHECK(result.exit_code == 0);
        CHECK(out.str() == std::to_string(0xFFF80000DEADBEEFULL) + "\n5\n-1\n");
    }
}
