// Tests of the AI benchmark report (bench/ai/report.hpp): Wilson intervals,
// quartiles, the n < 20 rule, paired counts, the correctness-first stop gate
// (AHEAD, PARITY, BEHIND), tokens per green run, the round-1 columns and the
// record reader.

#include <cmath>
#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <doctest.h>

#include "ai/report.hpp"
#include "azri/json.hpp"

namespace {

using azri::Json;
using azri::ai::Interval;
using azri::ai::Quartiles;
using azri::ai::quartiles;
using azri::ai::wilson;

bool near(double actual, double expected) {
    return std::abs(actual - expected) < 0.00005;
}

bool has(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

// One run record in the plan's format.
std::string record_text(const std::string& model, const std::string& arm, const std::string& task,
                        bool first_pass, int repair, int tokens, const std::string& kind = "brownfield",
                        const std::string& diagnostics = "{}") {
    const std::string flag = first_pass ? "true" : "false";
    const std::string green = repair < 4 ? "true" : "false";
    return R"({"key":")" + model + "/" + arm + "/" + task + R"(","label":"t","task":")" + task +
           R"(","kind":")" + kind + R"(","category":"bugfix","project":null,"arm":")" + arm +
           R"(","model":")" + model + R"(","seed":1,"order":1,"started":"2026-12-07T10:00:00Z",)" +
           R"("status":"ok","error":"","reference_bytes":null,"rounds":[],"first_pass":)" + flag +
           R"(,"first_build_ok":true,"green":)" + green + R"(,"repair_rounds":)" +
           std::to_string(repair) + R"(,"tokens_input":1,"tokens_output":1,"tokens_total":)" +
           std::to_string(tokens) + R"(,"seconds":12.5,"diagnostics":)" + diagnostics + "}";
}

Json parsed(const std::string& text) {
    std::string error;
    const std::optional<Json> value = azri::parse_json(text, &error);
    REQUIRE_MESSAGE(value.has_value(), error);
    return *value;
}

// `count` runs of one model and arm on tasks t0..; the first `passes` pass first time.
void add_runs(std::vector<Json>& records, const std::string& model, const std::string& arm, int count,
              int passes, int repair, int tokens, const std::string& kind = "brownfield") {
    for (int index = 0; index < count; ++index) {
        records.push_back(parsed(record_text(model, arm, "t" + std::to_string(index), index < passes,
                                             repair, tokens, kind)));
    }
}

// One model whose azri-mcp arm is AHEAD of python (19/20 vs 10/20 first-pass, all green).
void add_winning_model(std::vector<Json>& records, const std::string& model) {
    add_runs(records, model, "azri-mcp", 20, 19, 0, 100);
    add_runs(records, model, "python", 20, 10, 1, 200);
}

// Repair rounds of consecutive runs: {{repair, count}, ...} is `count` runs with `repair`
// repair rounds each. A run with 0 passes first time; one with 4 never turns green.
std::vector<int> runs_of(std::initializer_list<std::pair<int, int>> groups) {
    std::vector<int> repairs;
    for (const auto& [repair, count] : groups) {
        repairs.insert(repairs.end(), static_cast<std::size_t>(count), repair);
    }
    return repairs;
}

// One run per entry of `repairs`, each with `tokens` tokens, on tasks t0...
void add_repairs(std::vector<Json>& records, const std::string& model, const std::string& arm,
                 int tokens, const std::vector<int>& repairs) {
    for (std::size_t index = 0; index < repairs.size(); ++index) {
        records.push_back(parsed(record_text(model, arm, "t" + std::to_string(index),
                                             repairs[index] == 0, repairs[index], tokens)));
    }
}

// `record` with its (empty) rounds array replaced by `rounds`.
std::string with_rounds(std::string record, const std::string& rounds) {
    const std::string empty = R"("rounds":[])";
    record.replace(record.find(empty), empty.size(), R"("rounds":)" + rounds);
    return record;
}

}  // namespace

TEST_CASE("wilson reproduces the plan's reference values to 4 decimals") {
    const Interval half = wilson(10, 20);
    CHECK(near(half.low, 0.2993));
    CHECK(near(half.high, 0.7007));
    const Interval none = wilson(0, 20);
    CHECK(near(none.low, 0.0));
    CHECK(near(none.high, 0.1611));
    const Interval all = wilson(20, 20);
    CHECK(near(all.low, 0.8389));
    CHECK(near(all.high, 1.0));
}

TEST_CASE("wilson stays inside [0, 1] and gives no information without trials") {
    const Interval empty = wilson(0, 0);
    CHECK(near(empty.low, 0.0));
    CHECK(near(empty.high, 1.0));
    const Interval edge = wilson(0, 1);
    CHECK((edge.low >= 0.0));
    CHECK((edge.high <= 1.0));
}

TEST_CASE("quartiles use nearest ranks and the mean of the middle pair") {
    const Quartiles odd = quartiles({5, 1, 4, 2, 3});
    CHECK(near(odd.q1, 2.0));
    CHECK(near(odd.median, 3.0));
    CHECK(near(odd.q3, 4.0));
    const Quartiles even = quartiles({8, 7, 6, 5, 4, 3, 2, 1});
    CHECK(near(even.q1, 2.0));
    CHECK(near(even.median, 4.5));
    CHECK(near(even.q3, 6.0));
    const Quartiles single = quartiles({7});
    CHECK(near(single.q1, 7.0));
    CHECK(near(single.median, 7.0));
    CHECK(near(single.q3, 7.0));
    const Quartiles empty = quartiles({});
    CHECK(near(empty.median, 0.0));
}

TEST_CASE("the report prints median and quartiles of tokens and repair rounds") {
    std::vector<Json> records;
    for (int index = 0; index < 8; ++index) {
        records.push_back(parsed(record_text("m", "python", "t" + std::to_string(index), true,
                                             index % 4, (index + 1) * 100)));
    }
    const std::string report = azri::ai::render_report(records);
    // tokens 100..800: median 450, q1 200, q3 600; repair 0,1,2,3,0,1,2,3: mean 1.5, median 1.5.
    // Every run is green, so tokens per green run is 3600 / 8 = 450; no record has rounds.
    CHECK(has(report, "| 8 | n=8 (< 20, not reported) | - | n=8 (< 20, not reported) | 450 [200, 600] | 450 | 1.50 |"));
}

TEST_CASE("a rate over n < 20 is not reported, a rate over n = 20 is") {
    std::vector<Json> records;
    add_runs(records, "m", "python", 19, 19, 0, 10);
    add_runs(records, "m", "cpp", 20, 20, 0, 10);
    const std::string report = azri::ai::render_report(records);
    CHECK(has(report, "| m | python | 19 | n=19 (< 20, not reported) | - | n=19 (< 20, not reported) |"));
    CHECK_FALSE(has(report, "19/19"));
    CHECK(has(report, "| m | cpp | 20 | 20/20 = 1.0000 [0.8389, 1.0000] | 20/20 = 1.0000 [0.8389, 1.0000] |"));
}

