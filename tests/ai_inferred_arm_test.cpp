// Tests of the azri-inferred arm of the `run` driver (bench/ai/driver.hpp, bench/ai/arm.cpp):
// its name and place among the arms, its schedule, its first message with the variant
// reference, its run record and the AZRI_INFER=on environment of its child processes
// (Docs/specs/2026-12-11-azri-inferred-c2.md §4). Split from ai_driver_test.cpp to keep both
// files small.

#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <doctest.h>

#include "ai/driver.hpp"
#include "ai/files.hpp"
#include "ai/lang.hpp"
#include "ai/process.hpp"
#include "ai/report.hpp"

namespace {

using azri::ai::Arm;
using azri::ai::Case;
using azri::ai::Planned;
using azri::ai::RoundRecord;
using azri::ai::RunRecord;
using azri::ai::Usage;

azri::ai::Task inferred_greenfield_task() {
    azri::ai::Task task;
    task.id = "green-x";
    task.kind = "greenfield";
    task.category = "greenfield";
    task.prompt = "Print the arguments in reverse order, one per line.";
    task.visible = {Case{"three", {"a", "b", "c"}, {}, "c\nb\na\n", 0},
                    Case{"file", {"in.txt"}, {{"in.txt", "x"}}, "x\n", 0}};
    return task;
}

azri::ai::Task inferred_brownfield_task() {
    azri::ai::Task task;
    task.id = "sum-count";
    task.kind = "brownfield";
    task.project = "sum";
    task.category = "feature";
    task.prompt = "Add a command `count`.";
    task.visible = {Case{"count", {"count", "x"}, {}, "1\n", 0}};
    return task;
}

RoundRecord inferred_round_of(std::size_t number, Usage usage, bool build_ok, std::size_t passed,
                              std::vector<std::string> failed) {
    RoundRecord round;
    round.round = number;
    round.usage = usage;
    round.seconds = 12.5;
    round.build_ok = build_ok;
    round.passed = passed;
    round.total = 3;
    round.failed = std::move(failed);
    return round;
}

// Green in round 2: one repair round.
RunRecord inferred_green_record() {
    RunRecord record;
    record.key = "claude-opus-5-5/azri-text/t1";
    record.label = "test";
    record.task = "t1";
    record.kind = "greenfield";
    record.category = "greenfield";
    record.arm = Arm::azri_text;
    record.model = "claude-opus-5-5";
    record.seed = 1;
    record.order = 3;
    record.started = "2026-12-08T10:00:00Z";
    record.reference_bytes = 1234;
    record.rounds = {
        inferred_round_of(1, Usage{100, 2000, 3000, 400, 3}, true, 2, {"three"}),
        inferred_round_of(2, Usage{50, 0, 6000, 300, 40}, true, 3, {})};
    record.rounds[0].denials = 1;
    record.rounds[1].self_tests = 2;
    record.diagnostics = {{"AZ-E0301", 2}};
    record.seconds = 30.25;
    return record;
}

// The value of an environment variable of this process, on every platform.
std::optional<std::string> parent_variable(const char* name) {
#ifdef _WIN32
    char* buffer = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&buffer, &size, name) != 0 || buffer == nullptr) {
        return std::nullopt;
    }
    std::string value(buffer);
    std::free(buffer);
    return value;
#else
    const char* value = std::getenv(name);
    return value == nullptr ? std::nullopt : std::optional<std::string>(value);
#endif
}

}  // namespace

TEST_CASE("azri-inferred is a known arm but not a default arm") {
    CHECK(azri::ai::arm_name(Arm::azri_inferred) == "azri-inferred");
    CHECK(azri::ai::parse_arm("azri-inferred") == Arm::azri_inferred);
    for (const Arm arm : azri::ai::known_arms) {
        CHECK(azri::ai::parse_arm(azri::ai::arm_name(arm)) == arm);
    }
    CHECK(azri::ai::arm_lang(Arm::azri_inferred) == azri::ai::Lang::azri);
    CHECK(azri::ai::is_azri_arm(Arm::azri_inferred));
    CHECK_FALSE(azri::ai::is_mcp_arm(Arm::azri_inferred));
    bool known = false;
    for (const Arm arm : azri::ai::known_arms) {
        known = known || arm == Arm::azri_inferred;
    }
    CHECK(known);
    for (const Arm arm : azri::ai::all_arms) {
        CHECK(arm != Arm::azri_inferred);
    }
    // The tools and the argv are azri-text's: only the environment and the reference differ.
    const std::filesystem::path claude = azri::ai::utf8_path("claude");
    const std::filesystem::path azri = azri::ai::utf8_path("azri");
    CHECK(azri::ai::claude_argv(claude, "claude-sonnet-5-5", Arm::azri_inferred, azri) ==
          azri::ai::claude_argv(claude, "claude-sonnet-5-5", Arm::azri_text, azri));
    // The schedule of `--arms azri-inferred` holds that arm and no other.
    const std::vector<Planned> runs =
        azri::ai::schedule({"m"}, {Arm::azri_inferred}, {"t1", "t2"}, 1);
    REQUIRE((runs.size() == 2));
    for (const Planned& run : runs) {
        CHECK(run.arm == Arm::azri_inferred);
        CHECK(run.key == "m/azri-inferred/" + run.task);
    }
}

