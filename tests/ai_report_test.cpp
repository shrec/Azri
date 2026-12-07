// Tests of the AI benchmark report (bench/ai/report.hpp): Wilson intervals,
// quartiles, the n < 20 rule, paired counts, the stop gate and the record reader.

#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>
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

// One model whose azri-mcp arm beats python on all three metrics (19/20 vs 10/20).
void add_winning_model(std::vector<Json>& records, const std::string& model) {
    add_runs(records, model, "azri-mcp", 20, 19, 0, 100);
    add_runs(records, model, "python", 20, 10, 1, 200);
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
    CHECK(has(report, "| 8 | n=8 (< 20, not reported) | - | n=8 (< 20, not reported) | 450 [200, 600] | 1.50 |"));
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

TEST_CASE("the stop gate passes when azri-mcp beats python for every model with n >= 20") {
    std::vector<Json> records;
    add_winning_model(records, "m1");
    add_winning_model(records, "m2");
    const std::string report = azri::ai::render_report(records);
    CHECK(has(report,
              "azri-mcp vs python: first-pass 0.9500 vs 0.5000, median tokens 100 vs 200, "
              "mean repair 0.00 vs 1.00: BEATS"));
    CHECK(has(report, "Wilson intervals overlap: no"));
    CHECK_FALSE(has(report, "DOES NOT BEAT"));
    CHECK(has(report, "\nstop gate: PASS\n"));
    CHECK(report.ends_with("stop gate: PASS\n"));
}

TEST_CASE("the stop gate fails when one model does not beat python on every metric") {
    std::vector<Json> records;
    add_winning_model(records, "m1");
    // m2 ties on median tokens, which is not strictly better.
    add_runs(records, "m2", "azri-mcp", 20, 19, 0, 200);
    add_runs(records, "m2", "python", 20, 10, 1, 200);
    const std::string report = azri::ai::render_report(records);
    CHECK(has(report, "median tokens 200 vs 200, mean repair 0.00 vs 1.00: DOES NOT BEAT"));
    CHECK(has(report, "mean repair 0.00 vs 1.00: BEATS"));
    CHECK(report.ends_with("stop gate: FAIL\n"));
}

TEST_CASE("the stop gate fails when python wins the first-pass rate") {
    std::vector<Json> records;
    add_runs(records, "m", "azri-mcp", 20, 10, 0, 100);
    add_runs(records, "m", "python", 20, 12, 1, 200);
    const std::string report = azri::ai::render_report(records);
    CHECK(has(report, "first-pass 0.5000 vs 0.6000"));
    CHECK(has(report, ": DOES NOT BEAT"));
    CHECK(has(report, "Wilson intervals overlap: yes"));
    CHECK(report.ends_with("stop gate: FAIL\n"));
}

TEST_CASE("the stop gate is not decided without a model that has n >= 20 in both arms") {
    std::vector<Json> records;
    add_runs(records, "m", "azri-mcp", 19, 19, 0, 100);
    add_runs(records, "m", "python", 20, 1, 1, 200);
    const std::string report = azri::ai::render_report(records);
    CHECK(has(report, "azri-mcp vs python: n=19 vs 20 (< 20, not reported)"));
    CHECK_FALSE(has(report, "BEATS"));
    CHECK(report.ends_with("stop gate: not decided (n < 20)\n"));
    CHECK(azri::ai::render_report({}).ends_with("stop gate: not decided (n < 20)\n"));
}

TEST_CASE("a model with n < 20 does not decide the gate when another model does") {
    std::vector<Json> records;
    add_winning_model(records, "m1");
    add_runs(records, "m2", "azri-mcp", 5, 0, 3, 900);
    add_runs(records, "m2", "python", 5, 5, 0, 10);
    CHECK(azri::ai::render_report(records).ends_with("stop gate: PASS\n"));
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