TEST_CASE("tables split brownfield and greenfield tasks") {
    std::vector<Json> records;
    add_runs(records, "m", "python", 20, 5, 0, 10, "brownfield");
    add_runs(records, "m", "cpp", 3, 3, 0, 10, "greenfield");
    const std::string report = azri::ai::render_report(records);
    const std::size_t brown = report.find("## Brownfield tasks");
    const std::size_t green = report.find("## Greenfield tasks");
    REQUIRE((brown != std::string::npos));
    REQUIRE((green != std::string::npos));
    CHECK((brown < green));
    CHECK(has(report.substr(brown, green - brown), "| m | python | 20 |"));
    CHECK_FALSE(has(report.substr(brown, green - brown), "| m | cpp |"));
    CHECK(has(report.substr(green), "| m | cpp | 3 |"));
    CHECK_FALSE(has(report.substr(green, report.find("## Pairs") - green), "| m | python |"));
}

TEST_CASE("pairs count first-pass outcomes on the common tasks") {
    std::vector<Json> records;
    const std::vector<bool> python{true, true, true, false, false, false, false};
    const std::vector<bool> mcp{true, true, false, true, true, true, false};
    for (std::size_t index = 0; index < python.size(); ++index) {
        const std::string task = "t" + std::to_string(index);
        records.push_back(parsed(record_text("m", "python", task, python[index], 0, 10)));
        records.push_back(parsed(record_text("m", "azri-mcp", task, mcp[index], 0, 10)));
    }
    records.push_back(parsed(record_text("m", "python", "extra", true, 0, 10)));
    const std::string report = azri::ai::render_report(records);
    CHECK(has(report, "| azri-mcp vs python | 7 | 2 | 3 | 1 | 1 |"));
    CHECK(has(report, "| azri-mcp vs azri-text | 0 | 0 | 0 | 0 | 0 |"));
    CHECK(has(report, "| azri-text vs python | 0 | 0 | 0 | 0 | 0 |"));
}

TEST_CASE("a higher-token azri-mcp with a higher first-pass rate is AHEAD and passes") {
    std::vector<Json> records;
    add_repairs(records, "m", "azri-mcp", 1000, runs_of({{0, 19}, {1, 1}}));
    add_repairs(records, "m", "python", 200, runs_of({{0, 10}, {1, 10}}));
    const std::string report = azri::ai::render_report(records);
    CHECK(has(report,
              "azri-mcp vs python: first-pass 0.9500 vs 0.5000, green 1.0000 vs 1.0000, "
              "mean repair 0.05 vs 0.50: AHEAD"));
    CHECK(has(report, "tokens per green run 1000 vs 200"));
    CHECK(has(report, "Wilson intervals overlap: no"));
    CHECK(has(report, "ahead 1 of 1, parity 0 of 1, behind 0 of 1\n\nstop gate: PASS\n"));
    CHECK(report.ends_with("stop gate: PASS\n"));
    CHECK_FALSE(has(report, "median tokens"));
}

TEST_CASE("equal first-pass 20/20 vs 20/20 with equal repair is PARITY and passes") {
    std::vector<Json> records;
    add_repairs(records, "m", "azri-mcp", 500, runs_of({{0, 20}}));
    add_repairs(records, "m", "python", 100, runs_of({{0, 20}}));
    const std::string report = azri::ai::render_report(records);
    CHECK(has(report,
              "azri-mcp vs python: first-pass 1.0000 vs 1.0000, green 1.0000 vs 1.0000, "
              "mean repair 0.00 vs 0.00: PARITY"));
    CHECK(has(report, "tokens per green run 500 vs 100"));
    CHECK(has(report, "ahead 0 of 1, parity 1 of 1, behind 0 of 1\n\nstop gate: PASS\n"));
    CHECK(report.ends_with("stop gate: PASS\n"));
}

TEST_CASE("equal first-pass with a lower mean repair is PARITY") {
    std::vector<Json> records;
    add_repairs(records, "m", "azri-mcp", 100, runs_of({{0, 10}, {1, 10}}));
    add_repairs(records, "m", "python", 100, runs_of({{0, 10}, {2, 10}}));
    const std::string report = azri::ai::render_report(records);
    CHECK(has(report, "mean repair 0.50 vs 1.00: PARITY"));
    CHECK(report.ends_with("stop gate: PASS\n"));
}

TEST_CASE("a lower first-pass rate is BEHIND and fails") {
    std::vector<Json> records;
    add_repairs(records, "m", "azri-mcp", 100, runs_of({{0, 10}, {1, 10}}));
    add_repairs(records, "m", "python", 200, runs_of({{0, 12}, {1, 8}}));
    const std::string report = azri::ai::render_report(records);
    CHECK(has(report, "first-pass 0.5000 vs 0.6000, green 1.0000 vs 1.0000"));
    CHECK(has(report, ": BEHIND"));
    CHECK(has(report, "Wilson intervals overlap: yes"));
    CHECK(has(report, "ahead 0 of 1, parity 0 of 1, behind 1 of 1\n\nstop gate: FAIL\n"));
    CHECK(report.ends_with("stop gate: FAIL\n"));
}

TEST_CASE("equal first-pass with a lower green rate is BEHIND") {
    std::vector<Json> records;
    // mcp: 19/20 green, mean repair 0.65 (not higher); python: 20/20 green, mean repair 1.00.
    add_repairs(records, "m", "azri-mcp", 100, runs_of({{0, 10}, {1, 9}, {4, 1}}));
    add_repairs(records, "m", "python", 100, runs_of({{0, 10}, {2, 10}}));
    const std::string report = azri::ai::render_report(records);
    CHECK(has(report,
              "first-pass 0.5000 vs 0.5000, green 0.9500 vs 1.0000, mean repair 0.65 vs 1.00: BEHIND"));
    CHECK(report.ends_with("stop gate: FAIL\n"));
}

TEST_CASE("a higher first-pass rate with a lower green rate is BEHIND") {
    std::vector<Json> records;
    add_repairs(records, "m", "azri-mcp", 100, runs_of({{0, 19}, {4, 1}}));
    add_repairs(records, "m", "python", 100, runs_of({{0, 10}, {1, 10}}));
    const std::string report = azri::ai::render_report(records);
    CHECK(has(report, "first-pass 0.9500 vs 0.5000, green 0.9500 vs 1.0000"));
    CHECK(has(report, ": BEHIND"));
}

