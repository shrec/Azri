#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <doctest.h>

#include "azri/diag.hpp"
#include "azri/ir.hpp"
#include "azri/vm.hpp"

namespace {

namespace ir = azri::ir;
using ir::Builtin;
using ir::Num;
using ir::Op;

constexpr std::int64_t kMax64 = std::numeric_limits<std::int64_t>::max();
constexpr std::int64_t kMin64 = std::numeric_limits<std::int64_t>::min();
constexpr std::int32_t kMax32 = std::numeric_limits<std::int32_t>::max();
constexpr std::int32_t kMin32 = std::numeric_limits<std::int32_t>::min();
constexpr std::uint64_t kMaxU64 = std::numeric_limits<std::uint64_t>::max();

// The module text is 20 lines of ten bytes, so offset = (line - 1) * 11 + (column - 1).
std::string source_text() {
    std::string text;
    for (int line = 0; line < 20; ++line) {
        text += "abcdefghij\n";
    }
    return text;
}

constexpr azri::Span span_at(std::uint32_t line, std::uint32_t column, std::uint32_t length) {
    const std::uint32_t start = (line - 1) * 11 + (column - 1);
    return azri::Span{start, start + length};
}

// Every panicking instruction in main sits here.
constexpr azri::Span kSite = span_at(3, 5, 5);
constexpr std::string_view kSiteText = "calc.azr:3:5-3:10";

ir::Instruction i64(std::int64_t value) {
    return ir::push_int(Num::int64, value);
}

ir::Instruction i32(std::int32_t value) {
    return ir::push_int(Num::int32, value);
}

ir::Instruction u64(std::uint64_t value) {
    return ir::push_uint(value);
}

ir::Instruction f64(double value) {
    return ir::push_float(value);
}

ir::Instruction text(std::string value) {
    return ir::push_string(std::move(value));
}

ir::Instruction op(Op code, Num num = Num::int64, azri::Span span = {}) {
    return ir::make_num(code, num, span);
}

ir::Instruction builtin(Builtin which, azri::Span span = {}) {
    return ir::make_builtin(which, span);
}

ir::Instruction slot(Op code, std::uint32_t index) {
    return ir::make_operand(code, index);
}

const ir::Type kInt64 = ir::make_type(ir::TypeKind::int64);
const ir::Type kString = ir::make_type(ir::TypeKind::string);
const ir::Type kUnit = ir::make_type(ir::TypeKind::unit);

ir::Function function(std::string name, std::uint32_t params, std::vector<ir::Local> locals,
                      std::vector<ir::Instruction> code) {
    ir::Function out;
    out.name = std::move(name);
    out.param_count = params;
    out.locals = std::move(locals);
    out.result = kUnit;
    out.code = std::move(code);
    return out;
}

// `entry main`: runs `body`, then returns ExitCode.Success.
ir::Function main_function(std::vector<ir::Instruction> body, std::vector<ir::Local> locals = {}) {
    body.push_back(ir::make_variant(ir::kExitSuccessTag, false));
    body.push_back(ir::make(Op::ret));
    ir::Function out = function("main", 0, std::move(locals), std::move(body));
    out.result = ir::make_type(ir::TypeKind::exit_code);
    return out;
}

ir::Module module_of(std::vector<ir::Function> functions) {
    ir::Module module;
    module.path = "calc.azr";
    module.text = source_text();
    module.functions = std::move(functions);
    module.entry = 0;
    return module;
}

struct Outcome {
    azri::RunResult result;
    std::string out;
    std::string err;
};

Outcome run(const ir::Module& module, const std::vector<std::string_view>& args = {},
            const azri::RunHooks& hooks = {}) {
    std::ostringstream out;
    std::ostringstream err;
    azri::RunResult result = azri::run_module(module, args, out, err, hooks);
    return Outcome{std::move(result), out.str(), err.str()};
}

Outcome run_main(std::vector<ir::Instruction> body, std::vector<ir::Local> locals = {}) {
    return run(module_of({main_function(std::move(body), std::move(locals))}));
}

// Runs `code`, which leaves one value, and returns what to_string prints for it.
std::string show(std::vector<ir::Instruction> code, std::vector<ir::Local> locals = {}) {
    code.push_back(builtin(Builtin::to_string));
    code.push_back(builtin(Builtin::print));
    code.push_back(ir::make(Op::pop));
    const Outcome outcome = run_main(std::move(code), std::move(locals));
    REQUIRE(outcome.result.exit_code == 0);
    REQUIRE(!outcome.out.empty());
    return outcome.out.substr(0, outcome.out.size() - 1);
}

// left `code` right at kSite.
Outcome binary(ir::Instruction left, ir::Instruction right, Op code, Num num) {
    return run_main({std::move(left), std::move(right), op(code, num, kSite), ir::make(Op::pop)});
}

// The §6.3 report: header with code and span, then the stack innermost first.
void check_panic(const Outcome& outcome, std::string_view code, std::string_view span_text) {
    REQUIRE(outcome.result.exit_code == 4);
    REQUIRE(outcome.result.panic.has_value());
    CHECK(outcome.result.panic->code == code);
    CHECK(outcome.result.panic->severity == azri::Severity::panic);
    const std::string head = "panic[" + std::string(code) + "]: " + std::string(span_text) + ": ";
    CHECK(outcome.err.rfind(head, 0) == 0);
}

void check_main_panic(const Outcome& outcome, std::string_view code) {
    check_panic(outcome, code, kSiteText);
    const std::string stack = "\n  at main calc.azr:3:5\n";
    CHECK(outcome.err.size() >= stack.size());
    CHECK(outcome.err.compare(outcome.err.size() - stack.size(), stack.size(), stack) == 0);
}

}  // namespace

