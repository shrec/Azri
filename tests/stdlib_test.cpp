// STD-1 (reference §4.6): the built-ins that rebuilding real programs showed missing.
// Float64 math is bit for bit the C library's <cmath>, the three format functions byte
// for byte its snprintf (10,000 random doubles at precisions 0..20, through the VM);
// from_code_point and code_points round-trip every sampled scalar; env_var and the
// clocks need `process`, the file built-ins `io.fs` (AZ-E0501, AZ-E0502), and those
// answer Error(IoError) instead of panicking. Every new built-in is modeled by the
// VM-10 verifier, and a verified function calling one runs on its verified codes.

#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <doctest.h>

#include "azri/cli.hpp"
#include "azri/ir.hpp"
#include "azri/source.hpp"
#include "azri/vm.hpp"
#include "azri/vm_decode.hpp"
#include "azri/vm_flow.hpp"
#include "azri/vm_internal.hpp"
#include "azri/vm_verify.hpp"
#include "scratch_dir.hpp"

#ifndef _WIN32
#include <unistd.h>
#endif

namespace {

namespace fs = std::filesystem;
namespace ir = azri::ir;
namespace vm = azri::vm_detail;
using ir::Builtin;
using ir::Num;
using ir::Op;

struct Outcome {
    int code;
    std::string out;
    std::string err;
};

// `azri <command> std.azr` on `text`, read from memory.
Outcome command(azri::Command which, const std::string& text) {
    const azri::SourceFile source("std.azr", text);
    std::ostringstream out;
    std::ostringstream err;
    const int code = azri::run_command(which, source, {}, false, out, err, azri::RunHooks{});
    return Outcome{code, out.str(), err.str()};
}

bool mentions(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

// `module Std`, then `items` (each followed by a blank line), then `entry main` with
// `effects` running `body`, whose lines are indented by four spaces.
std::string program(std::string_view effects, std::string_view body, std::string_view items = {}) {
    return "module Std\n\n" + std::string(items) + "entry main() -> ExitCode\neffects: " +
           std::string(effects) + "\n{\n" + std::string(body) + "    return ExitCode.Success\n}\n";
}

std::uint64_t bits(double value) {
    return std::bit_cast<std::uint64_t>(value);
}

// `value` hidden from the optimizer: the test's own <cmath> call then runs in the C
// library at run time, as the VM's does, and is never folded at compile time.
double opaque(double value) {
    volatile double hidden = value;
    return hidden;
}

// A built-in on `first` and `second` as Machine::host_builtin hands them over.
vm::Value call(Builtin which, vm::Value first, vm::Value second = vm::Value{}) {
    std::array<vm::Value, 2> operands{std::move(first), std::move(second)};
    return vm::stdlib_builtin(ir::make_builtin(which), operands.data());
}

ir::Module module_of(std::vector<ir::Instruction> code) {
    ir::Function main;
    main.name = "main";
    main.result = ir::make_type(ir::TypeKind::exit_code);
    main.code = std::move(code);
    ir::Module module;
    module.path = "std.azr";
    module.text = "\n";
    module.functions.push_back(std::move(main));
    module.entry = 0;
    return module;
}

// Runs `code`, which leaves the operand stack as it found it, as `entry main`.
azri::RunResult run_code(std::vector<ir::Instruction> code, std::string& out) {
    code.push_back(ir::make_variant(ir::kExitSuccessTag, false));
    code.push_back(ir::make(Op::ret));
    std::ostringstream stdout_text;
    std::ostringstream stderr_text;
    azri::RunResult result = azri::run_module(module_of(std::move(code)), {}, stdout_text,
                                              stderr_text, {});
    out = stdout_text.str();
    return result;
}

std::vector<double> special_values() {
    using limits = std::numeric_limits<double>;
    return {0.0,          -0.0,          1.0,          -1.0,          0.5,
            -0.5,         2.5,           -2.5,         3.5,           0.7,
            2.0,          10.0,          1e-5,         1e300,         -1e300,
            3.141592653589793, 1.5707963267948966, limits::denorm_min(), -limits::denorm_min(),
            1e-310,       limits::min(), limits::max(), -limits::max(), limits::infinity(),
            -limits::infinity(), limits::quiet_NaN(), -limits::quiet_NaN()};
}

// The special values, then random ones: any 64-bit pattern (NaN, infinities and
// subnormals among them) and values in [-4, 4).
std::vector<double> math_inputs() {
    std::vector<double> inputs = special_values();
    std::mt19937_64 random(20261216);
    for (int index = 0; index < 2000; ++index) {
        inputs.push_back(std::bit_cast<double>(random()));
        inputs.push_back(std::ldexp(static_cast<double>(random() >> 11), -53) * 8.0 - 4.0);
    }
    return inputs;
}

struct Unary {
    Builtin builtin;
    double (*reference)(double);
};

std::vector<Unary> unary_rows() {
    return {{Builtin::float_sqrt, [](double x) { return std::sqrt(x); }},
            {Builtin::float_floor, [](double x) { return std::floor(x); }},
            {Builtin::float_ceil, [](double x) { return std::ceil(x); }},
            {Builtin::float_trunc, [](double x) { return std::trunc(x); }},
            {Builtin::float_round, [](double x) { return std::round(x); }},
            {Builtin::float_abs, [](double x) { return std::fabs(x); }},
            {Builtin::float_exp, [](double x) { return std::exp(x); }},
            {Builtin::float_ln, [](double x) { return std::log(x); }},
            {Builtin::float_log10, [](double x) { return std::log10(x); }},
            {Builtin::float_log2, [](double x) { return std::log2(x); }},
            {Builtin::float_sin, [](double x) { return std::sin(x); }},
            {Builtin::float_cos, [](double x) { return std::cos(x); }},
            {Builtin::float_tan, [](double x) { return std::tan(x); }},
            {Builtin::float_asin, [](double x) { return std::asin(x); }},
            {Builtin::float_acos, [](double x) { return std::acos(x); }},
            {Builtin::float_atan, [](double x) { return std::atan(x); }}};
}

struct Binary {
    Builtin builtin;
    double (*reference)(double, double);
};

std::vector<Binary> binary_rows() {
    return {{Builtin::float_pow, [](double x, double y) { return std::pow(x, y); }},
            {Builtin::float_atan2, [](double y, double x) { return std::atan2(y, x); }},
            {Builtin::float_rem, [](double x, double y) { return std::fmod(x, y); }}};
}

// The text C snprintf makes of `value` with "%.*<conversion>" and `precision`.
std::string c_format(char conversion, int precision, double value) {
    std::array<char, 1100> buffer{};
    int length = 0;
    if (conversion == 'f') {
        length = std::snprintf(buffer.data(), buffer.size(), "%.*f", precision, value);
    } else if (conversion == 'e') {
        length = std::snprintf(buffer.data(), buffer.size(), "%.*e", precision, value);
    } else {
        length = std::snprintf(buffer.data(), buffer.size(), "%.*g", precision, value);
    }
    REQUIRE(length >= 0);
    REQUIRE(static_cast<std::size_t>(length) < buffer.size());
    return std::string(buffer.data(), static_cast<std::size_t>(length));
}

std::optional<std::string> from_code_point(std::int64_t code) {
    const vm::Value result = call(Builtin::from_code_point, vm::make_signed(Num::int64, code));
    if (result.tag() == ir::kNoneTag) {
        return std::nullopt;
    }
    return result.items().at(0).text();
}

std::vector<std::int64_t> code_points(const std::string& text) {
    const vm::Value result = call(Builtin::string_code_points, vm::make_string(text));
    std::vector<std::int64_t> out;
    for (const vm::Value& item : result.items()) {
        out.push_back(item.integer());
    }
    return out;
}

std::string utf8(const fs::path& path) {
    const std::u8string bytes = path.generic_u8string();
    return std::string(bytes.begin(), bytes.end());
}

// An io.fs built-in on `path` (and `second`), as Machine::host_builtin calls it.
vm::Value fs_call(Builtin which, const fs::path& path, const std::string& second = {}) {
    std::array<vm::Value, 2> operands{vm::make_string(utf8(path)), vm::make_string(second)};
    return vm::file_builtin(ir::make_builtin(which), operands.data());
}

// "ok", or the IoError variant name of a Result.
std::string outcome_of(const vm::Value& result) {
    if (result.tag() == ir::kOkTag) {
        return "ok";
    }
    switch (result.items().at(0).tag()) {
        case ir::kIoNotFoundTag:
            return "NotFound";
        case ir::kIoPermissionDeniedTag:
            return "PermissionDenied";
        case ir::kIoInvalidUtf8Tag:
            return "InvalidUtf8";
        default:
            return "Other";
    }
}

// Sets AZRI_STD1_PROBE to "héllo" in this process's environment.
void set_probe() {
#ifdef _WIN32
    REQUIRE(_wputenv(L"AZRI_STD1_PROBE=héllo") == 0);
#else
    REQUIRE(::setenv("AZRI_STD1_PROBE", "h\xC3\xA9llo", 1) == 0);
#endif
}

}  // namespace

TEST_CASE("Float64 math is bit for bit <cmath>: NaN, infinities, -0.0 and subnormals included") {
    const std::vector<double> inputs = math_inputs();
    std::size_t mismatches = 0;
    std::string first;
    const auto compare = [&](Builtin which, double expected, const vm::Value& result,
                             double input) {
        if (result.kind() != vm::Value::Kind::float64 || bits(result.real()) != bits(expected)) {
            if (mismatches++ == 0) {
                first = std::string(azri::builtin_name(which)) + " of " +
                        std::to_string(bits(input)) + ": " + std::to_string(bits(result.real())) +
                        " != " + std::to_string(bits(expected));
            }
        }
    };
    for (const double input : inputs) {
        for (const Unary& row : unary_rows()) {
            compare(row.builtin, row.reference(opaque(input)),
                    call(row.builtin, vm::make_float(input)), input);
        }
    }
    const std::vector<double> specials = special_values();
    for (std::size_t index = 0; index < inputs.size(); ++index) {
        const double x = inputs[index];
        const double y = index < specials.size() * specials.size()
                             ? specials[index % specials.size()]
                             : inputs[(index * 7 + 3) % inputs.size()];
        const double left = index < specials.size() * specials.size()
                                ? specials[index / specials.size()]
                                : x;
        for (const Binary& row : binary_rows()) {
            compare(row.builtin, row.reference(opaque(left), opaque(y)),
                    call(row.builtin, vm::make_float(left), vm::make_float(y)), left);
        }
    }
    CAPTURE(first);
    CHECK(mismatches == 0);
}

TEST_CASE("is_nan, is_infinite and is_finite classify every special value like C") {
    for (const double input : special_values()) {
        CAPTURE(input);
        CHECK(call(Builtin::float_is_nan, vm::make_float(input)).flag() == std::isnan(input));
        CHECK(call(Builtin::float_is_infinite, vm::make_float(input)).flag() == std::isinf(input));
        CHECK(call(Builtin::float_is_finite, vm::make_float(input)).flag() == std::isfinite(input));
    }
    CHECK(call(Builtin::float_round, vm::make_float(-2.5)).real() == -3.0);  // away from zero
    CHECK(call(Builtin::float_round, vm::make_float(0.5)).real() == 1.0);
}

TEST_CASE("to_string_fixed, to_string_exponent, to_string_general are snprintf's text") {
    constexpr std::array<std::pair<Builtin, char>, 3> formats{{
        {Builtin::float_to_string_fixed, 'f'},
        {Builtin::float_to_string_exponent, 'e'},
        {Builtin::float_to_string_general, 'g'},
    }};
    std::vector<double> values = special_values();
    std::mt19937_64 random(0x5D11);
    for (int index = 0; index < 10000; ++index) {
        const std::uint64_t raw = random();
        // Every fourth is any 64-bit pattern (NaN, infinities, subnormals); the others
        // have everyday magnitudes, up to 2^20, where %.20f stays short.
        const double magnitude =
            std::ldexp(static_cast<double>(raw >> 11), static_cast<int>(raw % 81) - 113);
        values.push_back(index % 4 == 0 ? std::bit_cast<double>(raw)
                                        : ((raw & 0x400U) != 0 ? -magnitude : magnitude));
    }
    std::vector<ir::Instruction> code;
    std::vector<std::string> expected;
    for (std::size_t index = 0; index < values.size(); ++index) {
        // The specials at every precision 0..20; the random values cycle through them.
        const std::size_t sweeps = index < special_values().size() ? 21 : 1;
        for (std::size_t sweep = 0; sweep < sweeps; ++sweep) {
            const int precision = static_cast<int>(sweeps == 21 ? sweep : index % 21);
            for (const auto& [builtin, conversion] : formats) {
                code.push_back(ir::push_float(values[index]));
                code.push_back(ir::push_int(Num::int64, precision));
                code.push_back(ir::make_builtin(builtin));
                code.push_back(ir::make_builtin(Builtin::print));
                code.push_back(ir::make(Op::pop));
                expected.push_back(c_format(conversion, precision, values[index]));
            }
        }
    }
    REQUIRE(expected.size() >= 30000);
    std::string out;
    const azri::RunResult result = run_code(std::move(code), out);
    REQUIRE(result.exit_code == 0);
    std::istringstream lines(out);
    std::string line;
    std::size_t index = 0;
    std::size_t mismatches = 0;
    while (std::getline(lines, line)) {
        if (index >= expected.size() || line != expected[index]) {
            if (mismatches++ == 0 && index < expected.size()) {
                CAPTURE(index);
                CHECK(line == expected[index]);
            }
        }
        ++index;
    }
    CHECK(index == expected.size());
    CHECK(mismatches == 0);
}

TEST_CASE("a format digits or precision outside 0..1000 panics AZ-P0007; 1000 formats") {
    for (const std::int64_t digits : {std::int64_t{-1}, std::int64_t{1001}}) {
        std::string out;
        const azri::RunResult result = run_code({ir::push_float(1.0), ir::push_int(Num::int64, digits),
                                                 ir::make_builtin(Builtin::float_to_string_fixed),
                                                 ir::make_builtin(Builtin::print), ir::make(Op::pop)},
                                                out);
        CHECK(result.exit_code == 4);
        REQUIRE(result.panic.has_value());
        CHECK(result.panic->code == "AZ-P0007");
    }
    const vm::Value widest = call(Builtin::float_to_string_general, vm::make_float(0.1),
                                  vm::make_signed(Num::int64, 1000));
    CHECK(widest.text() == c_format('g', 1000, 0.1));
    CHECK(call(Builtin::float_to_string_fixed, vm::make_float(1.0), vm::make_signed(Num::int64, 1000))
              .text()
              .size() == 1002);
}

TEST_CASE("from_code_point is None exactly for negatives, surrogates and past 10FFFF") {
    constexpr std::array<std::int64_t, 8> outside{-1,     std::numeric_limits<std::int64_t>::min(),
                                                  0xD800, 0xDBFF,
                                                  0xDC00, 0xDFFF,
                                                  0x110000, std::numeric_limits<std::int64_t>::max()};
    for (const std::int64_t code : outside) {
        CAPTURE(code);
        CHECK_FALSE(from_code_point(code).has_value());
    }
    const std::array<std::pair<std::int64_t, std::string>, 8> known{{
        {0x41, "A"},
        {0xE9, "\xC3\xA9"},
        {0x20AC, "\xE2\x82\xAC"},
        {0x4E2D, "\xE4\xB8\xAD"},  // CJK
        {0xAC00, "\xEA\xB0\x80"},  // Hangul
        {0x1F600, "\xF0\x9F\x98\x80"},
        {0x10FFFF, "\xF4\x8F\xBF\xBF"},
        {0, std::string(1, '\0')},
    }};
    for (const auto& [code, text] : known) {
        CAPTURE(code);
        CHECK(from_code_point(code) == text);
    }
}

TEST_CASE("code_points round-trips through from_code_point: boundaries and sampled scalars") {
    std::vector<std::int64_t> scalars{0,      0x7F,   0x80,   0x7FF,   0x800,    0xD7FF,
                                      0xE000, 0xFFFD, 0xFFFF, 0x10000, 0x10FFFF};
    for (std::int64_t code = 1; code <= 0x10FFFF; code += 97) {
        if (code < 0xD800 || code > 0xDFFF) {
            scalars.push_back(code);
        }
    }
    std::string all;
    std::size_t failures = 0;
    for (const std::int64_t code : scalars) {
        const std::optional<std::string> text = from_code_point(code);
        const bool round_trip = text && vm::valid_utf8(*text) &&
                                code_points(*text) == std::vector<std::int64_t>{code};
        failures += round_trip ? 0 : 1;
        if (text) {
            all += *text;
        }
    }
    CHECK(failures == 0);
    CHECK(code_points(all) == scalars);
    CHECK(code_points("").empty());
}

TEST_CASE("Float64 methods and code points run from AZRI source") {
    const std::string body =
        "    let two: Float64 = 2.0\n"
        "    let half: Float64 = -2.5\n"
        "    let zero: Float64 = 0.0\n"
        "    let one: Float64 = 1.0\n"
        "    let nan: Float64 = zero / zero\n"
        "    let inf: Float64 = one / zero\n"
        "    print(text: two.sqrt().to_string())\n"
        "    print(text: two.pow(y: 10.0).to_string())\n"
        "    print(text: one.atan2(x: one).to_string())\n"
        "    print(text: two.rem(y: 0.75).to_string())\n"
        "    print(text: half.round().to_string())\n"
        "    print(text: half.abs().to_string())\n"
        "    print(text: half.floor().to_string())\n"
        "    print(text: half.ceil().to_string())\n"
        "    print(text: half.trunc().to_string())\n"
        "    print(text: one.exp().ln().to_string())\n"
        "    print(text: nan.is_nan().to_string())\n"
        "    print(text: inf.is_infinite().to_string())\n"
        "    print(text: inf.is_finite().to_string())\n"
        "    print(text: two.to_string_general(precision: 14))\n"
        "    print(text: two.to_string_fixed(digits: 3))\n"
        "    print(text: two.to_string_exponent(digits: 2))\n"
        "    match from_code_point(code: 233) {\n"
        "        Some(text) => print(text: text)\n"
        "        None => print(text: \"none\")\n"
        "    }\n"
        "    match from_code_point(code: 55296) {\n"
        "        Some(text) => print(text: text)\n"
        "        None => print(text: \"none\")\n"
        "    }\n"
        "    let word: String = \"h\\u{E9}\\u{4E2D}\\u{1F600}\"\n"
        "    let points: List<Int64> = word.code_points()\n"
        "    for point: Ref<Int64> in points {\n"
        "        print(text: point.value.to_string())\n"
        "    }\n";
    const Outcome run = command(azri::Command::run, program("io.stdout", body));
    CAPTURE(run.err);
    REQUIRE(run.code == 0);
    const std::string expected =
        vm::float_to_string(std::sqrt(opaque(2.0))) + "\n1024\n" +
        vm::float_to_string(std::atan2(opaque(1.0), opaque(1.0))) + "\n0.5\n-3\n2.5\n-3\n-2\n-2\n" +
        vm::float_to_string(std::log(std::exp(opaque(1.0)))) +
        "\ntrue\ntrue\nfalse\n2\n2.000\n2.00e+00\n\xC3\xA9\nnone\n104\n233\n20013\n128512\n";
    CHECK(run.out == expected);
}

TEST_CASE("env_var, now_unix_millis and monotonic_nanos read the process") {
    set_probe();
    const vm::Value probe = call(Builtin::env_var, vm::make_string("AZRI_STD1_PROBE"));
    REQUIRE(probe.tag() == ir::kSomeTag);
    CHECK(probe.items().at(0).text() == "h\xC3\xA9llo");
    for (const char* name : {"AZRI_STD1_SURELY_UNSET_6F2A", "", "A=B"}) {
        CAPTURE(name);
        CHECK(call(Builtin::env_var, vm::make_string(name)).tag() == ir::kNoneTag);
    }
    const std::string body =
        "    match env_var(name: \"AZRI_STD1_PROBE\") {\n"
        "        Some(value) => print(text: value)\n"
        "        None => print(text: \"unset\")\n"
        "    }\n"
        "    match env_var(name: \"AZRI_STD1_SURELY_UNSET_6F2A\") {\n"
        "        Some(value) => print(text: value)\n"
        "        None => print(text: \"unset\")\n"
        "    }\n"
        "    let start: Int64 = monotonic_nanos()\n"
        "    let later: Int64 = monotonic_nanos()\n"
        "    print(text: (later >= start).to_string())\n"
        "    print(text: now_unix_millis().to_string())\n";
    const Outcome run = command(azri::Command::run, program("io.stdout, process", body));
    CAPTURE(run.err);
    REQUIRE(run.code == 0);
    const std::string prefix = "h\xC3\xA9llo\nunset\ntrue\n";
    REQUIRE(run.out.starts_with(prefix));
    const std::int64_t printed = std::stoll(run.out.substr(prefix.size()));
    const std::int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::system_clock::now().time_since_epoch())
                                 .count();
    CHECK(printed <= now);
    CHECK(now - printed < 600000);  // within ten minutes: wall-clock milliseconds
}