TEST_CASE("equal first-pass with a higher mean repair is BEHIND") {
    std::vector<Json> records;
    add_repairs(records, "m", "azri-mcp", 100, runs_of({{0, 10}, {2, 10}}));
    add_repairs(records, "m", "python", 100, runs_of({{0, 10}, {1, 10}}));
    const std::string report = azri::ai::render_report(records);
    CHECK(has(report,
              "first-pass 0.5000 vs 0.5000, green 1.0000 vs 1.0000, mean repair 1.00 vs 0.50: BEHIND"));
    CHECK(report.ends_with("stop gate: FAIL\n"));
}

TEST_CASE("the gate counts ahead, parity and behind models and fails on one BEHIND") {
    std::vector<Json> records;
    add_winning_model(records, "m1");                                         // AHEAD
    add_repairs(records, "m2", "azri-mcp", 100, runs_of({{0, 20}}));          // PARITY
    add_repairs(records, "m2", "python", 100, runs_of({{0, 20}}));
    const std::string passing = azri::ai::render_report(records);
    CHECK(has(passing, "ahead 1 of 2, parity 1 of 2, behind 0 of 2\n\nstop gate: PASS\n"));
    add_repairs(records, "m3", "azri-mcp", 100, runs_of({{0, 5}, {1, 15}}));  // BEHIND
    add_repairs(records, "m3", "python", 100, runs_of({{0, 20}}));
    const std::string failing = azri::ai::render_report(records);
    CHECK(has(failing, "ahead 1 of 3, parity 1 of 3, behind 1 of 3\n\nstop gate: FAIL\n"));
    CHECK(failing.ends_with("stop gate: FAIL\n"));
}

TEST_CASE("the stop gate is not decided without a model that has n >= 20 in both arms") {
    std::vector<Json> records;
    add_runs(records, "m", "azri-mcp", 19, 19, 0, 100);
    add_runs(records, "m", "python", 20, 1, 1, 200);
    const std::string report = azri::ai::render_report(records);
    CHECK(has(report, "azri-mcp vs python: n=19 vs 20 (< 20, not reported)"));
    CHECK_FALSE(has(report, "AHEAD"));
    CHECK_FALSE(has(report, "PARITY"));
    CHECK(report.ends_with("stop gate: not decided (n < 20)\n"));
    CHECK(azri::ai::render_report({}).ends_with("stop gate: not decided (n < 20)\n"));
}

TEST_CASE("a model with n < 20 does not decide the gate when another model does") {
    std::vector<Json> records;
    add_winning_model(records, "m1");
    add_runs(records, "m2", "azri-mcp", 5, 0, 3, 900);
    add_runs(records, "m2", "python", 5, 5, 0, 10);
    const std::string report = azri::ai::render_report(records);
    CHECK(has(report, "ahead 1 of 1, parity 0 of 1, behind 0 of 1\n\nstop gate: PASS\n"));
    CHECK(report.ends_with("stop gate: PASS\n"));
}

TEST_CASE("tokens per green run sums every run and divides by the green count") {
    std::vector<Json> records;
    // 100 + 300 tokens with one green run (repair 4 is never green): 400.
    records.push_back(parsed(record_text("m", "python", "a", false, 4, 100)));
    records.push_back(parsed(record_text("m", "python", "b", true, 0, 300)));
    // No green run: n/a.
    records.push_back(parsed(record_text("m", "cpp", "a", false, 4, 100)));
    records.push_back(parsed(record_text("m", "cpp", "b", false, 4, 300)));
    // 1 + 2 tokens over 2 green runs is 1.5, rounded half up to 2.
    records.push_back(parsed(record_text("m", "azri-text", "a", true, 0, 1)));
    records.push_back(parsed(record_text("m", "azri-text", "b", true, 0, 2)));
    const std::string report = azri::ai::render_report(records);
    CHECK(has(report, "| tokens per green run |"));
    CHECK(has(report, "| m | python | 2 |"));
    CHECK(has(report, "| 200 [100, 300] | 400 | 2.00 |"));
    CHECK(has(report, "| 200 [100, 300] | n/a | 4.00 |"));
    CHECK(has(report, "| 1.5 [1, 2] | 2 | 0.00 |"));
}

TEST_CASE("the round-1 columns sum cases and count self-tests, leaving old records out of n") {
    std::vector<Json> records;
    const std::string checked = R"([{"round":1,"passed":3,"total":4,"self_tests":2,"denials":0}])";
    const std::string unchecked = R"([{"round":1,"passed":4,"total":4,"self_tests":0,"denials":1}])";
    const std::string old_record = R"([{"round":1,"passed":2,"total":4}])";
    records.push_back(parsed(with_rounds(record_text("m", "python", "a", false, 1, 10), checked)));
    records.push_back(parsed(with_rounds(record_text("m", "python", "b", true, 0, 10), unchecked)));
    // No self_tests in round 1: counted in the cases, left out of the self-test n.
    records.push_back(parsed(with_rounds(record_text("m", "python", "c", false, 1, 10), old_record)));
    // No rounds at all (pilot-1, pilot-2, calib-1): left out of both columns.
    records.push_back(parsed(record_text("m", "python", "d", true, 0, 10)));
    // A second arm whose only record has no rounds: both columns have n of 0 and print `-`.
    records.push_back(parsed(record_text("m", "cpp", "a", true, 0, 10)));
    const std::string report = azri::ai::render_report(records);
    CHECK(has(report, "| round-1 cases k/n | round-1 self-test k/n |"));
    CHECK(has(report, "| 9/12 | 1/2 |\n"));  // python: (3 + 4 + 2) / 12; 1 of 2 self-tested
    CHECK(has(report, "| m | cpp | 1 |"));
    CHECK(has(report, "| - | - |\n"));        // cpp: n of 0 in both
    CHECK(azri::ai::record_errors(records).empty());
}

TEST_CASE("diagnostics count codes per AZRI arm by count and then by code") {
    std::vector<Json> records;
    records.push_back(parsed(record_text("m", "azri-mcp", "a", true, 0, 1, "brownfield",
                                         R"({"AZ-E0301":3,"AZ-E0100":1})")));
    records.push_back(parsed(record_text("m", "azri-mcp", "b", true, 0, 1, "brownfield",
                                         R"({"AZ-E0301":1,"AZ-W0200":4,"AZ-E0050":1})")));
    const std::string report = azri::ai::render_report(records);
    const std::size_t at = report.find("### azri-mcp");
    REQUIRE((at != std::string::npos));
    const std::string section = report.substr(at);
    const std::size_t w = section.find("| AZ-W0200 | 4 | 1 |");
    const std::size_t e301 = section.find("| AZ-E0301 | 4 | 2 |");
    const std::size_t e050 = section.find("| AZ-E0050 | 1 | 1 |");
    const std::size_t e100 = section.find("| AZ-E0100 | 1 | 1 |");
    REQUIRE((w != std::string::npos));
    REQUIRE((e301 != std::string::npos));
    REQUIRE((e050 != std::string::npos));
    REQUIRE((e100 != std::string::npos));
    // Equal totals (4) are ordered by code: AZ-E0301 before AZ-W0200; then the 1s.
    CHECK((e301 < w));
    CHECK((w < e050));
    CHECK((e050 < e100));
    CHECK(has(report, "### azri-text\n\nNo diagnostics."));
}