TEST_CASE("calculator expression 2 * (3 + 4) evaluates to 14") {
    ir::FunctionBuilder builder("main", ir::make_type(ir::TypeKind::exit_code));
    const std::uint32_t value = builder.local("value", kInt64);
    // Left to right (§6.1): 2, then the parenthesized 3 + 4, then `*`.
    for (const ir::Instruction& in : {i64(2), i64(3), i64(4), op(Op::add), op(Op::mul)}) {
        builder.emit(in);
    }
    builder.emit(slot(Op::bind_local, value));
    builder.emit(text("2 * (3 + 4) = "));
    builder.emit(slot(Op::load_local, value));
    builder.emit(builtin(Builtin::to_string));
    builder.emit(builtin(Builtin::string_concat));
    builder.emit(builtin(Builtin::print));
    builder.emit(ir::make(Op::pop));
    builder.emit(ir::make_variant(ir::kExitSuccessTag, false));
    builder.emit(ir::make(Op::ret));
    const Outcome outcome = run(module_of({builder.finish()}));
    CHECK(outcome.result.exit_code == 0);
    CHECK_FALSE(outcome.result.panic.has_value());
    CHECK(outcome.out == "2 * (3 + 4) = 14\n");
    CHECK(outcome.err.empty());
}

TEST_CASE("ExitCode.Success exits 0 and ExitCode.Failure exits 1") {
    CHECK(run_main({}).result.exit_code == 0);
    const ir::Function failing =
        function("main", 0, {}, {ir::make_variant(ir::kExitFailureTag, false), ir::make(Op::ret)});
    const Outcome outcome = run(module_of({failing}));
    CHECK(outcome.result.exit_code == 1);
    CHECK_FALSE(outcome.result.panic.has_value());
}

TEST_CASE("print writes stdout and print_error writes stderr, each with LF") {
    const Outcome outcome =
        run_main({text("to out"), builtin(Builtin::print), ir::make(Op::pop), text("to err"),
                  builtin(Builtin::print_error), ir::make(Op::pop)});
    CHECK(outcome.result.exit_code == 0);
    CHECK(outcome.out == "to out\n");
    CHECK(outcome.err == "to err\n");
}

TEST_CASE("args returns the program arguments in order") {
    const ir::Module module = module_of({main_function(
        {builtin(Builtin::args), slot(Op::bind_local, 0), slot(Op::addr_local, 0),
         builtin(Builtin::vector_length), builtin(Builtin::to_string), builtin(Builtin::print),
         ir::make(Op::pop), slot(Op::addr_local, 0), i64(1), ir::make(Op::addr_index),
         ir::make(Op::load), builtin(Builtin::print), ir::make(Op::pop)},
        {{"list", ir::make_type(ir::TypeKind::vector, {kString})}})});
    const Outcome outcome = run(module, {"alpha", "beta"});
    CHECK(outcome.result.exit_code == 0);
    CHECK(outcome.out == "2\nbeta\n");
}

TEST_CASE("a panic flushes stdout, then reports code, span and call stack on stderr") {
    const ir::Function divide =
        function("divide", 2, {{"a", kInt64}, {"b", kInt64}},
                 {slot(Op::load_local, 0), slot(Op::load_local, 1),
                  op(Op::div, Num::int64, span_at(12, 3, 5)), ir::make(Op::ret)});
    const ir::Function entry = main_function(
        {text("before"), builtin(Builtin::print), ir::make(Op::pop), i64(7), i64(0),
         ir::make_operand(Op::call, 1, span_at(5, 2, 9)), ir::make(Op::pop)});
    const Outcome outcome = run(module_of({entry, divide}));
    CHECK(outcome.result.exit_code == 4);
    CHECK(outcome.out == "before\n");
    CHECK(outcome.err ==
          "panic[AZ-P0002]: calc.azr:12:3-12:8: division by zero\n"
          "  at divide calc.azr:12:3\n"
          "  at main calc.azr:5:2\n");
    REQUIRE(outcome.result.panic.has_value());
    CHECK(outcome.result.panic->message == "division by zero");
    CHECK(outcome.result.panic->span.start == span_at(12, 3, 5).start);
}

TEST_CASE("AZ-P0001 integer overflow panics for + - * / % and unary -") {
    SUBCASE("Int64 +") { check_main_panic(binary(i64(kMax64), i64(1), Op::add, Num::int64), "AZ-P0001"); }
    SUBCASE("Int64 -") { check_main_panic(binary(i64(kMin64), i64(1), Op::sub, Num::int64), "AZ-P0001"); }
    SUBCASE("Int64 *") { check_main_panic(binary(i64(kMax64), i64(2), Op::mul, Num::int64), "AZ-P0001"); }
    SUBCASE("Int64 * negative") {
        check_main_panic(binary(i64(kMin64), i64(-1), Op::mul, Num::int64), "AZ-P0001");
    }
    SUBCASE("Int32 +") { check_main_panic(binary(i32(kMax32), i32(1), Op::add, Num::int32), "AZ-P0001"); }
    SUBCASE("Int32 *") { check_main_panic(binary(i32(65536), i32(65536), Op::mul, Num::int32), "AZ-P0001"); }
    SUBCASE("UInt64 +") { check_main_panic(binary(u64(kMaxU64), u64(1), Op::add, Num::uint64), "AZ-P0001"); }
    SUBCASE("UInt64 -") { check_main_panic(binary(u64(0), u64(1), Op::sub, Num::uint64), "AZ-P0001"); }
    SUBCASE("MIN / -1") { check_main_panic(binary(i64(kMin64), i64(-1), Op::div, Num::int64), "AZ-P0001"); }
    SUBCASE("MIN % -1") { check_main_panic(binary(i32(kMin32), i32(-1), Op::rem, Num::int32), "AZ-P0001"); }
    SUBCASE("-MIN") {
        check_main_panic(run_main({i64(kMin64), op(Op::neg, Num::int64, kSite), ir::make(Op::pop)}),
                         "AZ-P0001");
    }
}

