// Tests of the driver (reference §8.1): every static stage in order, gated on
// the absence of an error.

#include <algorithm>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <doctest.h>

#include "azri/driver.hpp"
#include "azri/ir.hpp"
#include "azri/lower.hpp"
#include "azri/source.hpp"
#include "azri/vm.hpp"

namespace {

std::string read_example(const char* name) {
    std::ifstream in(std::string(AZRI_SOURCE_DIR "/examples/") + name, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

std::string program(std::initializer_list<std::string_view> lines) {
    std::string text;
    for (const std::string_view line : lines) {
        text += line;
        text += '\n';
    }
    return text;
}

bool has_code(const azri::CheckResult& result, std::string_view code) {
    return std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
                       [&](const azri::Diagnostic& diagnostic) { return diagnostic.code == code; });
}

const std::string kHello = program({
    "module Test",
    "",
    "entry main() -> ExitCode",
    "effects: io.stdout",
    "{",
    "    print(text: \"hello\")",
    "    return ExitCode.Success",
    "}",
});

// No `entry main`: valid for `check` and `test`, AZ-E0701 for `run`.
const std::string kNoEntry = program({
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
    "}",
});

}  // namespace

TEST_CASE("check_source on examples/calculator.azr returns no diagnostics") {
    const azri::SourceFile source("calculator.azr", read_example("calculator.azr"));
    REQUIRE_FALSE(source.text().empty());
    const azri::CheckResult result = azri::check_source(source);
    CHECK(result.diagnostics.empty());
    CHECK_FALSE(result.has_errors());
    CHECK(result.file != nullptr);
    CHECK(result.resolved != nullptr);
    CHECK(result.typed != nullptr);
}

TEST_CASE("check_source_for_run accepts the calculator, which has an entry") {
    const azri::SourceFile source("calculator.azr", read_example("calculator.azr"));
    const azri::CheckResult result = azri::check_source_for_run(source);
    CHECK(result.diagnostics.empty());
    CHECK(result.typed != nullptr);
}

TEST_CASE("a type error is reported and the tree and programs are not handed out") {
    const azri::SourceFile source("test.azr", program({
        "module Test",
        "",
        "entry main() -> ExitCode",
        "effects: none",
        "{",
        "    let value: Int64 = \"text\"",
        "    return ExitCode.Success",
        "}",
    }));
    const azri::CheckResult result = azri::check_source(source);
    CHECK(result.has_errors());
    CHECK(has_code(result, "AZ-E0301"));
    CHECK(result.file == nullptr);
    CHECK(result.resolved == nullptr);
    CHECK(result.typed == nullptr);
}

TEST_CASE("a later stage never runs after an error of an earlier stage") {
    // A syntax error and a type error: only the syntax stage may report.
    const azri::SourceFile source("test.azr", program({
        "module Test",
        "",
        "fn (",
        "",
        "entry main() -> ExitCode",
        "effects: none",
        "{",
        "    let value: Int64 = \"text\"",
        "    return ExitCode.Success",
        "}",
    }));
    const azri::CheckResult result = azri::check_source(source);
    CHECK(result.has_errors());
    for (const azri::Diagnostic& diagnostic : result.diagnostics) {
        CAPTURE(diagnostic.code);
        CHECK(diagnostic.code.rfind("AZ-E03", 0) == std::string::npos);
        CHECK(diagnostic.code.rfind("AZ-E06", 0) == std::string::npos);
    }
}

TEST_CASE("a missing entry is an error for run only") {
    const azri::SourceFile source("test.azr", kNoEntry);
    const azri::CheckResult checked = azri::check_source(source);
    CHECK_FALSE(checked.has_errors());
    CHECK_FALSE(has_code(checked, "AZ-E0701"));
    const azri::CheckResult run = azri::check_source_for_run(source);
    CHECK(run.has_errors());
    CHECK(has_code(run, "AZ-E0701"));
}

TEST_CASE("a moved CheckResult keeps its tree and programs valid") {
    const azri::SourceFile source("test.azr", kHello);
    azri::CheckResult first = azri::check_source_for_run(source);
    REQUIRE_FALSE(first.has_errors());
    REQUIRE(first.file != nullptr);

    // Moving into a vector that reallocates moves the result several times.
    std::vector<azri::CheckResult> shelf;
    shelf.push_back(std::move(first));
    for (int index = 0; index < 8; ++index) {
        shelf.push_back(azri::check_source_for_run(source));
    }
    const azri::CheckResult& moved = shelf.front();
    REQUIRE(moved.file != nullptr);
    REQUIRE(moved.resolved != nullptr);
    REQUIRE(moved.typed != nullptr);

    const azri::ir::Module module =
        azri::lower(source, *moved.file, *moved.resolved, *moved.typed);
    std::ostringstream out;
    std::ostringstream err;
    const azri::RunResult run = azri::run_module(module, {}, out, err);
    CHECK(run.exit_code == 0);
    CHECK(out.str() == "hello\n");
    CHECK(err.str().empty());
}

namespace {

// kHello with a two-space indent: it parses and type-checks, only its layout
// is wrong (§1.8 L3).
const std::string kMisformatted = program({
    "module Test",
    "",
    "entry main() -> ExitCode",
    "effects: io.stdout",
    "{",
    "  print(text: \"hello\")",
    "  return ExitCode.Success",
    "}",
});

}  // namespace

TEST_CASE("AZ-E0007 a misformatted file gets one diagnostic and its fix is accepted") {
    const azri::SourceFile source("test.azr", kMisformatted);
    for (const bool for_run : {false, true}) {
        CAPTURE(for_run);
        const azri::CheckResult result =
            for_run ? azri::check_source_for_run(source) : azri::check_source(source);
        REQUIRE(result.diagnostics.size() == 1);
        const azri::Diagnostic& diagnostic = result.diagnostics.front();
        CHECK(diagnostic.code == "AZ-E0007");
        CHECK(diagnostic.severity == azri::Severity::error);
        CHECK(diagnostic.message == "layout differs from the canonical formatter output");
        CHECK(diagnostic.span.start == 0U);
        CHECK(diagnostic.span.end == source.text().size());
        CHECK(result.has_errors());
        CHECK(result.file == nullptr);
        CHECK(result.typed == nullptr);
        REQUIRE(diagnostic.fix.has_value());
        CHECK(diagnostic.fix->edits.size() == 1);

        const std::string fixed = azri::apply_fix(source.text(), *diagnostic.fix);
        CHECK(fixed == kHello);
        const azri::SourceFile again("test.azr", fixed);
        const azri::CheckResult recheck =
            for_run ? azri::check_source_for_run(again) : azri::check_source(again);
        CHECK(recheck.diagnostics.empty());
        CHECK_FALSE(recheck.has_errors());
    }
}

TEST_CASE("layout is the last stage: a misformatted file with a type error reports only the type error") {
    const azri::SourceFile source("test.azr", program({
        "module Test",
        "",
        "entry main() -> ExitCode",
        "effects: none",
        "{",
        "  let value: Int64 = \"text\"",
        "  return ExitCode.Success",
        "}",
    }));
    const azri::CheckResult result = azri::check_source(source);
    CHECK(result.has_errors());
    CHECK(has_code(result, "AZ-E0301"));
    CHECK_FALSE(has_code(result, "AZ-E0007"));
}

TEST_CASE("layout is checked after the run-only AZ-E0701") {
    const azri::SourceFile source("test.azr", program({
        "module Test",
        "",
        "fn double(value: Int64) -> Int64",
        "effects: none",
        "{",
        "  return value * 2",
        "}",
    }));
    const azri::CheckResult checked = azri::check_source(source);
    CHECK(has_code(checked, "AZ-E0007"));
    const azri::CheckResult run = azri::check_source_for_run(source);
    CHECK(has_code(run, "AZ-E0701"));
    CHECK_FALSE(has_code(run, "AZ-E0007"));
}

namespace {

// M1-1 (Docs/specs/2026-12-08-azri-modules-m1.md D3): in a one-file program `pub`
// changes nothing. The text is canonical, so `check` reports no AZ-E0007.
const std::string kWithPub = program({
    "module Test",
    "",
    "pub struct Pair { left: Int64, right: Int64 }",
    "",
    "pub enum Mode { Fast, Slow }",
    "",
    "pub type Count = semantic Int64",
    "",
    "pub fn sum(pair: Pair) -> Int64",
    "effects: none",
    "{",
    "    return pair.left + pair.right",
    "}",
    "",
    "fn twice(value: Int64) -> Int64",
    "effects: none",
    "{",
    "    return value * 2",
    "}",
    "",
    "test sum {",
    "    case \"adds\":",
    "        let pair: Pair = Pair { left: 1, right: 2 }",
    "        expect sum(pair: pair) == 3",
    "}",
    "",
    "test twice {",
    "    case \"doubles\":",
    "        let one: Int64 = 1",
    "        expect twice(value: one) == 2",
    "}",
    "",
    "entry main() -> ExitCode",
    "effects: io.stdout",
    "{",
    "    let pair: Pair = Pair { left: 20, right: 1 }",
    "    let total: Int64 = twice(value: sum(pair: pair))",
    "    print(text: total.to_string())",
    "    return ExitCode.Success",
    "}",
});

std::string without_pub(std::string text) {
    for (std::size_t at = text.find("pub "); at != std::string::npos; at = text.find("pub ", at)) {
        text.erase(at, 4);
    }
    return text;
}

struct Outcome {
    std::vector<std::string> diagnostics;  // code and message of each, no spans
    int exit_code = -1;
    std::string out;
    std::vector<int> test_statuses;
};

// `check`, then `run` and `test` of the same text: what the three commands report.
Outcome outcome_of(const std::string& text) {
    Outcome outcome;
    const azri::SourceFile source("test.azr", text);
    const auto collect = [&outcome](const azri::CheckResult& result) {
        for (const azri::Diagnostic& diagnostic : result.diagnostics) {
            outcome.diagnostics.push_back(diagnostic.code + " " + diagnostic.message);
        }
    };
    collect(azri::check_source(source));
    collect(azri::check_source_for_run(source));
    collect(azri::check_source_for_test(source));
    const azri::CheckResult run = azri::check_source_for_run(source);
    REQUIRE_FALSE(run.has_errors());
    const azri::ir::Module module = azri::lower(source, *run.file, *run.resolved, *run.typed);
    std::ostringstream out;
    std::ostringstream err;
    outcome.exit_code = azri::run_module(module, {}, out, err).exit_code;
    outcome.out = out.str();

    const azri::CheckResult tested = azri::check_source_for_test(source);
    REQUIRE_FALSE(tested.has_errors());
    const azri::ir::Module test_module =
        azri::lower(source, *tested.file, *tested.resolved, *tested.typed);
    REQUIRE(test_module.tests.size() == 2);
    for (std::size_t index = 0; index < test_module.tests.size(); ++index) {
        std::ostringstream test_out;
        std::ostringstream test_err;
        const azri::TestCaseResult result =
            azri::run_test_case(test_module, index, test_out, test_err);
        outcome.test_statuses.push_back(static_cast<int>(result.status));
    }
    return outcome;
}

}  // namespace

TEST_CASE("`pub` on items changes nothing for check, run and test in a one-file program") {
    const std::string plain = without_pub(kWithPub);
    REQUIRE(plain.find("pub") == std::string::npos);
    const Outcome with = outcome_of(kWithPub);
    const Outcome without = outcome_of(plain);
    CHECK(with.diagnostics == without.diagnostics);
    CHECK(with.exit_code == 0);
    CHECK(with.exit_code == without.exit_code);
    CHECK(with.out == "42\n");
    CHECK(with.out == without.out);
    CHECK(with.test_statuses == std::vector<int>{0, 0});
    CHECK(with.test_statuses == without.test_statuses);
}

TEST_CASE("a `use` line is parsed and kept, and a one-file check does not resolve it") {
    const azri::SourceFile source("books.azr", program({
        "module Books",
        "",
        "use Ledger",
        "use Stock",
        "",
        "entry main() -> ExitCode",
        "effects: none",
        "{",
        "    return ExitCode.Success",
        "}",
    }));
    const azri::CheckResult result = azri::check_source(source);
    CHECK(result.diagnostics.empty());
    REQUIRE(result.file != nullptr);
    REQUIRE(result.file->uses.size() == 2);
    CHECK(result.file->uses[0].module.name == "Ledger");
    CHECK(result.file->uses[1].module.name == "Stock");
}