TEST_CASE("parse_records reports malformed lines instead of skipping them") {
    const std::string good = record_text("m", "python", "t0", true, 0, 10);
    const std::string later = record_text("m", "python", "t5", false, 1, 20);
    const std::string text = good + "\n" + "{not json\n" + R"({"key":"m/python/t1"})" + "\n" + good +
                             "\n\n" + later + "\n" + R"({"key")";
    const azri::ai::ParsedRecords result = azri::ai::parse_records(text);
    CHECK((result.records.size() == 2));
    REQUIRE((result.lines.size() == 2));
    CHECK((result.lines[0] == 1));
    CHECK((result.lines[1] == 6));
    REQUIRE((result.errors.size() == 4));
    CHECK(has(result.errors[0], "line 2: "));
    CHECK(has(result.errors[1], "line 3: field 'model' must be a string"));
    CHECK(has(result.errors[2], "line 4: duplicate key 'm/python/t0'"));
    CHECK((result.errors[3] == "line 5: empty line"));
    REQUIRE(result.torn_line.has_value());
    CHECK((*result.torn_line == 7));
}

TEST_CASE("parse_records accepts a clean file and an empty one") {
    const std::string text = record_text("m", "python", "t0", true, 0, 10) + "\r\n" +
                             record_text("m", "cpp", "t0", true, 0, 10) + "\n";
    const azri::ai::ParsedRecords result = azri::ai::parse_records(text);
    CHECK((result.records.size() == 2));
    CHECK(result.errors.empty());
    CHECK_FALSE(result.torn_line.has_value());
    const azri::ai::ParsedRecords empty = azri::ai::parse_records("");
    CHECK(empty.records.empty());
    CHECK(empty.errors.empty());
}

TEST_CASE("record_errors names the field with the wrong type") {
    std::vector<Json> records;
    records.push_back(parsed(R"([1,2])"));
    std::string bad_arm = record_text("m", "python", "t0", true, 0, 10);
    bad_arm.replace(bad_arm.find(R"("arm":"python")"), 14, R"("arm":"rust")");
    records.push_back(parsed(bad_arm));
    std::string bad_tokens = record_text("m", "python", "t1", true, 0, 10);
    bad_tokens.replace(bad_tokens.find(R"("tokens_total":10)"), 17, R"("tokens_total":"x")");
    records.push_back(parsed(bad_tokens));
    const std::vector<azri::ai::RecordError> errors = azri::ai::record_errors(records);
    REQUIRE((errors.size() == 3));
    CHECK((errors[0].reason == "record is not an object"));
    CHECK((errors[1].reason == "unknown arm 'rust'"));
    CHECK((errors[2].reason == "field 'tokens_total' must be a non-negative integer"));
}

TEST_CASE("the report lists unusable records and leaves them out of the tables") {
    std::vector<Json> records;
    records.push_back(parsed(record_text("m", "python", "t0", true, 0, 10)));
    records.push_back(parsed(record_text("m", "python", "t0", true, 0, 10)));
    const std::string report = azri::ai::render_report(records);
    CHECK(has(report, "1 usable runs of 2 records"));
    CHECK(has(report, "- record 2: duplicate key 'm/python/t0'"));
    CHECK(has(report, "| m | python | 1 |"));
}

// azri-skel is opt-in. A records file without it must print exactly what the report
// printed before the arm existed: the same three pairs, the same two diagnostics
// sections and the same gate, and no mention of azri-skel.
TEST_CASE("a report without azri-skel records is the report of the four arms") {
    const std::string empty =
        "# AZRI AI benchmark report\n"
        "\n"
        "0 usable runs of 0 records. A rate over fewer than 20 runs is not reported; intervals "
        "are Wilson 95%.\n"
        "\n"
        "## All tasks\n"
        "\n"
        "No runs.\n"
        "\n"
        "## Brownfield tasks\n"
        "\n"
        "No runs.\n"
        "\n"
        "## Greenfield tasks\n"
        "\n"
        "No runs.\n"
        "\n"
        "## Pairs\n"
        "\n"
        "First-pass counts on the tasks both arms ran. `azri-mcp vs azri-text` is the tool "
        "effect and `azri-text vs python` the language effect.\n"
        "\n"
        "No runs.\n"
        "\n"
        "## Diagnostics\n"
        "\n"
        "### azri-text\n"
        "\n"
        "No diagnostics.\n"
        "\n"
        "### azri-mcp\n"
        "\n"
        "No diagnostics.\n"
        "\n"
        "## Stop gate\n"
        "\n"
        "ahead 0 of 0, parity 0 of 0, behind 0 of 0\n"
        "\n"
        "stop gate: not decided (n < 20)\n";
    CHECK(azri::ai::render_report({}) == empty);

    std::vector<Json> records;
    for (const char* arm : {"python", "azri-text", "azri-mcp"}) {
        records.push_back(parsed(record_text("m", arm, "t0", true, 0, 100)));
    }
    const std::string report = azri::ai::render_report(records);
    CHECK_FALSE(has(report, "azri-skel"));
    CHECK_FALSE(has(report, "template effect"));
    const std::size_t pairs_at = report.find("## Pairs");
    REQUIRE((pairs_at != std::string::npos));
    const std::string expected_tail =
        "## Pairs\n"
        "\n"
        "First-pass counts on the tasks both arms ran. `azri-mcp vs azri-text` is the tool "
        "effect and `azri-text vs python` the language effect.\n"
        "\n"
        "### m\n"
        "\n"
        "| pair | common tasks | both | only first | only second | neither |\n"
        "|---|---|---|---|---|---|\n"
        "| azri-mcp vs python | 1 | 1 | 0 | 0 | 0 |\n"
        "| azri-mcp vs azri-text | 1 | 1 | 0 | 0 | 0 |\n"
        "| azri-text vs python | 1 | 1 | 0 | 0 | 0 |\n"
        "\n"
        "## Diagnostics\n"
        "\n"
        "### azri-text\n"
        "\n"
        "No diagnostics.\n"
        "\n"
        "### azri-mcp\n"
        "\n"
        "No diagnostics.\n"
        "\n"
        "## Stop gate\n"
        "\n"
        "### m\n"
        "\n"
        "azri-mcp vs python: n=1 vs 1 (< 20, not reported)\n"
        "\n"
        "ahead 0 of 0, parity 0 of 0, behind 0 of 0\n"
        "\n"
        "stop gate: not decided (n < 20)\n";
    CHECK(report.substr(pairs_at) == expected_tail);
}