TEST_CASE("the new built-ins need their effects: AZ-E0501 undeclared, AZ-E0502 unused") {
    const Outcome process = command(
        azri::Command::check,
        program("io.stdout", "    print(text: now_unix_millis().to_string())\n"));
    CHECK(process.code == 3);
    CHECK(mentions(process.err, "AZ-E0501"));
    CHECK(mentions(process.err, "now_unix_millis"));

    const Outcome files = command(
        azri::Command::check,
        program("io.stdout", "    print(text: file_exists(path: \"std1\").to_string())\n"));
    CHECK(files.code == 3);
    CHECK(mentions(files.err, "AZ-E0501"));
    CHECK(mentions(files.err, "file_exists"));

    const Outcome unused = command(
        azri::Command::check,
        program("io.stdout, io.fs, process", "    print(text: \"unused\")\n"));
    CHECK(unused.code == 3);
    CHECK(mentions(unused.err, "AZ-E0502"));

    const std::string test_case = "module Std\n"
                                  "\n"
                                  "fn twice(x: Int64) -> Int64\n"
                                  "effects: none\n"
                                  "{\n"
                                  "    return x * 2\n"
                                  "}\n"
                                  "\n"
                                  "test twice {\n"
                                  "    case \"reads the clock\":\n"
                                  "        let now: Int64 = monotonic_nanos()\n"
                                  "        expect twice(x: 2) == 4\n"
                                  "}\n";
    const Outcome tested = command(azri::Command::test, test_case);
    CHECK(tested.code == 3);
    CHECK(mentions(tested.err, "AZ-E0501"));
}

