#include <cstddef>
#include <cstdint>
#include <numeric>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <doctest.h>

#include "azri/ir.hpp"
#include "azri/json.hpp"
#include "azri/vm.hpp"
#include "azri/vm_flow.hpp"

// VM-2: the instruction-flow counter (VmFlow, RunHooks::flow).
namespace {

namespace ir = azri::ir;
using ir::Builtin;
using ir::Num;
using ir::Op;

const ir::Type kInt64 = ir::make_type(ir::TypeKind::int64);
const ir::Type kUnit = ir::make_type(ir::TypeKind::unit);
constexpr azri::Span kSite{4, 9};

std::string source_text() {
    std::string text;
    for (int line = 0; line < 20; ++line) {
        text += "abcdefghij\n";
    }
    return text;
}

ir::Instruction at(Op code, std::uint32_t operand) {
    return ir::make_operand(code, operand);
}

ir::Instruction arith(Op code) {
    return ir::make_num(code, Num::int64);
}

ir::Function make_function(std::string name, std::uint32_t params, std::vector<ir::Local> locals,
                           ir::Type result, std::vector<ir::Instruction> code) {
    ir::Function out;
    out.name = std::move(name);
    out.param_count = params;
    out.locals = std::move(locals);
    out.result = std::move(result);
    out.code = std::move(code);
    return out;
}

// `entry main`: runs `body`, then returns ExitCode.Success (two more instructions).
ir::Function main_function(std::vector<ir::Instruction> body, std::vector<ir::Local> locals = {}) {
    body.push_back(ir::make_variant(ir::kExitSuccessTag, false));
    body.push_back(ir::make(Op::ret));
    return make_function("main", 0, std::move(locals), ir::make_type(ir::TypeKind::exit_code),
                         std::move(body));
}

ir::Module module_of(std::vector<ir::Function> functions) {
    ir::Module module;
    module.path = "flow.azr";
    module.text = source_text();
    module.functions = std::move(functions);
    module.entry = 0;
    return module;
}

// i = 0; while i < 3 { i = inc(i) }, with `inc(x) = x + 1`. Executed in order:
//   main  push_int bind_local load_local push_int lt jump_if_false load_local call   (8)
//   inc   load_local push_int add ret                                                (4)
//   main  store_local jump load_local push_int lt jump_if_false load_local call      (8)
//   inc   ...                                                                        (4)
//   main  store_local jump load_local push_int lt jump_if_false load_local call      (8)
//   inc   ...                                                                        (4)
//   main  store_local jump load_local push_int lt jump_if_false make_variant ret     (8)
// 44 instructions in 7 runs of one frame (main 4 times, inc 3 times); every call and
// every ret ends a run.
ir::Module loop_module() {
    ir::Function main = main_function(
        {ir::push_int(Num::int64, 0), at(Op::bind_local, 0), at(Op::load_local, 0),
         ir::push_int(Num::int64, 3), arith(Op::lt), at(Op::jump_if_false, 10),
         at(Op::load_local, 0), at(Op::call, 1), at(Op::store_local, 0), at(Op::jump, 2)},
        {ir::Local{"i", kInt64}});
    ir::Function inc = make_function(
        "inc", 1, {ir::Local{"x", kInt64}}, kInt64,
        {at(Op::load_local, 0), ir::push_int(Num::int64, 1), arith(Op::add), ir::make(Op::ret)});
    return module_of({std::move(main), std::move(inc)});
}

constexpr std::uint64_t kLoopSteps = 44;
constexpr std::uint64_t kLoopRuns = 7;

// print("hello"), then 1 / 0 at kSite: a panic after one built-in.
ir::Module panic_module() {
    return module_of({main_function(
        {ir::push_string("hello"), ir::make_builtin(Builtin::print), ir::make(Op::pop),
         ir::push_int(Num::int64, 1), ir::push_int(Num::int64, 0),
         ir::make_num(Op::div, Num::int64, kSite), ir::make(Op::pop)})});
}

// exit(3): `exit(code: 3)` ends the run inside the built-in.
ir::Module exit_module() {
    return module_of(
        {main_function({ir::push_int(Num::int32, 3), ir::make_builtin(Builtin::exit, kSite)})});
}

ir::Module print_module() {
    return module_of({main_function({ir::push_string("hello"), ir::make_builtin(Builtin::print),
                                     ir::make(Op::pop)})});
}

struct Outcome {
    azri::RunResult result;
    std::string out;
    std::string err;
};

Outcome run(const ir::Module& module, azri::VmFlow* flow, std::uint64_t step_limit = 0) {
    azri::RunHooks hooks;
    hooks.flow = flow;
    hooks.step_limit = step_limit;
    std::ostringstream out;
    std::ostringstream err;
    azri::RunResult result = azri::run_module(module, std::span<const std::string_view>{}, out, err,
                                              hooks);
    return Outcome{std::move(result), out.str(), err.str()};
}

std::size_t index_of(Op code) {
    return static_cast<std::size_t>(code);
}

std::uint64_t total(const std::vector<std::uint64_t>& counts) {
    return std::accumulate(counts.begin(), counts.end(), std::uint64_t{0});
}

std::uint64_t pair_count(const azri::VmFlow& flow, Op a, Op b) {
    return flow.pairs[index_of(a) * ir::kOpCount + index_of(b)];
}

std::uint64_t triple_count(const azri::VmFlow& flow, Op a, Op b, Op c) {
    return flow.triples[(index_of(a) * ir::kOpCount + index_of(b)) * ir::kOpCount + index_of(c)];
}

bool crosses_boundary(Op code) {
    return code == Op::call || code == Op::ret;
}

// The same output, error text, exit code and panic as another run.
void check_same(const Outcome& with_flow, const Outcome& without) {
    CHECK(with_flow.result.exit_code == without.result.exit_code);
    CHECK(with_flow.out == without.out);
    CHECK(with_flow.err == without.err);
    REQUIRE(with_flow.result.panic.has_value() == without.result.panic.has_value());
    if (without.result.panic) {
        CHECK(with_flow.result.panic->code == without.result.panic->code);
    }
}

std::string cell(const azri::Json& row, std::size_t index) {
    return std::string(row.items().at(index).as_string().value_or("<not a string>"));
}

std::int64_t last_number(const azri::Json& row) {
    return row.items().back().as_int64().value_or(-1);
}

}  // namespace