TEST_CASE("the report shows azri-skel as the fifth arm and the pair azri-skel vs azri-mcp") {
    std::vector<Json> records;
    for (const char* arm : {"python", "cpp", "azri-text", "azri-mcp"}) {
        records.push_back(parsed(record_text("m", arm, "t0", true, 0, 100)));
    }
    const std::string before = azri::ai::render_report(records);
    // The skeleton run failed first time (one repair round) and met AZ-H0001 twice.
    records.push_back(parsed(record_text("m", "azri-skel", "t0", false, 1, 100, "brownfield",
                                         R"({"AZ-H0001":2})")));
    CHECK(azri::ai::record_errors(records).empty());
    const std::string report = azri::ai::render_report(records);
    CHECK(has(report, "5 usable runs of 5 records."));

    // Table rows: azri-skel comes after azri-mcp.
    const std::size_t mcp_row = report.find("| m | azri-mcp | 1 |");
    const std::size_t skel_row = report.find("| m | azri-skel | 1 |");
    REQUIRE((mcp_row != std::string::npos));
    REQUIRE((skel_row != std::string::npos));
    CHECK((mcp_row < skel_row));

    // Pairs: the three old rows, then the template effect (skel first, mcp second).
    CHECK(has(report, " `azri-skel vs azri-mcp` is the template effect.\n\n### m\n"));
    CHECK(has(report, "| azri-text vs python | 1 | 1 | 0 | 0 | 0 |\n"
                      "| azri-skel vs azri-mcp | 1 | 0 | 0 | 1 | 0 |\n\n"));

    // Diagnostics: azri-skel after azri-mcp, with its own counts.
    const std::size_t diag = report.find("## Diagnostics");
    REQUIRE((diag != std::string::npos));
    const std::string diagnostics = report.substr(diag);
    CHECK((diagnostics.find("### azri-mcp") < diagnostics.find("### azri-skel")));
    CHECK(has(diagnostics, "### azri-skel\n\n| code | count | runs |\n|---|---|---|\n| AZ-H0001 | 2 | 1 |\n"));

    // The stop gate is azri-mcp vs python and does not change.
    const std::size_t gate = report.find("## Stop gate");
    const std::size_t gate_before = before.find("## Stop gate");
    REQUIRE((gate != std::string::npos));
    REQUIRE((gate_before != std::string::npos));
    CHECK(report.substr(gate) == before.substr(gate_before));
}

// azri-compact is opt-in like azri-skel: records files without it print what they printed
// before (the four-arm report and the azri-skel report), with no mention of the arm.
TEST_CASE("a report without azri-compact records does not mention the arm") {
    std::vector<Json> records;
    for (const char* arm : {"python", "cpp", "azri-text", "azri-mcp", "azri-skel"}) {
        records.push_back(parsed(record_text("m", arm, "t0", true, 0, 100)));
    }
    const std::string report = azri::ai::render_report(records);
    CHECK_FALSE(has(report, "azri-compact"));
    CHECK_FALSE(has(report, "reference effect"));
    CHECK(has(report, "| azri-skel vs azri-mcp | 1 | 1 | 0 | 0 | 0 |\n\n"));
}

TEST_CASE("the report lists azri-compact after azri-skel and adds the pair azri-compact vs azri-text") {
    std::vector<Json> records;
    for (const char* arm : {"python", "cpp", "azri-text", "azri-mcp", "azri-skel"}) {
        records.push_back(parsed(record_text("m", arm, "t0", true, 0, 100)));
    }
    // The compact run failed first time (one repair round) and met AZ-T0001 three times.
    records.push_back(parsed(record_text("m", "azri-compact", "t0", false, 1, 100, "brownfield",
                                         R"({"AZ-T0001":3})")));
    CHECK(azri::ai::record_errors(records).empty());
    const std::string report = azri::ai::render_report(records);
    CHECK(has(report, "6 usable runs of 6 records."));

    // Table rows: azri-compact comes after azri-skel.
    const std::size_t skel_row = report.find("| m | azri-skel | 1 |");
    const std::size_t compact_row = report.find("| m | azri-compact | 1 |");
    REQUIRE((skel_row != std::string::npos));
    REQUIRE((compact_row != std::string::npos));
    CHECK((skel_row < compact_row));

    // Pairs: the template effect, then the reference effect (compact first, text second).
    CHECK(has(report, " `azri-skel vs azri-mcp` is the template effect."
                      " `azri-compact vs azri-text` is the reference effect.\n\n### m\n"));
    CHECK(has(report, "| azri-skel vs azri-mcp | 1 | 1 | 0 | 0 | 0 |\n"
                      "| azri-compact vs azri-text | 1 | 0 | 0 | 1 | 0 |\n\n"));

    // Diagnostics: azri-compact after azri-skel, with its own counts.
    const std::size_t diag = report.find("## Diagnostics");
    REQUIRE((diag != std::string::npos));
    const std::string diagnostics = report.substr(diag);
    CHECK((diagnostics.find("### azri-skel") < diagnostics.find("### azri-compact")));
    CHECK(has(diagnostics,
              "### azri-compact\n\n| code | count | runs |\n|---|---|---|\n| AZ-T0001 | 3 | 1 |\n"));

    // Alone (no azri-skel records): the reference effect and no template effect.
    std::vector<Json> alone;
    for (const char* arm : {"python", "azri-text", "azri-mcp"}) {
        alone.push_back(parsed(record_text("m", arm, "t0", true, 0, 100)));
    }
    alone.push_back(parsed(record_text("m", "azri-compact", "t0", true, 0, 100)));
    const std::string alone_report = azri::ai::render_report(alone);
    CHECK(has(alone_report, "the language effect. `azri-compact vs azri-text` is the reference "
                            "effect.\n\n### m\n"));
    CHECK_FALSE(has(alone_report, "template effect"));
    CHECK(has(alone_report, "| azri-text vs python | 1 | 1 | 0 | 0 | 0 |\n"
                            "| azri-compact vs azri-text | 1 | 1 | 0 | 0 | 0 |\n\n"));

    // The stop gate is azri-mcp vs python and does not change.
    const std::string without = azri::ai::render_report(
        std::vector<Json>(records.begin(), records.end() - 1));
    CHECK(report.substr(report.find("## Stop gate")) == without.substr(without.find("## Stop gate")));
}