TEST_CASE("the io.fs built-ins answer Error(IoError) for missing paths and existing dirs") {
    const azri_test::ScratchDir dir("stdlib_test");
    const fs::path sub = dir.path() / "sub";
    CHECK_FALSE(fs_call(Builtin::file_exists, sub).flag());
    CHECK(outcome_of(fs_call(Builtin::list_dir, sub)) == "NotFound");
    CHECK(outcome_of(fs_call(Builtin::create_dir, sub)) == "ok");
    CHECK(fs_call(Builtin::file_exists, sub).flag());
    CHECK(outcome_of(fs_call(Builtin::create_dir, sub)) == "Other");  // exists
    CHECK(outcome_of(fs_call(Builtin::create_dir, dir.path() / "missing" / "deeper")) ==
          "NotFound");
    const vm::Value empty = fs_call(Builtin::list_dir, sub);
    REQUIRE(outcome_of(empty) == "ok");
    CHECK(empty.items().at(0).items().empty());

    const fs::path file = sub / "b.txt";
    CHECK(outcome_of(fs_call(Builtin::append_text_file, file, "one")) == "ok");
    CHECK(outcome_of(fs_call(Builtin::append_text_file, file, "two")) == "ok");
    CHECK(vm::read_text_file(utf8(file)).items().at(0).text() == "onetwo");
    CHECK(outcome_of(fs_call(Builtin::append_text_file, sub, "x")) == "Other");  // a directory
    CHECK(outcome_of(fs_call(Builtin::append_text_file, dir.path() / "missing" / "f.txt", "x")) ==
          "NotFound");
    CHECK(outcome_of(fs_call(Builtin::list_dir, file)) == "Other");  // no directory

    const fs::path other = sub / "c.txt";
    CHECK(outcome_of(fs_call(Builtin::rename_file, other, utf8(file))) == "NotFound");
    std::ofstream(other, std::ios::binary) << "c";
    CHECK(outcome_of(fs_call(Builtin::rename_file, other, utf8(file))) == "ok");  // replaces
    CHECK(vm::read_text_file(utf8(file)).items().at(0).text() == "c");
    CHECK_FALSE(fs::exists(other));

    CHECK(outcome_of(fs_call(Builtin::remove_file, sub)) == "Other");  // a directory
    CHECK(outcome_of(fs_call(Builtin::remove_file, file)) == "ok");
    CHECK(outcome_of(fs_call(Builtin::remove_file, file)) == "NotFound");
    CHECK(fs::exists(sub));
}