TEST_CASE("AZ-P0002 integer division or remainder by zero") {
    SUBCASE("Int64 /") {
        const Outcome outcome = binary(i64(1), i64(0), Op::div, Num::int64);
        check_main_panic(outcome, "AZ-P0002");
        CHECK(outcome.err.rfind("panic[AZ-P0002]: calc.azr:3:5-3:10: division by zero\n", 0) == 0);
    }
    SUBCASE("Int32 %") { check_main_panic(binary(i32(1), i32(0), Op::rem, Num::int32), "AZ-P0002"); }
    SUBCASE("UInt64 /") { check_main_panic(binary(u64(1), u64(0), Op::div, Num::uint64), "AZ-P0002"); }
}

TEST_CASE("AZ-P0003 vector index or string byte index out of bounds") {
    const ir::Local vector{"values", ir::make_type(ir::TypeKind::vector, {kInt64})};
    const std::vector<ir::Instruction> fill{builtin(Builtin::vector_empty), slot(Op::bind_local, 0),
                                            slot(Op::addr_local, 0), i64(5),
                                            builtin(Builtin::vector_push), ir::make(Op::pop)};
    SUBCASE("index equal to length") {
        std::vector<ir::Instruction> code = fill;
        for (const ir::Instruction& in : {slot(Op::addr_local, 0), i64(1),
                                          ir::make(Op::addr_index, kSite), ir::make(Op::load)}) {
            code.push_back(in);
        }
        check_main_panic(run_main(code, {vector}), "AZ-P0003");
    }
    SUBCASE("negative index") {
        std::vector<ir::Instruction> code = fill;
        for (const ir::Instruction& in : {slot(Op::addr_local, 0), i64(-1),
                                          ir::make(Op::addr_index, kSite), ir::make(Op::load)}) {
            code.push_back(in);
        }
        check_main_panic(run_main(code, {vector}), "AZ-P0003");
    }
    SUBCASE("byte_at") {
        check_main_panic(run_main({text("abc"), i64(3), builtin(Builtin::string_byte_at, kSite)}),
                         "AZ-P0003");
    }
}

TEST_CASE("AZ-P0004 requires violated, checked after the arguments are bound") {
    const ir::Function positive =
        function("positive", 1, {{"x", kInt64}},
                 {slot(Op::load_local, 0), i64(0), op(Op::gt), ir::make(Op::require, span_at(4, 1, 9)),
                  ir::make(Op::push_unit), ir::make(Op::ret)});
    const ir::Function entry =
        main_function({i64(-1), ir::make_operand(Op::call, 1, kSite), ir::make(Op::pop)});
    const Outcome outcome = run(module_of({entry, positive}));
    check_panic(outcome, "AZ-P0004", "calc.azr:4:1-4:10");
    CHECK(outcome.err.find("\n  at positive calc.azr:4:1\n  at main calc.azr:3:5\n") !=
          std::string::npos);
}

TEST_CASE("AZ-P0005 ensures violated, before any local is destroyed") {
    std::vector<std::string> trace;
    azri::RunHooks hooks;
    hooks.on_destroy = [&trace](const azri::DestroyEvent& event) {
        trace.push_back(std::string(event.local));
    };
    const ir::Function broken = function(
        "broken", 0, {{"kept", kString}, {"result", kInt64}},
        {text("x"), slot(Op::bind_local, 0), i64(1), slot(Op::bind_local, 1),
         slot(Op::load_local, 1), i64(2), op(Op::eq), ir::make(Op::ensure, span_at(6, 1, 11)),
         slot(Op::move_local, 1), ir::make(Op::ret)});
    const ir::Function entry =
        main_function({ir::make_operand(Op::call, 1, kSite), ir::make(Op::pop)});
    const Outcome outcome = run(module_of({entry, broken}), {}, hooks);
    check_panic(outcome, "AZ-P0005", "calc.azr:6:1-7:1");
    CHECK(outcome.err.find("\n  at broken calc.azr:6:1\n  at main calc.azr:3:5\n") !=
          std::string::npos);
    CHECK(trace.empty());  // a panic runs no destructors (§6.3, §6.5)
}

TEST_CASE("AZ-P0006 explicit panic reports its message") {
    const Outcome outcome = run_main({text("custom stop"), builtin(Builtin::panic, kSite)});
    check_main_panic(outcome, "AZ-P0006");
    CHECK(outcome.err.rfind("panic[AZ-P0006]: calc.azr:3:5-3:10: custom stop\n", 0) == 0);
    CHECK(outcome.result.panic->message == "custom stop");
}

TEST_CASE("AZ-P0007 invalid string slice bounds") {
    const auto slice = [](std::string value, std::int64_t start, std::int64_t end) {
        return run_main({text(std::move(value)), i64(start), i64(end),
                         builtin(Builtin::string_slice, kSite), builtin(Builtin::print),
                         ir::make(Op::pop)});
    };
    SUBCASE("end past length") { check_main_panic(slice("abc", 0, 4), "AZ-P0007"); }
    SUBCASE("start after end") { check_main_panic(slice("abc", 2, 1), "AZ-P0007"); }
    SUBCASE("negative start") { check_main_panic(slice("abc", -1, 1), "AZ-P0007"); }
    SUBCASE("inside a UTF-8 sequence") { check_main_panic(slice("h\xC3\xA9llo", 0, 2), "AZ-P0007"); }
    SUBCASE("valid bounds") {
        const Outcome outcome = slice("h\xC3\xA9llo", 0, 3);
        CHECK(outcome.result.exit_code == 0);
        CHECK(outcome.out == "h\xC3\xA9\n");
    }
}

