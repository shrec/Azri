// The run record of the AI benchmark (driver.hpp): its JSON line, fields in the
// plan's order (Docs/measurements/2026-12-07-p3.md, section Run record). A chain
// step's record (RunRecord::chain) adds four fields after `diagnostics`.

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>

#include "azri/json.hpp"
#include "driver.hpp"

namespace azri::ai {

namespace {

std::string fixed(double value, int decimals) {
    std::array<char, 64> buffer{};
    const int length =
        std::snprintf(buffer.data(), buffer.size(), "%.*f", decimals, value < 0.0 ? 0.0 : value);
    return std::string(buffer.data(), length > 0 ? static_cast<std::size_t>(length) : 0U);
}

Json count_json(std::size_t value) {
    return Json::make_int(static_cast<std::int64_t>(value));
}

Json round_json(const RoundRecord& round) {
    Json failed = Json::make_array();
    for (const std::string& name : round.failed) {
        failed.push_back(Json::make_string(name));
    }
    Json out = Json::make_object();
    out.set("round", count_json(round.round));
    out.set("input", Json::make_int(round.usage.input));
    out.set("cache_creation", Json::make_int(round.usage.cache_creation));
    out.set("cache_read", Json::make_int(round.usage.cache_read));
    out.set("output", Json::make_int(round.usage.output));
    out.set("turns", Json::make_int(round.usage.turns));
    out.set("seconds", Json::make_number_text(fixed(round.seconds, 3)));
    out.set("build_ok", Json::make_bool(round.build_ok));
    out.set("passed", count_json(round.passed));
    out.set("total", count_json(round.total));
    out.set("failed", std::move(failed));
    out.set("self_tests", Json::make_int(round.self_tests));
    out.set("denials", Json::make_int(round.denials));
    if (round.suite_counts) {  // a round of a suite step (`run --suites`) only
        const SuiteCounts& counts = *round.suite_counts;
        Json suite = Json::make_object();
        suite.set("passed", count_json(counts.passed));
        suite.set("total", count_json(counts.total));
        suite.set("core_passed", count_json(counts.core_passed));
        suite.set("core_total", count_json(counts.core_total));
        suite.set("carried_passed", count_json(counts.carried_passed));
        suite.set("carried_total", count_json(counts.carried_total));
        suite.set("skipped", count_json(counts.skipped));
        out.set("suite_counts", std::move(suite));
    }
    return out;
}

}  // namespace

std::string record_json(const RunRecord& record) {
    const RunTotals totals = run_totals(record);
    Json rounds = Json::make_array();
    for (const RoundRecord& round : record.rounds) {
        rounds.push_back(round_json(round));
    }
    Json diagnostics = Json::make_object();
    for (const auto& [code, count] : record.diagnostics) {
        diagnostics.set(code, Json::make_int(count));
    }
    Json out = Json::make_object();
    out.set("key", Json::make_string(record.key));
    out.set("label", Json::make_string(record.label));
    out.set("task", Json::make_string(record.task));
    out.set("kind", Json::make_string(record.kind));
    out.set("category", Json::make_string(record.category));
    out.set("project", record.project ? Json::make_string(*record.project) : Json::make_null());
    out.set("arm", Json::make_string(std::string(arm_name(record.arm))));
    out.set("model", Json::make_string(record.model));
    out.set("seed", Json::make_number_text(std::to_string(record.seed)));
    out.set("order", count_json(record.order));
    out.set("started", Json::make_string(record.started));
    out.set("status", Json::make_string(record.status));
    out.set("error", Json::make_string(record.error));
    out.set("reference_bytes",
            record.reference_bytes ? count_json(*record.reference_bytes) : Json::make_null());
    out.set("rounds", std::move(rounds));
    out.set("first_pass", Json::make_bool(totals.first_pass));
    out.set("first_build_ok", Json::make_bool(totals.first_build_ok));
    out.set("green", Json::make_bool(totals.green));
    out.set("repair_rounds", count_json(totals.repair_rounds));
    out.set("tokens_input", Json::make_int(totals.tokens_input));
    out.set("tokens_output", Json::make_int(totals.tokens_output));
    out.set("tokens_total", Json::make_int(totals.tokens_total));
    out.set("seconds", Json::make_number_text(fixed(record.seconds, 3)));
    out.set("diagnostics", std::move(diagnostics));
    if (record.chain) {
        Json carried = Json::make_array();
        for (const std::string& name : record.chain->carried_failed) {
            carried.push_back(Json::make_string(name));
        }
        out.set("chain", Json::make_string(record.chain->chain));
        out.set("step", count_json(record.chain->step));
        out.set("after_reset", Json::make_bool(record.chain->after_reset));
        out.set("carried_failed", std::move(carried));
    }
    if (record.program_lines) {
        out.set("program_lines", count_json(*record.program_lines));
    }
    return to_json(out);
}

}  // namespace azri::ai