TEST_CASE("a path with a NUL is Error(Other) in every file built-in and touches no file") {
    const azri_test::ScratchDir dir("stdlib_test");
    const fs::path file = dir.path() / "a.txt";
    std::ofstream(file, std::ios::binary) << "a";
    const std::string cut = utf8(file) + std::string("\0.bak", 5);
    const auto call = [](Builtin which, const std::string& path, const std::string& second) {
        std::array<vm::Value, 2> operands{vm::make_string(path), vm::make_string(second)};
        return vm::file_builtin(ir::make_builtin(which), operands.data());
    };
    CHECK_FALSE(call(Builtin::file_exists, cut, "").flag());
    CHECK(outcome_of(call(Builtin::remove_file, cut, "")) == "Other");
    CHECK(outcome_of(call(Builtin::rename_file, utf8(file), cut)) == "Other");
    CHECK(outcome_of(call(Builtin::rename_file, cut, utf8(dir.path() / "b.txt"))) == "Other");
    CHECK(outcome_of(call(Builtin::append_text_file, cut, "x")) == "Other");
    CHECK(outcome_of(call(Builtin::create_dir, cut, "")) == "Other");
    CHECK(outcome_of(call(Builtin::list_dir, utf8(dir.path()) + std::string(1, '\0'), "")) ==
          "Other");
    CHECK(outcome_of(vm::read_text_file(cut)) == "Other");
    CHECK(outcome_of(vm::write_text_file(cut, "x")) == "Other");
    CHECK(vm::read_text_file(utf8(file)).items().at(0).text() == "a");  // untouched
    CHECK_FALSE(fs::exists(dir.path() / "b.txt"));
}