TEST_CASE("AZ-P0008 shift amount of 64 or more") {
    SUBCASE("<<") { check_main_panic(binary(u64(1), u64(64), Op::shl, Num::uint64), "AZ-P0008"); }
    SUBCASE(">>") { check_main_panic(binary(u64(1), u64(1000), Op::shr, Num::uint64), "AZ-P0008"); }
    SUBCASE("63 is allowed") {
        CHECK(show({u64(1), u64(63), op(Op::shl, Num::uint64)}) == "9223372036854775808");
        CHECK(show({u64(kMaxU64), u64(63), op(Op::shr, Num::uint64)}) == "1");
    }
}

TEST_CASE("AZ-P0009 call depth limit exceeded at 10,000 frames") {
    const ir::Function dive =
        function("dive", 0, {}, {ir::make_operand(Op::call, 1, span_at(8, 1, 6)), ir::make(Op::ret)});
    const ir::Function entry =
        main_function({ir::make_operand(Op::call, 1, kSite), ir::make(Op::pop)});
    const Outcome outcome = run(module_of({entry, dive}));
    check_panic(outcome, "AZ-P0009", "calc.azr:8:1-8:7");
    std::size_t frames = 0;
    for (std::size_t at = outcome.err.find("\n  at "); at != std::string::npos;
         at = outcome.err.find("\n  at ", at + 1)) {
        ++frames;
    }
    CHECK(frames == 10000);
    CHECK(outcome.err.find("  at main calc.azr:3:5\n") != std::string::npos);
}

TEST_CASE("AZ-P0010 step limit exceeded: while true stops after step_limit instructions") {
    // while true {}: 0 push true, 1 jump_if_false 3, 2 jump 0; then return ExitCode.Success.
    const ir::Module spin = module_of({main_function(
        {ir::push_bool(true), ir::make_operand(Op::jump_if_false, 3, kSite),
         ir::make_operand(Op::jump, 0, kSite)})});
    azri::RunHooks hooks;
    hooks.step_limit = 1000;
    const Outcome outcome = run(spin, {}, hooks);
    // Instruction 1001 would be the jump_if_false at kSite (1000 % 3 == 1).
    check_main_panic(outcome, "AZ-P0010");
    CHECK(outcome.err.find(": step limit exceeded\n") != std::string::npos);
}

TEST_CASE("step_limit counts executed instructions; 0 is unlimited") {
    // 0 push false, 1 jump_if_false 2, 2 ExitCode.Success, 3 ret: four instructions.
    const ir::Module straight = module_of(
        {main_function({ir::push_bool(false), ir::make_operand(Op::jump_if_false, 2)})});
    azri::RunHooks hooks;
    hooks.step_limit = 4;
    CHECK(run(straight, {}, hooks).result.exit_code == 0);
    hooks.step_limit = 3;
    const Outcome stopped = run(straight, {}, hooks);
    CHECK(stopped.result.exit_code == 4);
    REQUIRE(stopped.result.panic.has_value());
    CHECK(stopped.result.panic->code == "AZ-P0010");

    // let mut i = 0; while i <= 50000 { i = i + 1 }: about 450,000 instructions.
    const ir::Module bounded = module_of({main_function(
        {i64(0), slot(Op::bind_local, 0), slot(Op::load_local, 0), i64(50000), op(Op::le),
         ir::make_operand(Op::jump_if_false, 11), slot(Op::load_local, 0), i64(1), op(Op::add),
         slot(Op::store_local, 0), ir::make_operand(Op::jump, 2)},
        {{"i", kInt64}})});
    hooks.step_limit = 0;
    const Outcome finished = run(bounded, {}, hooks);
    CHECK(finished.result.exit_code == 0);
    CHECK_FALSE(finished.result.panic.has_value());
    hooks.step_limit = 1000;
    const Outcome limited = run(bounded, {}, hooks);
    REQUIRE(limited.result.panic.has_value());
    CHECK(limited.result.panic->code == "AZ-P0010");
}

TEST_CASE("checked operations return None exactly where the operator panics") {
    const auto is_none = [](ir::Instruction a, ir::Instruction b, Builtin which) {
        return show({std::move(a), std::move(b), builtin(which), builtin(Builtin::is_none)});
    };
    CHECK(is_none(i64(kMax64), i64(1), Builtin::checked_add) == "true");
    CHECK(is_none(u64(0), u64(1), Builtin::checked_sub) == "true");
    CHECK(is_none(i32(46341), i32(46341), Builtin::checked_mul) == "true");
    CHECK(is_none(i64(1), i64(0), Builtin::checked_div) == "true");
    CHECK(is_none(i64(kMin64), i64(-1), Builtin::checked_div) == "true");
    CHECK(is_none(i64(kMin64), i64(-1), Builtin::checked_rem) == "true");
    CHECK(is_none(i64(7), i64(0), Builtin::checked_rem) == "true");
    CHECK(is_none(i64(40), i64(2), Builtin::checked_add) == "false");
    CHECK(show({i64(5), i64(7), builtin(Builtin::checked_sub), ir::make(Op::unwrap_payload)}) == "-2");
    CHECK(show({i32(-7), i32(2), builtin(Builtin::checked_rem), ir::make(Op::unwrap_payload)}) == "-1");
    CHECK(show({i32(kMin32), builtin(Builtin::checked_neg), builtin(Builtin::is_none)}) == "true");
    CHECK(show({u64(0), builtin(Builtin::checked_neg), ir::make(Op::unwrap_payload)}) == "0");
    CHECK(show({u64(1), builtin(Builtin::checked_neg), builtin(Builtin::is_none)}) == "true");
}

