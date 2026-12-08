#pragma once

// The cells that the sections of `azri_ai_bench report` share (report.cpp and
// report_chains.cpp): one implementation of the rate cell with its Wilson interval
// and the n < 20 rule, of the number formats, and of the readers of one typed field
// of a record.

#include <cstdint>
#include <string>
#include <string_view>

#include "azri/json.hpp"

namespace azri::ai::report_text {

// A rate over fewer runs than this is not reported.
inline constexpr std::int64_t min_reported = 20;

// `value` with exactly `decimals` decimals.
std::string number(double value, int decimals);
std::string count_text(std::int64_t value);
// `n=<n> (< 20, not reported)`.
std::string not_reported(std::int64_t n);
// `k/n = rate [low, high]` (4 decimals, Wilson 95%), or the not-reported text when n < 20.
std::string rate_cell(std::int64_t k, std::int64_t n);
// `k/n`, or `-` when n is 0.
std::string fraction_cell(std::int64_t k, std::int64_t n);

// Readers of one field of a record object. On a missing or mistyped field they set
// `error` to `field '<key>' must be <wanted>` and return false.
bool field_error(std::string& error, std::string_view key, std::string_view wanted);
bool get_string(const Json& record, std::string_view key, std::string& out, std::string& error);
bool get_bool(const Json& record, std::string_view key, bool& out, std::string& error);
bool get_count(const Json& record, std::string_view key, std::int64_t& out, std::string& error);
bool get_seconds(const Json& record, std::string_view key, double& out, std::string& error);

}  // namespace azri::ai::report_text