TEST_CASE("list_dir lists entry names sorted bytewise, without . and ..") {
    const azri_test::ScratchDir dir("stdlib_test");
    for (const char8_t* name : {u8"b.txt", u8"é.txt", u8"Z.txt", u8"a.txt"}) {
        std::ofstream(dir.path() / fs::path(name), std::ios::binary) << "x";
    }
    fs::create_directory(dir.path() / "z");
    const vm::Value listed = fs_call(Builtin::list_dir, dir.path());
    REQUIRE(outcome_of(listed) == "ok");
    std::vector<std::string> names;
    for (const vm::Value& name : listed.items().at(0).items()) {
        names.push_back(name.text());
    }
    CHECK(names == std::vector<std::string>{"Z.txt", "a.txt", "b.txt", "z", "\xC3\xA9.txt"});
}

TEST_CASE("io_error_tag_of maps missing to NotFound, denied to PermissionDenied, else Other") {
    CHECK(vm::io_error_tag_of(std::make_error_code(std::errc::no_such_file_or_directory)) ==
          ir::kIoNotFoundTag);
    CHECK(vm::io_error_tag_of(std::make_error_code(std::errc::not_a_directory)) ==
          ir::kIoNotFoundTag);
    CHECK(vm::io_error_tag_of(std::make_error_code(std::errc::permission_denied)) ==
          ir::kIoPermissionDeniedTag);
    CHECK(vm::io_error_tag_of(std::make_error_code(std::errc::operation_not_permitted)) ==
          ir::kIoPermissionDeniedTag);
    CHECK(vm::io_error_tag_of(std::make_error_code(std::errc::file_exists)) == ir::kIoOtherTag);
    CHECK(vm::io_error_tag_of(std::make_error_code(std::errc::io_error)) == ir::kIoOtherTag);
}