TEST_CASE("wrapping operations compute modulo 2^bits") {
    CHECK(show({i64(kMax64), i64(1), builtin(Builtin::wrapping_add)}) == "-9223372036854775808");
    CHECK(show({i32(65536), i32(65536), builtin(Builtin::wrapping_mul)}) == "0");
    CHECK(show({i32(kMax32), i32(2), builtin(Builtin::wrapping_mul)}) == "-2");
    CHECK(show({i32(kMin32), i32(1), builtin(Builtin::wrapping_sub)}) == "2147483647");
    CHECK(show({u64(0), u64(1), builtin(Builtin::wrapping_sub)}) == "18446744073709551615");
    CHECK(show({u64(1), builtin(Builtin::wrapping_neg)}) == "18446744073709551615");
    CHECK(show({i64(kMin64), builtin(Builtin::wrapping_neg)}) == "-9223372036854775808");
}

TEST_CASE("plain operators: truncating division, dividend-signed remainder, bitwise UInt64") {
    CHECK(show({i64(-7), i64(2), op(Op::div)}) == "-3");
    CHECK(show({i64(-7), i64(2), op(Op::rem)}) == "-1");
    CHECK(show({i64(7), i64(-2), op(Op::rem)}) == "1");
    CHECK(show({i32(-46341), i32(46340), op(Op::mul, Num::int32)}) == "-2147441940");
    CHECK(show({u64(0), op(Op::bit_not, Num::uint64)}) == "18446744073709551615");
    CHECK(show({u64(12), u64(10), op(Op::bit_xor, Num::uint64)}) == "6");
    CHECK(show({f64(1.0), f64(0.0), op(Op::div, Num::float64)}) == "inf");
    CHECK(show({f64(0.0), f64(0.0), op(Op::div, Num::float64)}) == "nan");
    CHECK(show({f64(0.0), op(Op::neg, Num::float64)}) == "-0");
}

TEST_CASE("Float64.to_string matches std::to_chars, with nan and inf") {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    const std::vector<std::pair<double, std::string>> cases{
        {1.0, "1"},          {0.1, "0.1"},          {1.0e20, "1e+20"},
        {-0.0, "-0"},        {1.5, "1.5"},          {123456789.0, "123456789"},
        {1.0e-7, "1e-07"},   {-2.5e-300, "-2.5e-300"}, {inf, "inf"},
        {-inf, "-inf"},      {nan, "nan"},          {std::copysign(nan, -1.0), "nan"},
    };
    for (const std::pair<double, std::string>& item : cases) {
        const std::string& expected = item.second;
        CAPTURE(expected);
        CHECK(show({f64(item.first)}) == expected);
        CHECK(azri::vm_detail::float_to_string(item.first) == expected);
    }
}

TEST_CASE("integer and Bool to_string") {
    CHECK(show({i64(-5)}) == "-5");
    CHECK(show({i32(kMin32)}) == "-2147483648");
    CHECK(show({u64(kMaxU64)}) == "18446744073709551615");
    CHECK(show({ir::push_bool(true)}) == "true");
    CHECK(show({ir::push_bool(false)}) == "false");
}

TEST_CASE("String operations and parsing") {
    const auto parse = [](std::string value, Builtin which, Num num) {
        return show({text(std::move(value)), ir::make_builtin(which, num), builtin(Builtin::is_some)});
    };
    CHECK(show({text("h\xC3\xA9llo"), builtin(Builtin::string_length)}) == "6");
    CHECK(show({text("abc"), i64(1), builtin(Builtin::string_byte_at)}) == "98");
    CHECK(show({text("\xC3\xA9"), i64(0), builtin(Builtin::string_byte_at)}) == "195");
    CHECK(show({text("-123"), ir::make_builtin(Builtin::string_to_int, Num::int64),
                ir::make(Op::unwrap_payload)}) == "-123");
    CHECK(parse("12a", Builtin::string_to_int, Num::int64) == "false");
    CHECK(parse("", Builtin::string_to_int, Num::int64) == "false");
    CHECK(parse("+1", Builtin::string_to_int, Num::int64) == "false");
    CHECK(parse("-1", Builtin::string_to_int, Num::uint64) == "false");
    CHECK(parse("2147483648", Builtin::string_to_int, Num::int32) == "false");
    CHECK(parse("18446744073709551615", Builtin::string_to_int, Num::uint64) == "true");
    CHECK(show({text("1.5e3"), builtin(Builtin::string_to_float64), ir::make(Op::unwrap_payload)}) ==
          "1500");
    CHECK(parse("1.", Builtin::string_to_float64, Num::float64) == "false");
    CHECK(parse(".5", Builtin::string_to_float64, Num::float64) == "false");
    CHECK(parse("-0.25E-2", Builtin::string_to_float64, Num::float64) == "true");
    const Outcome concat = run_main({text("ab"), text("cd"), builtin(Builtin::string_concat),
                                     builtin(Builtin::print), ir::make(Op::pop)});
    CHECK(concat.out == "abcd\n");
}

