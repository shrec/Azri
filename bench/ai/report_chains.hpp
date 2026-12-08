#pragma once

// The chain section of `azri_ai_bench report` (Docs/plans/2026-12-08-azri-p3-long-horizon.md,
// section Report; Docs/measurements/2026-12-07-p3.md, section Report): per model and
// arm, the steps of the chain units that `run --chains` recorded.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "azri/json.hpp"

namespace azri::ai {

// One round of a chain step, as the record carries it.
struct ChainRound {
    double seconds = 0.0;
    bool build_ok = false;
    std::int64_t passed = 0;  // hidden cases passed
    std::int64_t total = 0;   // hidden cases run
};

// The fields of one chain step's record that the section reads.
struct ChainStepRun {
    std::string model, arm, chain;
    std::size_t arm_rank = 0;  // position of the arm in the report's arm order
    std::int64_t step = 0;     // 1-based
    bool first_pass = false;
    bool green = false;       // status `ok` and green
    bool regression = false;  // carried_failed is not empty
    bool after_reset = false;
    std::string category;  // the step's `category`, e.g. `bugfix`
    std::int64_t tokens_total = 0;
    std::vector<ChainRound> rounds;  // in round order; round 1 first
};

// Reads the `rounds` of a chain step's record into `rounds`. False with the reason in
// `error` when `rounds` is not an array of objects, or a round lacks `seconds`,
// `build_ok`, `passed` or `total`, or gives one the wrong type.
bool read_chain_rounds(const Json& record, std::vector<ChainRound>& rounds, std::string& error);

// The section "## Chains", ending with an empty line; the empty string without runs.
std::string render_chains(const std::vector<ChainStepRun>& runs);

}  // namespace azri::ai