#ifndef _WIN32
// Needs chmod of a scratch directory; root ignores permissions, so it skips as root.
TEST_CASE("a directory without write permission gives PermissionDenied, never a panic") {
    if (::geteuid() == 0) {
        MESSAGE("skipped: root ignores directory permissions");
        return;
    }
    const azri_test::ScratchDir dir("stdlib_test");
    const fs::path locked = dir.path() / "locked";
    fs::create_directory(locked);
    fs::permissions(locked, fs::perms::owner_read | fs::perms::owner_exec);
    CHECK(outcome_of(fs_call(Builtin::create_dir, locked / "inner")) == "PermissionDenied");
    CHECK(outcome_of(fs_call(Builtin::append_text_file, locked / "f.txt", "x")) ==
          "PermissionDenied");
    fs::permissions(locked, fs::perms::owner_all);
}
#endif

TEST_CASE("the file built-ins run from AZRI source, and a test case may use io.fs") {
    const azri_test::ScratchDir dir("stdlib_test");
    const std::string root = utf8(dir.path());
    const std::string items = "fn show(outcome: Result<Unit, IoError>) -> Unit\n"
                              "effects: io.stdout\n"
                              "{\n"
                              "    match outcome {\n"
                              "        Ok(_) => print(text: \"ok\")\n"
                              "        Error(problem) => print(text: problem.name())\n"
                              "    }\n"
                              "}\n"
                              "\n";
    const std::string body =
        "    let sub: String = \"" + root + "/sub\"\n"
        "    let file: String = \"" + root + "/sub/b.txt\"\n"
        "    let other: String = \"" + root + "/sub/c.txt\"\n"
        "    print(text: file_exists(path: sub).to_string())\n"
        "    show(outcome: create_dir(path: sub))\n"
        "    show(outcome: create_dir(path: sub))\n"
        "    show(outcome: append_text_file(path: file, text: \"one\"))\n"
        "    show(outcome: write_text_file(path: other, text: \"c\"))\n"
        "    match list_dir(path: sub) {\n"
        "        Ok(names) => print(text: names.join(separator: \",\"))\n"
        "        Error(problem) => print(text: problem.name())\n"
        "    }\n"
        "    show(outcome: rename_file(from: other, to: file))\n"
        "    show(outcome: rename_file(from: other, to: file))\n"
        "    show(outcome: remove_file(path: file))\n"
        "    show(outcome: remove_file(path: file))\n"
        "    print(text: file_exists(path: sub).to_string())\n";
    const Outcome run = command(azri::Command::run, program("io.stdout, io.fs", body, items));
    CAPTURE(run.err);
    REQUIRE(run.code == 0);
    CHECK(run.out == "false\nok\nOther\nok\nok\nb.txt,c.txt\nok\nNotFound\nok\nNotFound\ntrue\n");

    const std::string test_case = "module Std\n"
                                  "\n"
                                  "fn twice(x: Int64) -> Int64\n"
                                  "effects: none\n"
                                  "{\n"
                                  "    return x * 2\n"
                                  "}\n"
                                  "\n"
                                  "test twice {\n"
                                  "    case \"looks at a missing file\":\n"
                                  "        expect file_exists(path: \"" + root + "/absent\") == false\n"
                                  "        expect twice(x: 2) == 4\n"
                                  "}\n";
    const Outcome tested = command(azri::Command::test, test_case);
    CAPTURE(tested.err);
    CHECK(tested.code == 0);
}