TEST_CASE("every opcode and built-in has a unique name") {
    std::set<std::string_view> seen;
    for (std::size_t index = 0; index < ir::kOpCount; ++index) {
        const std::string_view name = azri::op_name(static_cast<Op>(index));
        CHECK(!name.empty());
        CHECK(seen.insert(name).second);
    }
    CHECK(azri::op_name(Op::call_builtin) == "call_builtin");
    CHECK(azri::op_name(Op::expect) == "expect");
    CHECK(azri::op_name(static_cast<Op>(ir::kOpCount)).empty());
    seen.clear();
    for (std::size_t index = 0; index < ir::kBuiltinCount; ++index) {
        const std::string_view name = azri::builtin_name(static_cast<Builtin>(index));
        CHECK(!name.empty());
        CHECK(seen.insert(name).second);
    }
    CHECK(azri::builtin_name(Builtin::to_string) == "to_string");
    CHECK(azri::builtin_name(Builtin::read_stdin) == "read_stdin");
    CHECK(azri::builtin_name(static_cast<Builtin>(ir::kBuiltinCount)).empty());
}

TEST_CASE("per-op counts sum to steps, which is what step_limit counts") {
    azri::VmFlow flow;
    const Outcome outcome = run(loop_module(), &flow);
    CHECK(outcome.result.exit_code == 0);
    CHECK(flow.steps == kLoopSteps);
    CHECK(total(flow.ops) == flow.steps);
    CHECK(flow.ops[index_of(Op::push_int)] == 8);
    CHECK(flow.ops[index_of(Op::load_local)] == 10);
    CHECK(flow.ops[index_of(Op::call)] == 3);
    CHECK(flow.ops[index_of(Op::ret)] == 4);
    CHECK(flow.ops[index_of(Op::lt)] == 4);
    CHECK(flow.ops[index_of(Op::store_local)] == 3);
    CHECK(total(flow.builtins) == flow.ops[index_of(Op::call_builtin)]);

    azri::VmFlow exact;
    CHECK(run(loop_module(), &exact, kLoopSteps).result.exit_code == 0);
    CHECK(exact.steps == kLoopSteps);
    azri::VmFlow short_flow;
    const Outcome limited = run(loop_module(), &short_flow, kLoopSteps - 1);
    CHECK(limited.result.exit_code == 4);
    REQUIRE(limited.result.panic.has_value());
    CHECK(limited.result.panic->code == "AZ-P0010");
    CHECK(short_flow.steps == kLoopSteps - 1);
    check_same(limited, run(loop_module(), nullptr, kLoopSteps - 1));
}

