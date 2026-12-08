#pragma once

// The cells that the sections of `azri_ai_bench report` share (report.cpp and
// report_chains.cpp): one implementation of the rate cell with its Wilson interval
// and the n < 20 rule, and of the number formats.

#include <cstdint>
#include <string>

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

}  // namespace azri::ai::report_text