namespace {

// A chain step's record (`run --chains`): the run record of task `<chain>-<step>` plus
// chain, step, after_reset (false) and carried_failed (`carried`, a JSON array).
std::string chain_record(const std::string& model, const std::string& arm, const std::string& chain,
                         int step, bool first_pass, int repair, int tokens,
                         const std::string& carried = "[]") {
    std::string text = record_text(model, arm, chain + "-" + std::to_string(step), first_pass, repair,
                                   tokens);
    text.pop_back();  // the closing brace
    return text + R"(,"chain":")" + chain + R"(","step":)" + std::to_string(step) +
           R"(,"after_reset":false,"carried_failed":)" + carried + "}";
}

// Two chains of three steps for python and azri-text: python is green on steps 1-3 of c1
// and on step 1 of c2 (which then has a regression); azri-text is green everywhere.
std::vector<Json> two_chain_records() {
    std::vector<Json> records;
    //                                 model arm chain step first-pass repair tokens
    const std::vector<std::string> lines{
        chain_record("m", "python", "c1", 1, true, 0, 100),
        chain_record("m", "python", "c1", 2, true, 0, 100),
        chain_record("m", "python", "c1", 3, false, 1, 100),
        chain_record("m", "python", "c2", 1, true, 0, 100),
        chain_record("m", "python", "c2", 2, false, 4, 100, R"(["x"])"),
        chain_record("m", "python", "c2", 3, false, 4, 100),
        chain_record("m", "azri-text", "c1", 1, true, 0, 300),
        chain_record("m", "azri-text", "c1", 2, false, 1, 300),
        chain_record("m", "azri-text", "c1", 3, false, 1, 300),
        chain_record("m", "azri-text", "c2", 1, true, 0, 300),
        chain_record("m", "azri-text", "c2", 2, true, 0, 300),
        chain_record("m", "azri-text", "c2", 3, false, 1, 300)};
    for (const std::string& line : lines) {
        records.push_back(parsed(line));
    }
    return records;
}

}  // namespace

TEST_CASE("the report adds a chain section per model and arm between the diagnostics and the gate") {
    const std::vector<Json> records = two_chain_records();
    CHECK(azri::ai::record_errors(records).empty());
    const std::string report = azri::ai::render_report(records);
    const std::size_t diagnostics = report.find("## Diagnostics");
    const std::size_t chains = report.find("## Chains\n\n");
    const std::size_t gate = report.find("## Stop gate");
    REQUIRE((diagnostics != std::string::npos));
    REQUIRE((chains != std::string::npos));
    REQUIRE((gate != std::string::npos));
    CHECK((diagnostics < chains));
    CHECK((chains < gate));
    CHECK(report.ends_with("stop gate: not decided (n < 20)\n"));
    const std::string section = report.substr(chains, gate - chains);
    CHECK(has(section, "### m\n\n"));

    // Steps green / total, mean horizon (3 and 1 steps green in a row), carried_failed steps.
    CHECK(has(section, "| arm | units | steps green | mean horizon | steps with carried_failed |\n"
                       "|---|---|---|---|---|\n"
                       "| python | 2 | 4/6 | 2.00 | 1/6 |\n"
                       "| azri-text | 2 | 6/6 | 3.00 | 0/6 |\n"));
    // First-pass and green by step index (k/n over the steps at the index), then tokens
    // per green step: the tokens of every step at the index over its green steps.
    CHECK(has(section, "First-pass by step index, k/n:\n\n| arm | 1 | 2 | 3 |\n|---|---|---|---|\n"
                       "| python | 2/2 | 1/2 | 0/2 |\n| azri-text | 2/2 | 1/2 | 0/2 |\n"));
    CHECK(has(section, "Green by step index, k/n:\n\n| arm | 1 | 2 | 3 |\n|---|---|---|---|\n"
                       "| python | 2/2 | 1/2 | 1/2 |\n| azri-text | 2/2 | 2/2 | 2/2 |\n"));
    CHECK(has(section, "Tokens per green step by step index:\n\n| arm | 1 | 2 | 3 |\n|---|---|---|---|\n"
                       "| python | 100 | 200 | 200 |\n| azri-text | 300 | 300 | 300 |\n"));
    // The pairs on per-step first-pass: counts on the common steps, then each arm's rate
    // (fewer than 20 steps: not reported). There is no azri-mcp run.
    CHECK(has(section, "| azri-text vs python | 6 | 2 | 1 | 1 | 2 | n=6 (< 20, not reported) | "
                       "n=6 (< 20, not reported) |\n"
                       "| azri-mcp vs python | 0 | 0 | 0 | 0 | 0 | n=0 (< 20, not reported) | "
                       "n=6 (< 20, not reported) |\n"));
    // The chain steps are brownfield runs of the tables above, and the gate is unchanged.
    CHECK(has(report, "12 usable runs of 12 records."));
    CHECK(has(report, "| m | python | 6 |"));
    CHECK(has(report, "azri-mcp vs python: n=0 vs 6 (< 20, not reported)"));
}

TEST_CASE("the chain pairs use the Wilson cell once an arm has 20 steps") {
    std::vector<Json> records;
    for (int index = 0; index < 20; ++index) {
        const std::string chain = "k" + std::to_string(index);
        records.push_back(parsed(chain_record("m", "python", chain, 1, index < 10, index < 10 ? 0 : 1, 10)));
        records.push_back(
            parsed(chain_record("m", "azri-text", chain, 1, index < 19, index < 19 ? 0 : 1, 10)));
    }
    const std::string report = azri::ai::render_report(records);
    CHECK(has(report, "| azri-text vs python | 20 | 10 | 9 | 0 | 1 | "
                      "19/20 = 0.9500 [0.7639, 0.9911] | 10/20 = 0.5000 [0.2993, 0.7007] |\n"));
    // 20 chains of one step: every unit has horizon 1.
    CHECK(has(report, "| python | 20 | 20/20 | 1.00 | 0/20 |\n"));
}

TEST_CASE("without chain records the report has no chain section") {
    std::vector<Json> records;
    for (const char* arm : {"python", "azri-text", "azri-mcp"}) {
        records.push_back(parsed(record_text("m", arm, "t0", true, 0, 100)));
    }
    const std::string report = azri::ai::render_report(records);
    CHECK_FALSE(has(report, "Chains"));
    CHECK_FALSE(has(report, "carried_failed"));
    CHECK_FALSE(has(azri::ai::render_report({}), "Chains"));
    // The Diagnostics section is followed by the gate and nothing else.
    const std::size_t diagnostics = report.find("## Diagnostics");
    REQUIRE((diagnostics != std::string::npos));
    CHECK(has(report.substr(diagnostics),
              "### azri-mcp\n\nNo diagnostics.\n\n## Stop gate\n\n### m\n\n"));
    // A record that has no chain fields stays valid beside chain records.
    std::vector<Json> mixed = two_chain_records();
    mixed.push_back(parsed(record_text("m", "python", "t0", true, 0, 100)));
    CHECK(azri::ai::record_errors(mixed).empty());
    CHECK(has(azri::ai::render_report(mixed), "13 usable runs of 13 records."));
}