TEST_CASE("every STD-1 built-in verifies (VM-10) and keeps its host call on the verified path") {
    for (auto index = static_cast<std::size_t>(Builtin::float_sqrt); index < ir::kBuiltinCount;
         ++index) {
        const auto builtin = static_cast<Builtin>(index);
        CAPTURE(azri::builtin_name(builtin));
        const std::uint32_t operands = vm::builtin_operands(builtin);
        CHECK(operands <= 2);
        std::vector<ir::Instruction> code(operands, ir::push_int(Num::int64, 1));
        code.push_back(ir::make_builtin(builtin));
        code.push_back(ir::make(Op::pop));
        code.push_back(ir::make_variant(ir::kExitSuccessTag, false));
        code.push_back(ir::make(Op::ret));
        const ir::Module module = module_of(std::move(code));
        const vm::FunctionFacts facts = vm::verify_function(module, module.functions[0]);
        REQUIRE(facts.verified());
        std::vector<vm::Decoded> decoded = vm::decode(module.functions[0], true);
        vm::specialize(decoded);
        vm::rewrite_verified(decoded, facts);
        if (operands > 0) {
            CHECK(decoded[0].code == vm::kVerifiedPushInt);
        }
        CHECK(decoded[operands].code == vm::code_of(Op::call_builtin));
    }
    // Run verified: sqrt, then to_string (a verified value-level call) and print.
    const std::vector<ir::Instruction> code{
        ir::push_float(2.0), ir::make_builtin(Builtin::float_sqrt),
        ir::make_builtin(Builtin::to_string), ir::make_builtin(Builtin::print), ir::make(Op::pop)};
    std::vector<ir::Instruction> whole = code;
    whole.push_back(ir::make_variant(ir::kExitSuccessTag, false));
    whole.push_back(ir::make(Op::ret));
    const ir::Module module = module_of(whole);
    REQUIRE(vm::verify_function(module, module.functions[0]).verified());
    std::vector<vm::Decoded> decoded = vm::decode(module.functions[0], true);
    vm::specialize(decoded);
    vm::rewrite_verified(decoded, vm::verify_function(module, module.functions[0]));
    CHECK(decoded[1].code == vm::code_of(Op::call_builtin));
    CHECK(decoded[2].code == vm::kVerifiedBuiltin);
    std::string out;
    const azri::RunResult result = run_code(code, out);
    CHECK(result.exit_code == 0);
    CHECK(out == vm::float_to_string(std::sqrt(opaque(2.0))) + "\n");
}