// The record of an azri-inferred run (what the fake-claude test of `run --arms azri-inferred`
// reads back): the arm name and the byte count of the variant reference.
TEST_CASE("an azri-inferred run record names the arm") {
    RunRecord record = inferred_green_record();
    record.key = "claude-sonnet-5-5/azri-inferred/t1";
    record.arm = Arm::azri_inferred;
    record.model = "claude-sonnet-5-5";
    record.reference_bytes = 15000;
    const std::string line = azri::ai::record_json(record);
    CHECK(line.find(R"("key":"claude-sonnet-5-5/azri-inferred/t1")") != std::string::npos);
    CHECK(line.find(R"("arm":"azri-inferred")") != std::string::npos);
    CHECK(line.find(R"("reference_bytes":15000)") != std::string::npos);
    const azri::ai::ParsedRecords parsed = azri::ai::parse_records(line + "\n");
    CHECK(parsed.errors.empty());
    CHECK(azri::ai::record_errors(parsed.records).empty());
    CHECK(azri::ai::read_recorded(line + "\n").keys ==
          std::set<std::string, std::less<>>{"claude-sonnet-5-5/azri-inferred/t1"});
}

TEST_CASE("the first message of azri-inferred is azri-compact's with the variant reference") {
    azri::ai::RunSettings settings;
    settings.reference = "# AZRI full\nrules";
    settings.compact_reference = "# AZRI compact\nrules";
    settings.inferred_reference = "# AZRI inferred\nrules without let types";
    CHECK(azri::ai::reference_text(Arm::azri_text, settings) == settings.reference);
    CHECK(azri::ai::reference_text(Arm::azri_compact, settings) == settings.compact_reference);
    CHECK(azri::ai::reference_text(Arm::azri_inferred, settings) == settings.inferred_reference);
    for (const azri::ai::Task& task : {inferred_greenfield_task(), inferred_brownfield_task()}) {
        const std::string compact = azri::ai::first_message(
            Arm::azri_compact, task, "A word counter.",
            azri::ai::reference_text(Arm::azri_compact, settings));
        const std::string inferred = azri::ai::first_message(
            Arm::azri_inferred, task, "A word counter.",
            azri::ai::reference_text(Arm::azri_inferred, settings));
        std::string expected = compact;
        const std::size_t at = expected.find(settings.compact_reference);
        REQUIRE((at != std::string::npos));
        expected.replace(at, settings.compact_reference.size(), settings.inferred_reference);
        CHECK(inferred == expected);
        CHECK(inferred != compact);
        CHECK(inferred.find("BEGIN REFERENCE\n# AZRI inferred\n") != std::string::npos);
        CHECK(inferred.find("# AZRI compact") == std::string::npos);
    }
}

// Docs/specs/2026-12-11-azri-inferred-c2.md §4: AZRI_INFER=on reaches the model, its azri tools
// and the grading of azri-inferred (arm_environment, graded_toolchain), no other arm, and never
// the environment of the bench itself.
TEST_CASE("AZRI_INFER=on is in the child environment of azri-inferred and of no other arm") {
    const std::optional<std::string> parent_before = parent_variable("AZRI_INFER");
    const azri::ai::Environment on{{"AZRI_INFER", "on"}};
    const azri::ai::Environment none;
    azri::ai::Toolchain base;
    base.azri = azri::ai::utf8_path("azri");
    for (const Arm arm : azri::ai::known_arms) {
        const azri::ai::Environment& expected = arm == Arm::azri_inferred ? on : none;
        CHECK(azri::ai::arm_environment(arm) == expected);
        const azri::ai::Toolchain graded = azri::ai::graded_toolchain(base, arm);
        CHECK(graded.environment == expected);
        CHECK(graded.azri == base.azri);
    }
    CHECK(base.environment.empty());  // the base toolchain is never changed

    // A variable the toolchain already carries stays; the arm's is added after it.
    azri::ai::Toolchain own = base;
    own.environment = {{"OTHER", "1"}};
    const azri::ai::Toolchain graded = azri::ai::graded_toolchain(own, Arm::azri_inferred);
    REQUIRE((graded.environment.size() == 2));
    CHECK(graded.environment[0] == std::pair<std::string, std::string>("OTHER", "1"));
    CHECK(graded.environment[1] == std::pair<std::string, std::string>("AZRI_INFER", "on"));
    CHECK(azri::ai::graded_toolchain(own, Arm::azri_compact).environment == own.environment);

    // The parent's own environment was never touched.
    CHECK(parent_variable("AZRI_INFER") == parent_before);
}
