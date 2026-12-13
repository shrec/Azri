#pragma once

// The units of `azri_ai_bench run` (Docs/measurements/2026-12-07-p3.md, section Protocol,
// "Schedule and resume"): what runs.jsonl already records, and the threads that run the
// pending units (task runs, chain units or suite units) and append their records.

#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <ostream>
#include <string>

#include "driver.hpp"

namespace azri::ai {

// What runs.jsonl already records (the keys, and the steps of chain and suite units). A
// torn last line is cut off, so the next append starts on a fresh line; nullopt (with the
// reason on `err` as `invalid <file>: ...` lines) when runs.jsonl is unusable. The parent
// directory of `results` is created.
std::optional<RecordedRuns> read_run_results(const std::filesystem::path& results,
                                             std::ostream& err);

// Every record a unit finishes goes to `emit`: appended to runs.jsonl at once and
// announced by its progress line, so a unit with several steps is recorded step by step.
using Emit = std::function<void(const RunRecord&)>;
// Does unit `index`; the reason it stopped early (printed as an `invalid` line and
// the exit code 1), or nullopt.
using UnitWork = std::function<std::optional<std::string>(std::size_t index, const Emit& emit)>;

// Runs `count` units on `jobs` threads; the appends (sanitized_record_json), the progress
// lines on `out` and the `invalid` lines on `err` are serialized. False when an append failed
// or a unit stopped early.
bool run_units(std::size_t count, const std::filesystem::path& results, std::size_t jobs,
               const UnitWork& unit, std::ostream& out, std::ostream& err);

}  // namespace azri::ai
