#pragma once

// The chain section of `azri_ai_bench report` (Docs/plans/2026-12-08-azri-p3-long-horizon.md,
// section Report; Docs/measurements/2026-12-07-p3.md, section Report): per model and
// arm, the steps of the chain units that `run --chains` recorded.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace azri::ai {

// The fields of one chain step's record that the section reads.
struct ChainStepRun {
    std::string model, arm, chain;
    std::size_t arm_rank = 0;  // position of the arm in the report's arm order
    std::int64_t step = 0;     // 1-based
    bool first_pass = false;
    bool green = false;       // status `ok` and green
    bool regression = false;  // carried_failed is not empty
    std::int64_t tokens_total = 0;
};

// The section "## Chains", ending with an empty line; the empty string without runs.
std::string render_chains(const std::vector<ChainStepRun>& runs);

}  // namespace azri::ai