TEST_CASE("numeric conversions") {
    const auto checked = [](ir::Instruction value, Num target) {
        return show({std::move(value), ir::make_builtin(Builtin::checked_from, target),
                     builtin(Builtin::is_none)});
    };
    CHECK(checked(i64(3000000000), Num::int32) == "true");
    CHECK(checked(i64(-1), Num::uint64) == "true");
    CHECK(checked(u64(kMaxU64), Num::int64) == "true");
    CHECK(checked(f64(std::numeric_limits<double>::quiet_NaN()), Num::int64) == "true");
    CHECK(checked(f64(9.3e18), Num::int64) == "true");
    CHECK(checked(f64(-0.5), Num::uint64) == "false");
    CHECK(show({f64(-2.9), ir::make_builtin(Builtin::checked_from, Num::int64),
                ir::make(Op::unwrap_payload)}) == "-2");
    CHECK(show({i32(-7), builtin(Builtin::int64_from_int32)}) == "-7");
    CHECK(show({i32(3), builtin(Builtin::float64_from_int32)}) == "3");
    CHECK(show({i64(9007199254740993), builtin(Builtin::round_from)}) == "9007199254740992");
}

TEST_CASE("vector push, pop and length") {
    const std::vector<ir::Local> locals{{"values", ir::make_type(ir::TypeKind::vector, {kInt64})}};
    std::vector<ir::Instruction> code{builtin(Builtin::vector_empty), slot(Op::bind_local, 0)};
    for (const std::int64_t value : {10, 20, 30}) {
        for (const ir::Instruction& in : {slot(Op::addr_local, 0), i64(value),
                                          builtin(Builtin::vector_push), ir::make(Op::pop)}) {
            code.push_back(in);
        }
    }
    std::vector<ir::Instruction> popped = code;
    popped.push_back(slot(Op::addr_local, 0));
    popped.push_back(builtin(Builtin::vector_pop));
    popped.push_back(ir::make(Op::unwrap_payload));
    CHECK(show(popped, locals) == "30");
    code.push_back(slot(Op::addr_local, 0));
    code.push_back(builtin(Builtin::vector_length));
    CHECK(show(code, locals) == "3");
}

TEST_CASE("equality is deep and ordering is defined on numbers and bytes") {
    const auto compare = [](ir::Instruction a, ir::Instruction b, Op code) {
        return show({std::move(a), std::move(b), op(code)});
    };
    CHECK(show({i64(1), ir::make_variant(ir::kSomeTag, true), i64(1),
                ir::make_variant(ir::kSomeTag, true), op(Op::eq)}) == "true");
    CHECK(show({i64(1), ir::make_variant(ir::kOkTag, true), i64(1),
                ir::make_variant(ir::kErrorTag, true), op(Op::eq)}) == "false");
    const double nan = std::numeric_limits<double>::quiet_NaN();
    CHECK(compare(f64(nan), f64(nan), Op::eq) == "false");
    CHECK(compare(f64(nan), f64(1.0), Op::le) == "false");
    CHECK(compare(f64(nan), f64(1.0), Op::ge) == "false");
    CHECK(compare(text("z"), text("\xC3\xA9"), Op::lt) == "true");
    CHECK(compare(text("ab"), text("ab"), Op::ge) == "true");
    CHECK(compare(u64(kMaxU64), u64(1), Op::gt) == "true");
}

TEST_CASE("equality compares the values behind distinct boxes and addresses") {
    const ir::Instruction box = ir::make(Op::make_box);
    CHECK(show({i64(7), box, i64(7), box, op(Op::eq)}) == "true");
    CHECK(show({i64(7), box, i64(8), box, op(Op::eq)}) == "false");
    CHECK(show({i64(7), box, i64(8), box, op(Op::ne)}) == "true");
    const std::vector<ir::Local> locals{{"a", kInt64}, {"b", kInt64}};
    const auto places = [&locals](std::int64_t a, std::int64_t b) {
        return show({i64(a), slot(Op::bind_local, 0), i64(b), slot(Op::bind_local, 1),
                     slot(Op::addr_local, 0), slot(Op::addr_local, 1), op(Op::eq)},
                    locals);
    };
    CHECK(places(3, 3) == "true");
    CHECK(places(3, 4) == "false");
}

TEST_CASE("checked and wrapping operations read an address receiver") {
    const std::vector<ir::Local> locals{{"a", kInt64}, {"b", kInt64}};
    const auto with = [&locals](std::vector<ir::Instruction> tail) {
        std::vector<ir::Instruction> code{i64(kMax64), slot(Op::bind_local, 0), i64(1),
                                          slot(Op::bind_local, 1)};
        code.insert(code.end(), tail.begin(), tail.end());
        return show(std::move(code), locals);
    };
    const ir::Instruction a = slot(Op::addr_local, 0);
    const ir::Instruction b = slot(Op::addr_local, 1);
    const ir::Instruction payload = ir::make(Op::unwrap_payload);
    CHECK(with({a, b, builtin(Builtin::checked_add), builtin(Builtin::is_none)}) == "true");
    CHECK(with({a, i64(1), builtin(Builtin::checked_sub), payload}) == "9223372036854775806");
    CHECK(with({a, b, builtin(Builtin::wrapping_add)}) == "-9223372036854775808");
    CHECK(with({b, a, builtin(Builtin::wrapping_sub)}) == "-9223372036854775806");
    CHECK(with({a, builtin(Builtin::checked_neg), payload}) == "-9223372036854775807");
    CHECK(with({b, builtin(Builtin::wrapping_neg)}) == "-1");
}