TEST_CASE("chain fields that are present must be well formed") {
    std::vector<Json> records;
    std::string bad_step = chain_record("m", "python", "c", 1, true, 0, 10);
    bad_step.replace(bad_step.find(R"("step":1)"), 8, R"("step":"x")");
    records.push_back(parsed(bad_step));
    std::string no_reset = chain_record("m", "python", "c", 2, true, 0, 10);
    const std::string reset = R"(,"after_reset":false)";
    no_reset.replace(no_reset.find(reset), reset.size(), "");
    records.push_back(parsed(no_reset));
    std::string bad_carried = chain_record("m", "python", "c", 3, true, 0, 10, R"([1])");
    records.push_back(parsed(bad_carried));
    const std::vector<azri::ai::RecordError> errors = azri::ai::record_errors(records);
    REQUIRE((errors.size() == 3));
    CHECK((errors[0].reason == "field 'step' must be a non-negative integer"));
    CHECK((errors[1].reason == "field 'after_reset' must be a boolean"));
    CHECK((errors[2].reason == "field 'carried_failed' must be an array of strings"));
    const azri::ai::ParsedRecords good =
        azri::ai::parse_records(chain_record("m", "python", "c", 1, true, 0, 10) + "\n");
    CHECK(good.errors.empty());
    CHECK((good.records.size() == 1));
}

namespace {

std::string replace_once(std::string text, const std::string& from, const std::string& to) {
    const std::size_t at = text.find(from);
    REQUIRE((at != std::string::npos));
    return text.replace(at, from.size(), to);
}

// One round: `P<s>` passes all 4 hidden cases, `H<s>` builds and passes 3, `B<s>` does not
// build; <s> is the seconds.
std::string round_text(const std::string& code) {
    const int passed = code[0] == 'P' ? 4 : (code[0] == 'H' ? 3 : 0);
    return R"({"round":1,"seconds":)" + code.substr(1) + R"(,"build_ok":)" +
           (code[0] == 'B' ? "false" : "true") + R"(,"passed":)" + std::to_string(passed) +
           R"(,"total":4})";
}

// A chain step of model m with the given rounds, category, green flag and after_reset.
std::string step_record(const std::string& arm, const std::string& chain, int step,
                        const std::vector<std::string>& rounds, const std::string& category,
                        bool green, bool after_reset, const std::string& carried = "[]") {
    std::string list = "[";
    for (std::size_t index = 0; index < rounds.size(); ++index) {
        list += (index == 0 ? "" : ",") + round_text(rounds[index]);
    }
    std::string text =
        with_rounds(chain_record("m", arm, chain, step, false, green ? 0 : 4, 100, carried), list + "]");
    text = replace_once(text, R"("category":"bugfix")", R"("category":")" + category + "\"");
    return after_reset ? replace_once(text, R"("after_reset":false)", R"("after_reset":true)") : text;
}

// python and azri-text over chains c1 and c2 of 3 steps. python c1 is finished (a build
// failure at step 2, a bugfix); python c2 never turns step 2 green (a carried failure) and
// step 3 follows a reset. azri-text c1 is finished; azri-text c2 stops after step 2
// (unfinished) and its step 1, a bugfix, failed to build in round 1.
std::vector<Json> measure_records() {
    const std::vector<std::string> lines{
        step_record("python", "c1", 1, {"P10.0"}, "feature", true, false),
        step_record("python", "c1", 2, {"B20.0", "H30.0", "P40.0"}, "bugfix", true, false),
        step_record("python", "c1", 3, {"P5.0"}, "feature", true, false),
        step_record("python", "c2", 1, {"P8.0"}, "feature", true, false),
        step_record("python", "c2", 2, {"H12.0", "H14.0", "H16.0"}, "feature", false, false, R"(["x"])"),
        step_record("python", "c2", 3, {"P6.0"}, "feature", true, true),
        step_record("azri-text", "c1", 1, {"P9.0"}, "feature", true, false),
        step_record("azri-text", "c1", 2, {"P11.0"}, "feature", true, false),
        step_record("azri-text", "c1", 3, {"H13.0", "P15.0"}, "feature", true, false),
        step_record("azri-text", "c2", 1, {"B10.0", "P20.0"}, "bugfix", true, false),
        step_record("azri-text", "c2", 2, {"P12.0"}, "feature", true, false)};
    std::vector<Json> records;
    for (const std::string& line : lines) {
        records.push_back(parsed(line));
    }
    return records;
}

}  // namespace

