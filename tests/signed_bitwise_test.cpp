// LANG-2: `&`, `|`, `^` and `~` on every integer type (reference §5.2, §6.2). Signed
// operands use their two's complement bits, so the result is always representable and
// none of the four panics or faults. Shifts stay UInt64 and UInt256 only: a signed shift
// is AZ-E0303 with one note naming `UInt64.wrapping_from(x: v)` and no fix, and mixed
// operand types stay AZ-E0303. First whole programs through `azri run`, then the checker,
// then one masking loop run fused (verified code), on the checked codes and counted.

#include <cstddef>
#include <initializer_list>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <doctest.h>

#include "azri/cli.hpp"
#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/ir.hpp"
#include "azri/lexer.hpp"
#include "azri/lower.hpp"
#include "azri/parser.hpp"
#include "azri/resolve.hpp"
#include "azri/source.hpp"
#include "azri/typecheck.hpp"
#include "azri/vm.hpp"
#include "azri/vm_decode.hpp"
#include "azri/vm_internal.hpp"
#include "azri/vm_verify.hpp"

namespace {

namespace vm = azri::vm_detail;

constexpr std::string_view kMaxI =
    "57896044618658097711785492504343953926634992332820282019728792003956564819967";
constexpr std::string_view kMinI =
    "-57896044618658097711785492504343953926634992332820282019728792003956564819968";
constexpr std::string_view kMaxU =
    "115792089237316195423570985008687907853269984665640564039457584007913129639935";

// `module Bits` (the stem of bits.azr) whose entry runs `setup`, one statement per line,
// then prints `shown`.
std::string program(std::string_view setup, std::string_view shown) {
    std::string text = "module Bits\n\nentry main() -> ExitCode\neffects: io.stdout\n{\n";
    while (!setup.empty()) {
        const std::size_t end = setup.find('\n');
        text += "    ";
        text += setup.substr(0, end);
        text += '\n';
        setup = end == std::string_view::npos ? std::string_view{} : setup.substr(end + 1);
    }
    text += "    print(text: " + std::string(shown) + ")\n    return ExitCode.Success\n}\n";
    return text;
}

// `module Bits` with one function `shifted` whose body is `lines`.
std::string in_function(std::initializer_list<std::string_view> lines) {
    std::string text = "module Bits\n\nfn shifted() -> Unit\neffects: none\n{\n";
    for (const std::string_view line : lines) {
        text += "    ";
        text += line;
        text += '\n';
    }
    return text + "}\n";
}

struct Ran {
    int code = -1;
    std::string out;
    std::string err;
};

// `azri run bits.azr` on `text`, read from memory.
Ran run_text(const std::string& text) {
    const azri::SourceFile source("bits.azr", text);
    std::ostringstream out;
    std::ostringstream err;
    const int code = azri::run_command(azri::Command::run, source, {}, false, out, err);
    return Ran{code, out.str(), err.str()};
}

struct Checked {
    std::vector<azri::Diagnostic> errors;  // of every stage, warnings left out
    azri::ir::Module module;               // lowered when there is no error
};

Checked check(const std::string& text) {
    const azri::SourceFile source("bits.azr", text);
    azri::DiagnosticSink sink;
    const std::vector<azri::Token> tokens = azri::lex(source, sink);
    const azri::ast::File file = azri::parse(source, tokens, sink);
    const azri::ResolvedProgram resolved = azri::resolve(source, file, sink);
    const azri::TypedProgram typed = azri::check_types(source, file, resolved, sink);
    Checked out;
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

struct Row {
    std::string setup;
    std::string shown;
    std::string printed;
};

}  // namespace

TEST_CASE("azri run: & | ^ ~ on Int32, Int64 and Int256 give two's complement results") {
    const std::string max_i(kMaxI);
    const std::string min_i(kMinI);
    const Row rows[] = {
        {"let a: Int64 = -1", "(a & 255).to_string()", "255"},
        {"let a: Int64 = -6\nlet b: Int64 = -3", "(a & b).to_string()", "-8"},
        {"let a: Int64 = -6\nlet b: Int64 = 3", "(a | b).to_string()", "-5"},
        {"let a: Int64 = -9223372036854775808\nlet b: Int64 = -1", "(a ^ b).to_string()",
         "9223372036854775807"},
        {"let a: Int64 = 9223372036854775807", "(~a).to_string()", "-9223372036854775808"},
        {"let a: Int64 = -9223372036854775808", "(a & -1).to_string()", "-9223372036854775808"},
        {"let z: Int64 = ~0", "z.to_string()", "-1"},
        {"let a: Int64 = 12", "(10 ^ a).to_string()", "6"},
        {"let flags: Int64 = 5", "((flags & 4) != 0).to_string()", "true"},
        {"let a: Int32 = -2\nlet b: Int32 = 1", "(a | b).to_string()", "-1"},
        {"let a: Int32 = -2147483648\nlet b: Int32 = -1", "(a ^ b).to_string()", "2147483647"},
        {"let a: Int32 = 2147483647", "(~a).to_string()", "-2147483648"},
        {"let a: Int32 = -1", "(a & 65535).to_string()", "65535"},
        {"let a: Int256 = -1", "(a & 255).to_string()", "255"},
        {"let a: Int256 = -6\nlet b: Int256 = -3", "(a | b).to_string()", "-1"},
        {"let a: Int256 = 0", "(~a).to_string()", "-1"},
        {"let a: Int256 = " + min_i + "\nlet b: Int256 = -1", "(a ^ b).to_string()", max_i},
        {"let a: Int256 = " + max_i, "(~a).to_string()", min_i},
        // UInt64 and UInt256 as before LANG-2.
        {"let a: UInt64 = 12\nlet b: UInt64 = 10", "(a & b).to_string()", "8"},
        {"let a: UInt64 = 12\nlet b: UInt64 = 10", "(a ^ b).to_string()", "6"},
        {"let a: UInt64 = 12", "(~a).to_string()", "18446744073709551603"},
        {"let u: UInt256 = 0", "(~u).to_string()", std::string(kMaxU)},
        {"let u: UInt256 = 0xFF00\nlet v: UInt256 = 0x0FF0", "(u | v).to_string()", "65520"},
    };
    for (const Row& row : rows) {
        CAPTURE(row.setup);
        CAPTURE(row.shown);
        const Ran ran = run_text(program(row.setup, row.shown));
        CAPTURE(ran.err);
        CHECK(ran.code == 0);
        CHECK(ran.out == row.printed + "\n");
    }
}

TEST_CASE("the checker: signed bitwise is clean; a signed shift and mixed types stay AZ-E0303") {
    for (const std::string_view type : {"Int32", "Int64", "Int256"}) {
        const std::string t(type);
        const std::string text = in_function(
            {"let x: " + t + " = 1", "let y: " + t + " = (x & 3) | (~x)",
             "let z: " + t + " = x ^ y"});
        CAPTURE(text);
        CHECK(check(text).errors.empty());
    }
    for (const std::string_view shift : {"<<", ">>"}) {
        for (const std::string_view type : {"Int32", "Int64", "Int256"}) {
            const std::string t(type);
            const std::string text = in_function(
                {"let x: " + t + " = 1", "let y: " + t + " = x " + std::string(shift) + " 1"});
            CAPTURE(text);
            const Checked checked = check(text);
            REQUIRE(checked.errors.size() == 1);
            const azri::Diagnostic& shifted = checked.errors.front();
            CHECK(shifted.code == "AZ-E0303");
            CHECK_FALSE(shifted.fix.has_value());
            REQUIRE(shifted.notes.size() == 1);
            const std::string named = type == "Int256" ? "`UInt256.wrapping_from(x: v)`"
                                                       : "`UInt64.wrapping_from(x: v)`";
            CHECK(shifted.notes.front().message.find(named) != std::string::npos);
        }
    }
    const Checked mixed =
        check(in_function({"let x: Int64 = 1", "let u: UInt64 = 2", "let y: Int64 = x & u"}));
    REQUIRE(mixed.errors.size() == 1);
    CHECK(mixed.errors.front().code == "AZ-E0303");
    CHECK(mixed.errors.front().message ==
          "operator or method not defined for the operand type: `&` on `Int64` and `UInt64`");
    CHECK(mixed.errors.front().notes.empty());
}

TEST_CASE("one Int64 masking loop: the same result fused and verified, checked and counted") {
    // Over i = -256..-1 the low byte i & 255 is 0..255 (sum 32640) and ~i is 255..0, each
    // made odd by | 1 (sum 32768).
    const std::string text =
        "module Bits\n\nfn masked(start: Int64) -> Int64\neffects: none\n{\n"
        "    let mut i: Int64 = start\n    let mut sum: Int64 = 0\n    while i < 0 {\n"
        "        let low: Int64 = i & 255\n        let flipped: Int64 = ~i\n"
        "        sum = sum + low + (flipped | 1)\n        i = i + 1\n    }\n    return sum\n}\n\n"
        "entry main() -> ExitCode\neffects: io.stdout\n{\n"
        "    print(text: masked(start: -256).to_string())\n    return ExitCode.Success\n}\n";
    CHECK(run_text(text).out == "65408\n");
    const Checked checked = check(text);
    REQUIRE(checked.errors.empty());
    const azri::ir::Module& module = checked.module;
    bool found = false;
    for (const azri::ir::Function& function : module.functions) {
        if (function.name.find("masked") != std::string::npos) {
            found = true;
            CHECK(vm::verify_function(module, function).verified());
        }
    }
    CHECK(found);
    azri::RunHooks checked_codes;  // on_destroy set: the unverified, checked codes
    checked_codes.on_destroy = [](const azri::DestroyEvent&) {};
    azri::RunHooks limited;  // a step limit: the counted loop, as `azri mcp` runs
    limited.step_limit = 100000000;
    for (const azri::RunHooks& hooks : {azri::RunHooks{}, checked_codes, limited}) {
        std::ostringstream out;
        std::ostringstream err;
        const azri::RunResult result = azri::run_module(module, {}, out, err, hooks);
        CAPTURE(err.str());
        CHECK(result.exit_code == 0);
        CHECK_FALSE(result.panic.has_value());
        CHECK(out.str() == "65408\n");
    }
}
