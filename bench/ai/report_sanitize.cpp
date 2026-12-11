// The report section `## Sanitizer` (render_sanitizer of sanitize.hpp): the runs made
// with `--sanitize`, per model and arm. report.cpp adds it before the stop gate.

#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "driver.hpp"
#include "report.hpp"
#include "report_format.hpp"
#include "sanitize.hpp"

namespace azri::ai {

namespace {

struct SanitizerRow {
    std::int64_t runs = 0;
    std::int64_t failed_runs = 0;    // runs with a sanitizer failure in some round
    std::int64_t failed_rounds = 0;  // rounds with a sanitizer failure
    std::int64_t failed_cases = 0;   // sanitizer-failed cases over all rounds
};

// (model, rank of the arm in the order of Arm, arm name): the report's arm order.
using RowKey = std::tuple<std::string, std::size_t, std::string>;

std::string text_field(const Json& record, std::string_view key) {
    const Json* value = record.find(key);
    const std::optional<std::string_view> text =
        value == nullptr ? std::optional<std::string_view>() : value->as_string();
    return std::string(text.value_or(""));
}

void count_run(const Json& record, SanitizerRow& row) {
    ++row.runs;
    std::int64_t rounds_with_failure = 0;
    if (const Json* rounds = record.find("rounds")) {
        for (const Json& round : rounds->items()) {
            const Json* failed = round.find("sanitizer_failed");
            const std::size_t count = failed == nullptr ? 0 : failed->items().size();
            if (count > 0) {
                ++rounds_with_failure;
                row.failed_cases += static_cast<std::int64_t>(count);
            }
        }
    }
    row.failed_rounds += rounds_with_failure;
    row.failed_runs += rounds_with_failure > 0 ? 1 : 0;
}

}  // namespace

std::string render_sanitizer(const std::vector<Json>& records) {
    std::set<std::size_t> unusable;
    for (const RecordError& error : record_errors(records)) {
        unusable.insert(error.index);
    }
    std::map<RowKey, SanitizerRow> rows;
    for (std::size_t index = 0; index < records.size(); ++index) {
        const Json& record = records[index];
        if (unusable.contains(index) || record.find("sanitize") == nullptr) {
            continue;
        }
        const std::string arm = text_field(record, "arm");
        const std::optional<Arm> parsed = parse_arm(arm);
        const std::size_t rank = parsed ? static_cast<std::size_t>(*parsed)
                                        : std::numeric_limits<std::size_t>::max();
        count_run(record, rows[RowKey{text_field(record, "model"), rank, arm}]);
    }
    if (rows.empty()) {
        return "";
    }
    using report_text::count_text;
    std::string out =
        "## Sanitizer\n\n"
        "The runs made with `--sanitize`. A C++ hidden case whose stderr held a sanitizer "
        "`SUMMARY:` line failed, even when its exit code and stdout matched.\n\n"
        "| model | arm | runs | runs with a sanitizer failure | rounds with a sanitizer failure | "
        "sanitizer-failed cases |\n"
        "|---|---|---|---|---|---|\n";
    for (const auto& [key, row] : rows) {
        out += "| " + std::get<0>(key) + " | " + std::get<2>(key) + " | " + count_text(row.runs) +
               " | " + count_text(row.failed_runs) + " | " + count_text(row.failed_rounds) +
               " | " + count_text(row.failed_cases) + " |\n";
    }
    return out + "\n";
}

}  // namespace azri::ai