TEST_CASE("the chain section reports the five deciding measures per arm, from the rounds") {
    const std::vector<Json> records = measure_records();
    CHECK(azri::ai::record_errors(records).empty());
    const std::string report = azri::ai::render_report(records);
    const std::size_t chains = report.find("## Chains\n\n");
    REQUIRE((chains != std::string::npos));
    const std::string section = report.substr(chains, report.find("## Stop gate") - chains);
    // Repeated repairs: units, repair rounds (rounds after round 1) in total and per unit,
    // then the sum over the steps at each index / the steps at that index.
    CHECK(has(section, "Repeated repairs:\n\n| arm | units | repair rounds | repair rounds per unit |\n"
                       "|---|---|---|---|\n| python | 2 | 4 | 2.00 |\n| azri-text | 2 | 2 | 1.00 |\n\n"));
    CHECK(has(section, "Repair rounds by step index, summed repair rounds / steps:\n\n"
                       "| arm | 1 | 2 | 3 |\n|---|---|---|---|\n"
                       "| python | 0/2 | 4/2 | 0/2 |\n| azri-text | 1/2 | 0/2 | 1/1 |\n\n"));
    // Time: python finishes both units (105 and 56 s); azri-text finishes c1 (48 s), and c2
    // (42 s) stops after step 2 of 3.
    CHECK(has(section, "Time:\n\n| arm | finished units | median finished-unit seconds | "
                       "median all-unit seconds |\n|---|---|---|---|\n"
                       "| python | 2/2 | 80.5 | 80.5 |\n| azri-text | 1/2 | 48.0 | 45.0 |\n\n"));
    // Logic-bug surface: built-but-hidden-failed rounds over all rounds, carried_failed and
    // after_reset steps over all steps.
    CHECK(has(section, "Logic-bug surface:\n\n| arm | rounds built, hidden case failed | "
                       "steps with carried_failed | steps after reset |\n|---|---|---|---|\n"
                       "| python | 4/10 | 1/6 | 1/6 |\n| azri-text | 1/7 | 0/5 | 0/5 |\n\n"));
    // Finding a bug: python step c1-2 (2 repairs, 70 s, green) and c2-2 (2, 30 s, never
    // green); azri-text c1-3 (1, 15 s) and c2-1 (1, 20 s). Then the bugfix steps only.
    CHECK(has(section, "Finding a bug, steps whose round 1 failed:\n\n| arm | steps | "
                       "median repair rounds | median seconds | never green |\n|---|---|---|---|---|\n"
                       "| python | 2 | 2.0 | 50.0 | 1/2 |\n| azri-text | 2 | 1.0 | 17.5 | 0/2 |\n\n"));
    CHECK(has(section, "Finding a bug, bugfix steps only:\n\n| arm | steps | "
                       "median repair rounds | median seconds | never green |\n|---|---|---|---|---|\n"
                       "| python | 1 | 2.0 | 70.0 | 0/1 |\n| azri-text | 1 | 1.0 | 20.0 | 0/1 |\n\n"));
    // Stage 4: rounds whose build failed, rounds built but failing a hidden case, steps with
    // a failing carried case.
    CHECK(has(section, "Stage 4 (escaped):\n\n| arm | rounds build failed | "
                       "rounds built, hidden case failed | steps carried case failed |\n|---|---|---|---|\n"
                       "| python | 1/10 | 4/10 | 1/6 |\n| azri-text | 1/7 | 1/7 | 0/5 |\n\n"));
    // The pairs against cpp follow the pairs against python; there is no cpp run.
    CHECK(has(section, "| azri-mcp vs python | 0 | 0 | 0 | 0 | 0 | n=0 (< 20, not reported) | "
                       "n=6 (< 20, not reported) |\n"
                       "| azri-text vs cpp | 0 | 0 | 0 | 0 | 0 | n=5 (< 20, not reported) | "
                       "n=0 (< 20, not reported) |\n"
                       "| azri-mcp vs cpp | 0 | 0 | 0 | 0 | 0 | n=0 (< 20, not reported) | "
                       "n=0 (< 20, not reported) |\n"));
}

TEST_CASE("a chain record needs seconds, build_ok, passed and total per round, and a category") {
    const std::string good = step_record("python", "c", 1, {"H1.5", "P2.5"}, "feature", true, false);
    CHECK(azri::ai::record_errors({parsed(good)}).empty());
    // A record that is no chain step is read as before, whatever its rounds hold.
    CHECK(azri::ai::record_errors(
              {parsed(with_rounds(record_text("m", "python", "t", true, 0, 1), R"([{"round":1}])"))})
              .empty());
    const std::vector<std::pair<std::string, std::string>> broken{
        {R"("seconds":1.5)", "round 1: field 'seconds' must be a non-negative number"},
        {R"("build_ok":true)", "round 1: field 'build_ok' must be a boolean"},
        {R"("passed":3)", "round 1: field 'passed' must be a non-negative integer"},
        {R"("total":4)", "round 1: field 'total' must be a non-negative integer"},
        {R"("category":"feature")", "field 'category' must be a string"}};
    for (const auto& [part, reason] : broken) {
        // Rename the key, so that the record lacks the field.
        const std::string text = replace_once(good, part, "\"x" + part.substr(1));
        const std::vector<azri::ai::RecordError> errors = azri::ai::record_errors({parsed(text)});
        REQUIRE_MESSAGE((errors.size() == 1), part);
        CHECK_MESSAGE((errors[0].reason == reason), part);
    }
    // `rounds` itself must be an array of objects.
    const std::string base = chain_record("m", "python", "c", 1, true, 0, 1);
    const std::vector<azri::ai::RecordError> text_rounds =
        azri::ai::record_errors({parsed(with_rounds(base, R"("x")"))});
    REQUIRE((text_rounds.size() == 1));
    CHECK((text_rounds[0].reason == "field 'rounds' must be an array"));
    const std::vector<azri::ai::RecordError> text_round =
        azri::ai::record_errors({parsed(with_rounds(base, R"(["x"])"))});
    REQUIRE((text_round.size() == 1));
    CHECK((text_round[0].reason == "round 1: field 'rounds' must be an array of objects"));
}

TEST_CASE("every committed runs.jsonl parses without a record error and renders") {
    const std::filesystem::path results =
        std::filesystem::path(AZRI_SOURCE_DIR) / "bench" / "ai" / "results";
    std::vector<std::filesystem::path> files;
    for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(results)) {
        const std::filesystem::path runs = entry.path() / "runs.jsonl";
        if (entry.is_directory() && std::filesystem::is_regular_file(runs)) {
            files.push_back(runs);
        }
    }
    std::sort(files.begin(), files.end());
    REQUIRE_MESSAGE(!files.empty(), "no bench/ai/results/*/runs.jsonl found");
    for (const std::filesystem::path& file : files) {
        std::ifstream in(file, std::ios::binary);
        REQUIRE_MESSAGE(in.good(), file.string());
        std::ostringstream text;
        text << in.rdbuf();
        const azri::ai::ParsedRecords result = azri::ai::parse_records(text.str());
        INFO(file.string());
        CHECK(result.errors.empty());
        CHECK_FALSE(result.records.empty());
        const std::string report = azri::ai::render_report(result.records);
        CHECK(has(report, "## "));
        CHECK(has(report, "usable runs of"));
        for (const Json& record : result.records) {
            const Json* arm = record.find("arm");
            REQUIRE(arm != nullptr);
            const std::optional<std::string_view> name = arm->as_string();
            REQUIRE(name.has_value());
            if (*name == "azri-named-all" || *name == "azri-optional-names") {
                CHECK_MESSAGE(has(report, *name), *name);
            }
        }
    }
}

TEST_CASE("the report names the retired arms after the live ones") {
    std::vector<Json> records;
    add_runs(records, "m", "azri-optional-names", 2, 1, 0, 10);
    add_runs(records, "m", "azri-named-all", 2, 1, 0, 10);
    add_runs(records, "m", "azri-text", 2, 1, 0, 10);
    const std::string report = azri::ai::render_report(records);
    const std::size_t text = report.find("| m | azri-text |");
    const std::size_t named = report.find("| m | azri-named-all |");
    const std::size_t optional = report.find("| m | azri-optional-names |");
    REQUIRE(text != std::string::npos);
    REQUIRE(named != std::string::npos);
    REQUIRE(optional != std::string::npos);
    CHECK(text < named);
    CHECK(named < optional);
}