TEST_CASE("call_builtin is also counted per built-in") {
    azri::VmFlow flow;
    const Outcome outcome = run(print_module(), &flow);
    CHECK(outcome.out == "hello\n");
    CHECK(flow.ops[index_of(Op::call_builtin)] == 1);
    CHECK(flow.builtins[static_cast<std::size_t>(Builtin::print)] == 1);
    CHECK(total(flow.builtins) == 1);
    CHECK(pair_count(flow, Op::push_string, Op::call_builtin) == 1);
    CHECK(triple_count(flow, Op::push_string, Op::call_builtin, Op::pop) == 1);
}

TEST_CASE("pairs and triples match a hand count and never cross a call or ret") {
    azri::VmFlow flow;
    run(loop_module(), &flow);
    // 7 runs of one frame: a run of n instructions has n - 1 pairs and n - 2 triples.
    CHECK(total(flow.pairs) == kLoopSteps - kLoopRuns);
    CHECK(total(flow.triples) == kLoopSteps - 2 * kLoopRuns);
    CHECK(pair_count(flow, Op::load_local, Op::push_int) == 7);
    CHECK(pair_count(flow, Op::push_int, Op::lt) == 4);
    CHECK(pair_count(flow, Op::lt, Op::jump_if_false) == 4);
    CHECK(pair_count(flow, Op::jump_if_false, Op::load_local) == 3);
    CHECK(pair_count(flow, Op::load_local, Op::call) == 3);  // `x, call` pairs ...
    CHECK(pair_count(flow, Op::add, Op::ret) == 3);          // ... and so does `y, ret`
    CHECK(pair_count(flow, Op::store_local, Op::jump) == 3);
    CHECK(pair_count(flow, Op::jump, Op::load_local) == 3);
    CHECK(pair_count(flow, Op::push_int, Op::bind_local) == 1);
    CHECK(pair_count(flow, Op::jump_if_false, Op::make_variant) == 1);
    CHECK(pair_count(flow, Op::make_variant, Op::ret) == 1);
    // The callee's first instruction and the caller's next one start a sequence.
    CHECK(pair_count(flow, Op::call, Op::load_local) == 0);
    CHECK(pair_count(flow, Op::ret, Op::store_local) == 0);
    CHECK(triple_count(flow, Op::load_local, Op::push_int, Op::lt) == 4);
    CHECK(triple_count(flow, Op::push_int, Op::lt, Op::jump_if_false) == 4);
    CHECK(triple_count(flow, Op::lt, Op::jump_if_false, Op::load_local) == 3);
    CHECK(triple_count(flow, Op::jump_if_false, Op::load_local, Op::call) == 3);
    CHECK(triple_count(flow, Op::load_local, Op::push_int, Op::add) == 3);
    CHECK(triple_count(flow, Op::push_int, Op::add, Op::ret) == 3);
    CHECK(triple_count(flow, Op::store_local, Op::jump, Op::load_local) == 3);
    CHECK(triple_count(flow, Op::push_int, Op::bind_local, Op::load_local) == 1);
    CHECK(triple_count(flow, Op::jump_if_false, Op::make_variant, Op::ret) == 1);
    CHECK(triple_count(flow, Op::load_local, Op::call, Op::load_local) == 0);
    CHECK(triple_count(flow, Op::add, Op::ret, Op::store_local) == 0);
    for (std::size_t a = 0; a < ir::kOpCount; ++a) {
        for (std::size_t b = 0; b < ir::kOpCount; ++b) {
            if (crosses_boundary(static_cast<Op>(a))) {
                CHECK(flow.pairs[a * ir::kOpCount + b] == 0);  // nothing follows call or ret
            }
            for (std::size_t c = 0; c < ir::kOpCount; ++c) {
                if (crosses_boundary(static_cast<Op>(a)) || crosses_boundary(static_cast<Op>(b))) {
                    CHECK(flow.triples[(a * ir::kOpCount + b) * ir::kOpCount + c] == 0);
                }
            }
        }
    }
}

