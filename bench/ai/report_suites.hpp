#pragma once

// The suite section of `azri_ai_bench report` (Docs/measurements/2026-12-07-p3.md, section
// Protocol, "Suite units"): per model, arm and suite, the steps that `run --suites` recorded,
// and their totals. A suite step's record is a record with `chain` (the suite id) and
// `category` `suite` (suite_category of suite_run.hpp).

#include <string>
#include <vector>

#include "azri/json.hpp"

namespace azri::ai {

// True for the record of a suite step: it has `chain` and its `category` is `suite`.
bool is_suite_record(const Json& record);

// The check record_errors applies: every round's optional `suite_counts` must be an object
// whose passed, total, core_passed, core_total, carried_passed, carried_total and skipped are
// non-negative integers. False with the reason in `error`. Records without it stay valid.
bool read_suite_fields(const Json& record, std::string& error);

// The section "## Suites" over the usable suite-step records, ending with an empty line; the
// empty string without one, so a report without suite records is what it was.
std::string render_suites(const std::vector<Json>& records);

}  // namespace azri::ai
