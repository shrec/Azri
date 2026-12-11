#pragma once

// The sanitizer mode of the AI benchmark (`--sanitize <list>` of validate, test, run and
// gen-cases; Docs/measurements/2026-12-07-p3.md, section Protocol, "Sanitizers"):
//
// 1. <list> is comma-separated, distinct and non-empty; each name is `address` or
//    `undefined`. Toolchain::sanitizers holds it in the given order; empty (the default)
//    changes nothing.
// 2. A C++ build appends sanitizer_flags after cxx_flags. Python and AZRI builds and runs
//    never change.
// 3. A C++ case run that exited by itself and whose stderr has a line starting
//    `SUMMARY: ` that contains `Sanitizer` fails, whatever its exit code and stdout: its
//    reason is `sanitizer: ` + that line after `SUMMARY: `, and CaseResult::sanitizer holds
//    its stderr cut to sanitizer_report_limit bytes. A timeout or a run that could not
//    start keeps its reason and its retry.
// 4. The repair message and the `test` output show that report after the case's stdout
//    blocks; test.sh passes `--sanitize <list>`.
// 5. The run record gains `sanitize` and per round `sanitizer_failed`; the report gains
//    the section `## Sanitizer` (bench/ai/report_sanitize.cpp) when a record has `sanitize`.

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "azri/json.hpp"

namespace azri::ai {

struct CaseResult;  // lang.hpp
struct RunRecord;   // driver.hpp

inline constexpr std::array<std::string_view, 2> sanitizer_names{"address", "undefined"};
inline constexpr std::size_t sanitizer_report_limit = 2000;

// Why `list` is not a valid `--sanitize` value, naming the bad value; nullopt when it is.
std::optional<std::string> sanitize_list_error(std::string_view list);

// The names of a list that sanitize_list_error accepts, in its order; empty for "".
std::vector<std::string> parse_sanitize_list(std::string_view list);

// The names joined by `,`: the `--sanitize` value and the record's `sanitize`.
std::string sanitize_list_text(const std::vector<std::string>& names);

// `-fsanitize=<list> -fno-sanitize-recover=all -fno-omit-frame-pointer -g`; empty
// without names.
std::vector<std::string> sanitizer_flags(const std::vector<std::string>& names);

// ` --sanitize <list>` for test.sh, or "" without names.
std::string sanitize_argument(const std::vector<std::string>& names);

// The text after `SUMMARY: ` of the first line of `stderr_text` that starts with
// `SUMMARY: ` and contains `Sanitizer` (a CR before the LF is dropped); nullopt without one.
std::optional<std::string> sanitizer_summary(std::string_view stderr_text);

// Appends `  sanitizer report:` and the case's report (ending in LF) when it has one.
void append_sanitizer_report(std::string& out, const CaseResult& result);

// The names of the cases that failed by rule 3 (reason `sanitizer: ...`), in their order.
std::vector<std::string> sanitizer_failed_names(const std::vector<CaseResult>& results);

// The record line of `run`: record_json unchanged when RunRecord::sanitize is empty;
// otherwise the same fields plus `sanitizer_failed` as the last field of every round and
// `sanitize` as the last field of the record.
std::string sanitized_record_json(const RunRecord& record);

// The check record_errors applies: an optional `sanitize` must be a valid list and an
// optional round `sanitizer_failed` an array of strings. False with the reason in `error`.
bool read_sanitize_fields(const Json& record, std::string& error);

// The report section `## Sanitizer` over the usable records with `sanitize`: per model
// and arm the runs, the runs with a sanitizer failure in some round, the rounds with one
// and the sanitizer-failed cases of all rounds. "" when no usable record has `sanitize`.
std::string render_sanitizer(const std::vector<Json>& records);

}  // namespace azri::ai