TEST_CASE("calls per function and the maximum frame depth") {
    azri::VmFlow flow;
    run(loop_module(), &flow);
    CHECK(flow.calls.size() == 2);
    CHECK(flow.calls["main"] == 1);  // the entry function counts once
    CHECK(flow.calls["inc"] == 3);
    CHECK(flow.max_depth == 2);
}

TEST_CASE("a run with flow set is identical to one without") {
    for (const ir::Module& module : {loop_module(), panic_module(), exit_module(), print_module()}) {
        azri::VmFlow flow;
        const Outcome with_flow = run(module, &flow);
        check_same(with_flow, run(module, nullptr));
        CHECK(flow.steps > 0);
    }
    azri::VmFlow panicked;
    const Outcome outcome = run(panic_module(), &panicked);
    CHECK(outcome.result.exit_code == 4);
    CHECK(outcome.out == "hello\n");
    CHECK(panicked.steps == 6);  // the failing division is the sixth instruction
    azri::VmFlow exited;
    CHECK(run(exit_module(), &exited).result.exit_code == 3);
    CHECK(exited.steps == 2);
    CHECK(exited.builtins[static_cast<std::size_t>(Builtin::exit)] == 1);
}

TEST_CASE("the JSON report lists counts, sorted pairs and triples, calls and depth") {
    azri::VmFlow flow;
    run(loop_module(), &flow);
    const std::string text = azri::flow_to_json(flow);
    REQUIRE(!text.empty());
    CHECK(text.back() == '\n');
    const std::optional<azri::Json> json = azri::parse_json(text);
    REQUIRE(json.has_value());
    CHECK(json->find("steps")->as_int64() == std::int64_t{44});
    CHECK(json->find("max_depth")->as_int64() == std::int64_t{2});
    CHECK(json->find("ops")->find("load_local")->as_int64() == std::int64_t{10});
    CHECK(json->find("ops")->find("pop") == nullptr);  // zero counts are left out
    CHECK(json->find("builtins")->members().empty());
    CHECK(json->find("calls")->find("inc")->as_int64() == std::int64_t{3});
    CHECK(json->find("calls")->find("main")->as_int64() == std::int64_t{1});
    const azri::Json& pairs = *json->find("pairs");
    const azri::Json& triples = *json->find("triples");
    REQUIRE(pairs.items().size() >= 3);
    CHECK(cell(pairs.items()[0], 0) == "load_local");
    CHECK(cell(pairs.items()[0], 1) == "push_int");
    CHECK(last_number(pairs.items()[0]) == 7);
    // Equal counts are ordered by name: lt < push_int.
    CHECK(cell(pairs.items()[1], 0) == "lt");
    CHECK(cell(pairs.items()[2], 0) == "push_int");
    REQUIRE(triples.items().size() >= 2);
    CHECK(cell(triples.items()[0], 0) == "load_local");
    CHECK(cell(triples.items()[0], 2) == "lt");
    CHECK(last_number(triples.items()[0]) == 4);
    CHECK(cell(triples.items()[1], 0) == "push_int");
    CHECK(last_number(triples.items()[1]) == 4);
    CHECK(pairs.items().size() <= azri::kFlowTableLimit);
    CHECK(triples.items().size() <= azri::kFlowTableLimit);
}