TEST_CASE("ok_or reads an address receiver") {
    const ir::Type option = ir::make_type(ir::TypeKind::option, {kInt64});
    const std::vector<ir::Local> locals{{"some", option}, {"none", option}};
    const auto with = [&locals](std::vector<ir::Instruction> tail) {
        std::vector<ir::Instruction> code{i64(5), ir::make_variant(ir::kSomeTag, true),
                                          slot(Op::bind_local, 0),
                                          ir::make_variant(ir::kNoneTag, false),
                                          slot(Op::bind_local, 1)};
        code.insert(code.end(), tail.begin(), tail.end());
        return show(std::move(code), locals);
    };
    const ir::Instruction some = slot(Op::addr_local, 0);
    const ir::Instruction none = slot(Op::addr_local, 1);
    const ir::Instruction ok_or = builtin(Builtin::ok_or);
    CHECK(with({some, i64(9), ok_or, builtin(Builtin::is_ok)}) == "true");
    CHECK(with({some, i64(9), ok_or, ir::make(Op::unwrap_payload)}) == "5");
    CHECK(with({none, i64(9), ok_or, builtin(Builtin::is_error)}) == "true");
    CHECK(with({none, i64(9), ok_or, ir::make(Op::unwrap_payload)}) == "9");
    // The receiver is only read: the local still holds Some(5) afterwards.
    CHECK(with({some, i64(9), ok_or, ir::make(Op::pop), some, builtin(Builtin::is_some)}) ==
          "true");
}

TEST_CASE("destruction runs in reverse declaration order and skips moved locals") {
    std::vector<std::string> trace;
    azri::RunHooks hooks;
    hooks.on_destroy = [&trace](const azri::DestroyEvent& event) {
        trace.push_back(std::string(event.function) + "." + std::string(event.local));
    };
    // fn make(p: String) -> Int64 ensures: true { let q: String = "q"; return 1 }
    const ir::Function make = function(
        "make", 1, {{"p", kString}, {"q", kString}, {"result", kInt64}},
        {text("q"), slot(Op::bind_local, 1), i64(1), slot(Op::bind_local, 2),
         ir::push_bool(true), ir::make(Op::ensure), slot(Op::move_local, 2), ir::make(Op::ret)});
    const ir::Function entry = main_function(
        {ir::make(Op::scope_begin), text("a"), slot(Op::bind_local, 0), text("b"),
         slot(Op::bind_local, 1), ir::make(Op::scope_begin), text("c"), slot(Op::bind_local, 2),
         ir::make(Op::scope_end), text("a2"), slot(Op::store_local, 0), slot(Op::move_local, 1),
         ir::make_operand(Op::call, 1), slot(Op::bind_local, 3), ir::make(Op::scope_end)},
        {{"a", kString}, {"b", kString}, {"c", kString}, {"n", kInt64}});
    const Outcome outcome = run(module_of({entry, make}), {}, hooks);
    CHECK(outcome.result.exit_code == 0);
    // Inner block; assignment replaces `a`; return destroys q, p after ensures
    // (`result` was moved out); outer block destroys n and a, skipping moved b.
    CHECK(trace == std::vector<std::string>{"main.c", "main.a", "make.q", "make.p", "main.n",
                                            "main.a"});
}

TEST_CASE("match dispatch, payload binding, enum name and a while loop") {
    // match v { Shape.Circle(r) => r, Shape.Empty => -1 }, then to_string.
    const auto describe = [](ir::Instruction variant, std::vector<ir::Instruction> prefix) {
        std::vector<ir::Instruction> code = std::move(prefix);
        const auto base = static_cast<std::uint32_t>(code.size());
        for (ir::Instruction in : {std::move(variant), ir::make_branch({base + 2, base + 4}),
                                   ir::make(Op::unwrap_payload), ir::make_operand(Op::jump, base + 6),
                                   ir::make(Op::pop), i64(-1)}) {
            code.push_back(std::move(in));
        }
        return show(code);
    };
    const ir::Instruction circle = ir::make_variant(0, true);
    CHECK(describe(circle, {i64(7)}) == "7");
    CHECK(describe(ir::make_variant(1, false), {}) == "-1");
    ir::Module named = module_of({main_function({i64(7), ir::make_variant(0, true),
                                                 ir::make_operand(Op::call_builtin, 0),
                                                 builtin(Builtin::print), ir::make(Op::pop)})});
    named.functions[0].code[2].builtin = Builtin::enum_name;
    named.enums.push_back(ir::EnumDecl{"Shape", {"Circle", "Empty"}, {kInt64, std::nullopt}});
    CHECK(run(named).out == "Circle\n");
    // let mut sum = 0; let mut i = 1; while i <= 4 { sum = sum + i; i = i + 1 }
    CHECK(show({i64(0), slot(Op::bind_local, 0), i64(1), slot(Op::bind_local, 1),
                slot(Op::load_local, 1), i64(4), op(Op::le), ir::make_operand(Op::jump_if_false, 17),
                slot(Op::load_local, 0), slot(Op::load_local, 1), op(Op::add),
                slot(Op::store_local, 0), slot(Op::load_local, 1), i64(1), op(Op::add),
                slot(Op::store_local, 1), ir::make_operand(Op::jump, 4), slot(Op::load_local, 0)},
               {{"sum", kInt64}, {"i", kInt64}}) == "10");
}

TEST_CASE("&& and || short-circuit") {
    const auto logic = [](bool first, Op code) {
        return show({ir::push_bool(first), ir::make_operand(code, 4), text("evaluated"),
                     builtin(Builtin::panic)});
    };
    CHECK(logic(false, Op::and_then) == "false");
    CHECK(logic(true, Op::or_else) == "true");
    CHECK(show({ir::push_bool(true), ir::make_operand(Op::and_then, 3), ir::push_bool(false)}) ==
          "false");
}

