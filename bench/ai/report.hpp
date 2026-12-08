#pragma once

// `azri_ai_bench report`: rates with Wilson intervals, paired tables and the
// stop gate over the run records of runs.jsonl (Docs/plans/2026-12-07-azri-p3.md,
// card P3-03; method: Docs/measurements/2026-12-07-p3.md, section Report).

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "azri/json.hpp"
#include "report_stages.hpp"

namespace azri::ai {

// A 95% confidence interval of a rate, both ends within [0, 1].
struct Interval {
    double low = 0.0;
    double high = 0.0;
};

// Wilson score interval of k successes in n trials, z = 1.959963984540054.
// n <= 0 or k outside [0, n] gives [0, 1] (no information).
Interval wilson(std::int64_t k, std::int64_t n);

// Nearest-rank quartiles (1-based rank ceil(q * n)) and the median (the mean of
// the two middle values for an even count). All zero for an empty input.
struct Quartiles {
    double q1 = 0.0;
    double median = 0.0;
    double q3 = 0.0;
};
Quartiles quartiles(std::vector<double> values);

// One record that cannot be used: its index in the input and the reason. A record
// is unusable when a field the report reads is missing or has the wrong type, or
// when its key repeats an earlier usable record.
struct RecordError {
    std::size_t index = 0;
    std::string reason;
};
std::vector<RecordError> record_errors(const std::vector<Json>& records);

// The lines of a runs.jsonl text. A line that does not parse, or is not a usable
// record, is listed in `errors` as `line <n>: <reason>` (in line order) and is not
// in `records`. A last line without a final LF is an interrupted append: it is
// ignored and its number is `torn_line`.
struct ParsedRecords {
    std::vector<Json> records;
    std::vector<std::size_t> lines;  // 1-based line number of each record
    std::vector<std::string> errors;
    std::optional<std::size_t> torn_line;
};
ParsedRecords parse_records(std::string_view text);

// The Markdown report. Unusable records are listed in a section of their own and
// left out of every table. With a `transcripts` reader (`--transcripts <dir>`) the
// section "## Stages" is added before the stop gate (report_stages.hpp); without one
// the report is what it was.
std::string render_report(const std::vector<Json>& records, const TranscriptReader& transcripts = {});

}  // namespace azri::ai
