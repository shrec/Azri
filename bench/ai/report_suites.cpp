// The report section `## Suites` (report_suites.hpp): the steps of `run --suites` per model,
// arm and suite, and their totals. report.cpp adds it after the chain section.

#include "report_suites.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <tuple>

#include "driver.hpp"
#include "report.hpp"
#include "report_format.hpp"
#include "suite_run.hpp"

namespace azri::ai {

namespace {

constexpr std::array<std::string_view, 7> count_keys{
    "passed", "total", "core_passed", "core_total", "carried_passed", "carried_total", "skipped"};

std::string text_field(const Json& object, std::string_view key) {
    const Json* value = object.find(key);
    const std::optional<std::string_view> text =
        value == nullptr ? std::optional<std::string_view>() : value->as_string();
    return std::string(text.value_or(""));
}

std::int64_t count_field(const Json& object, std::string_view key) {
    const Json* value = object.find(key);
    const std::optional<std::int64_t> count =
        value == nullptr ? std::optional<std::int64_t>() : value->as_int64();
    return count && *count > 0 ? *count : 0;
}

bool flag_field(const Json& object, std::string_view key) {
    const Json* value = object.find(key);
    return value != nullptr && value->as_bool().value_or(false);
}

std::int64_t array_size(const Json& object, std::string_view key) {
    const Json* value = object.find(key);
    return value == nullptr ? 0 : static_cast<std::int64_t>(value->items().size());
}

// What the section reads of one step's record; the counts are the last round's.
struct StepRow {
    std::string status;
    bool green = false;  // status `ok` and green
    std::int64_t repair_rounds = 0;
    bool first_pass = false;
    bool after_reset = false;
    std::int64_t passed = 0, total = 0, core_passed = 0, core_total = 0;
    std::int64_t carried_failed = 0, sanitizer_failed = 0;
};

StepRow read_step(const Json& record) {
    StepRow row;
    row.status = text_field(record, "status");
    row.green = flag_field(record, "green") && row.status == "ok";
    row.repair_rounds = count_field(record, "repair_rounds");
    row.first_pass = flag_field(record, "first_pass");
    row.after_reset = flag_field(record, "after_reset");
    row.carried_failed = array_size(record, "carried_failed");
    const Json* rounds = record.find("rounds");
    if (rounds != nullptr && !rounds->items().empty()) {
        const Json& last = rounds->items().back();
        row.passed = count_field(last, "passed");
        row.total = count_field(last, "total");
        if (const Json* counts = last.find("suite_counts")) {
            row.core_passed = count_field(*counts, "core_passed");
            row.core_total = count_field(*counts, "core_total");
        }
        row.sanitizer_failed = array_size(last, "sanitizer_failed");
    }
    return row;
}

// (model, rank of the arm in the order of Arm, arm name, suite): the report's order.
using UnitKey = std::tuple<std::string, std::size_t, std::string, std::string>;
using Units = std::map<UnitKey, std::map<std::int64_t, StepRow>>;

std::string yes_no(bool value) {
    return value ? "yes" : "no";
}

std::string step_line(const UnitKey& key, std::int64_t step, const StepRow& row) {
    using report_text::count_text;
    using report_text::fraction_cell;
    return "| " + std::get<0>(key) + " | " + std::get<2>(key) + " | " + std::get<3>(key) + " | " +
           count_text(step) + " | " + row.status + " | " + yes_no(row.green) + " | " +
           (row.green ? count_text(row.repair_rounds + 1) : std::string("-")) + " | " +
           yes_no(row.first_pass) + " | " + fraction_cell(row.passed, row.total) + " | " +
           fraction_cell(row.core_passed, row.core_total) + " | " + count_text(row.carried_failed) +
           " | " + yes_no(row.after_reset) + " |\n";
}

std::string total_line(const UnitKey& key, const std::map<std::int64_t, StepRow>& steps) {
    using report_text::count_text;
    using report_text::fraction_cell;
    std::int64_t green = 0;
    std::int64_t repairs = 0;
    std::int64_t carried = 0;
    std::int64_t sanitizer = 0;
    for (const auto& [step, row] : steps) {
        green += row.green ? 1 : 0;
        repairs += row.green ? row.repair_rounds : static_cast<std::int64_t>(max_rounds);
        carried += row.carried_failed;
        sanitizer += row.sanitizer_failed;
    }
    const auto& [final_step, last] = *steps.rbegin();
    return "| " + std::get<0>(key) + " | " + std::get<2>(key) + " | " + std::get<3>(key) + " | " +
           count_text(static_cast<std::int64_t>(steps.size())) + " | " + count_text(green) + " | " +
           count_text(repairs) + " | " + count_text(carried) + " | " + count_text(sanitizer) +
           " | " + count_text(final_step) + " | " + fraction_cell(last.passed, last.total) + " | " +
           fraction_cell(last.core_passed, last.core_total) + " |\n";
}

}  // namespace

bool is_suite_record(const Json& record) {
    return record.find("chain") != nullptr && text_field(record, "category") == suite_category;
}

bool read_suite_fields(const Json& record, std::string& error) {
    const Json* rounds = record.find("rounds");
    if (rounds == nullptr) {
        return true;
    }
    for (const Json& round : rounds->items()) {
        const Json* counts = round.find("suite_counts");
        if (counts == nullptr) {
            continue;
        }
        bool valid = counts->is_object();
        for (const std::string_view key : count_keys) {
            const Json* value = valid ? counts->find(key) : nullptr;
            const std::optional<std::int64_t> count =
                value == nullptr ? std::optional<std::int64_t>() : value->as_int64();
            valid = count && *count >= 0;
        }
        if (!valid) {
            error = "field 'suite_counts' must be an object of non-negative integers passed, total, "
                    "core_passed, core_total, carried_passed, carried_total and skipped";
            return false;
        }
    }
    return true;
}

std::string render_suites(const std::vector<Json>& records) {
    std::set<std::size_t> unusable;
    for (const RecordError& error : record_errors(records)) {
        unusable.insert(error.index);
    }
    Units units;
    for (std::size_t index = 0; index < records.size(); ++index) {
        const Json& record = records[index];
        if (unusable.contains(index) || !is_suite_record(record)) {
            continue;
        }
        const std::string arm = text_field(record, "arm");
        const std::optional<Arm> parsed = parse_arm(arm);
        const std::size_t rank = parsed ? static_cast<std::size_t>(*parsed)
                                        : std::numeric_limits<std::size_t>::max();
        const UnitKey key{text_field(record, "model"), rank, arm, text_field(record, "chain")};
        units[key][count_field(record, "step")] = read_step(record);
    }
    if (units.empty()) {
        return "";
    }
    std::string out =
        "## Suites\n\n"
        "The steps of `run --suites`, judged by the suite's pytest files of checkpoints 1..k. A "
        "step is green when its status is `ok` and some round passed every test (strict). "
        "strict and core are the passed tests of the step's last round over all its tests and "
        "over its unmarked (core) tests; `-` when that round ran no test (a failed build). "
        "carried_failed counts the failing tests of earlier checkpoints in the last round.\n\n"
        "| model | arm | suite | step | status | green | green round | first pass | strict | "
        "core | carried_failed | after_reset |\n"
        "|---|---|---|---|---|---|---|---|---|---|---|---|\n";
    for (const auto& [key, steps] : units) {
        for (const auto& [step, row] : steps) {
            out += step_line(key, step, row);
        }
    }
    out +=
        "\nTotals per model, arm and suite. repairs: green round - 1 per green step, 4 per step "
        "never green. carried_failed and sanitizer_failed: summed over the last round of each "
        "step. final strict and final core: the last round of the last recorded step.\n\n"
        "| model | arm | suite | steps | steps green | repairs | carried_failed | "
        "sanitizer_failed | final step | final strict | final core |\n"
        "|---|---|---|---|---|---|---|---|---|---|---|\n";
    for (const auto& [key, steps] : units) {
        out += total_line(key, steps);
    }
    return out + "\n";
}

}  // namespace azri::ai