TEST_CASE("run_test_case reports pass, the failing expect and a panic") {
    const ir::Function passes = function(
        "case_passes", 0, {}, {ir::push_bool(true), ir::make(Op::expect), ir::make(Op::push_unit),
                               ir::make(Op::ret)});
    const ir::Function fails = function(
        "case_fails", 0, {},
        {ir::push_bool(false), ir::make(Op::expect, span_at(7, 9, 2)), text("not reached"),
         builtin(Builtin::print), ir::make(Op::pop), ir::make(Op::push_unit), ir::make(Op::ret)});
    const ir::Function panics =
        function("case_panics", 0, {},
                 {i64(1), i64(0), op(Op::div, Num::int64, kSite), ir::make(Op::ret)});
    ir::Module module = module_of({main_function({}), passes, fails, panics});
    module.tests = {{"calculate", "passes", 1}, {"calculate", "fails", 2}, {"calculate", "panics", 3}};
    std::ostringstream out;
    std::ostringstream err;
    const azri::TestCaseResult passed = azri::run_test_case(module, 0, out, err);
    CHECK(passed.status == azri::TestStatus::passed);
    const azri::TestCaseResult failed = azri::run_test_case(module, 1, out, err);
    CHECK(failed.status == azri::TestStatus::failed);
    REQUIRE(failed.failure.has_value());
    CHECK(failed.failure->start == span_at(7, 9, 2).start);
    CHECK(out.str().empty());  // the case stops at its first failed expect
    const azri::TestCaseResult panicked = azri::run_test_case(module, 2, out, err);
    CHECK(panicked.status == azri::TestStatus::panicked);
    REQUIRE(panicked.panic.has_value());
    CHECK(panicked.panic->code == "AZ-P0002");
    CHECK(err.str().rfind("panic[AZ-P0002]: calc.azr:3:5-3:10: division by zero\n", 0) == 0);
    CHECK_THROWS_AS(azri::run_test_case(module, 3, out, err), std::out_of_range);
}

TEST_CASE("a malformed module is rejected before anything runs") {
    ir::Module module = module_of({main_function({ir::make_operand(Op::jump, 99)})});
    CHECK(ir::verify(module).has_value());
    CHECK_THROWS_AS(run(module), std::invalid_argument);
    module.entry.reset();
    module.functions[0].code[0] = ir::make(Op::push_unit);
    CHECK_THROWS_AS(run(module), std::invalid_argument);
}

namespace {

namespace vm = azri::vm_detail;

vm::Value number(std::int64_t value) {
    return vm::make_signed(Num::int64, value);
}

void set_entry(vm::Value& dictionary, std::string key, std::int64_t value) {  // d[key] = value
    std::vector<vm::Value> stack{vm::make_address(&dictionary), vm::make_string(std::move(key)),
                                 number(value)};
    vm::collection_builtin(builtin(Builtin::dictionary_set), stack);
}

}  // namespace

TEST_CASE("a Value is 16 bytes; a String copy is independent and a move leaves unit") {
    CHECK(sizeof(vm::Value) == 16);
    const vm::Value original = vm::make_string("abc");
    vm::Value copy = original;
    copy.text_mut() += "d";
    CHECK(original.text() == "abc");
    vm::Value moved = std::move(copy);
    CHECK(copy.kind() == vm::Value::Kind::unit);  // NOLINT(bugprone-use-after-move)
    CHECK(moved.text() == "abcd");
}

TEST_CASE("mutating a copy of a List, struct, enum payload or List of structs keeps the original") {
    const vm::Value list = vm::make_vector({number(1), number(2)});
    vm::Value list_copy = list;
    list_copy.items_mut()[0] = number(10);
    list_copy.items_mut().push_back(number(3));
    CHECK((list.items().size() == 2 && list.items()[0].integer() == 1));
    const vm::Value point = vm::make_aggregate(0, {number(1), vm::make_string("x")});
    vm::Value point_copy = point;
    point_copy.items_mut()[1].text_mut() = "y";
    CHECK(point.items()[1].text() == "x");
    const vm::Value circle = vm::make_aggregate(3, {vm::make_vector({number(5)})});
    vm::Value circle_copy = circle;
    circle_copy.items_mut()[0].items_mut()[0] = number(6);
    CHECK(circle.items()[0].items()[0].integer() == 5);
    CHECK(circle_copy.tag() == 3U);
    const vm::Value rows = vm::make_vector({point, vm::make_aggregate(0, {number(2)})});
    vm::Value rows_copy = rows;
    rows_copy.items_mut()[0].items_mut()[1].text_mut() += "z";
    rows_copy.items_mut()[1].items_mut()[0] = number(20);
    CHECK(rows.items()[0].items()[1].text() == "x");
    CHECK(rows.items()[1].items()[0].integer() == 2);
    CHECK_FALSE(vm::values_equal(rows, rows_copy));
}

TEST_CASE("mutating a copy of a Dictionary keeps the original and its index") {
    vm::Value original = vm::make_dictionary();
    set_entry(original, "a", 1);
    vm::Value copy = original;
    set_entry(copy, "a", 2);
    set_entry(copy, "b", 3);
    const vm::Value& read = original;
    CHECK(vm::dictionary_entry(read, vm::make_string("a"), {}).integer() == 1);
    CHECK_THROWS_AS(vm::dictionary_entry(read, vm::make_string("b"), {}), vm::Panic);
    CHECK((original.dictionary().live == 1U && copy.dictionary().live == 2U));
    CHECK(vm::dictionary_entry(std::as_const(copy), vm::make_string("a"), {}).integer() == 2);
}

TEST_CASE("a copy of a Shared box shares its referent") {
    const vm::Value shared = vm::make_box(number(7));
    std::vector<vm::Value> stack{shared};
    vm::run_builtin(builtin(Builtin::shared_clone), stack, ir::Module{});
    REQUIRE(stack.size() == 1);
    CHECK(stack.back().boxed().integer() == 7);
    stack.back().boxed_mut() = number(9);
    CHECK(shared.boxed().integer() == 9);
    CHECK(vm::values_equal(shared, stack.back()));
}
