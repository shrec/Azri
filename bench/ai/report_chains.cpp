// The chain section of the report (report_chains.hpp).

#include "report_chains.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <string_view>
#include <utility>

#include "report_format.hpp"

namespace azri::ai {

namespace {

using report_text::count_text;
using report_text::fraction_cell;
using report_text::number;
using report_text::rate_cell;

using RunList = std::vector<const ChainStepRun*>;

struct Group {
    std::string arm;
    RunList runs;
};
using Arms = std::map<std::size_t, Group>;  // by arm rank, so the report's arm order

std::map<std::string, Arms, std::less<>> group_by_model(const std::vector<ChainStepRun>& runs) {
    std::map<std::string, Arms, std::less<>> models;
    for (const ChainStepRun& run : runs) {
        Group& group = models[run.model][run.arm_rank];
        group.arm = run.arm;
        group.runs.push_back(&run);
    }
    return models;
}

const RunList& runs_of(const Arms& arms, std::string_view arm) {
    static const RunList none;
    for (const auto& [rank, group] : arms) {
        if (group.arm == arm) {
            return group.runs;
        }
    }
    return none;
}

std::int64_t size_of(const RunList& runs) {
    return static_cast<std::int64_t>(runs.size());
}

std::int64_t count_if_flag(const RunList& runs, bool ChainStepRun::*flag) {
    return std::count_if(runs.begin(), runs.end(),
                         [flag](const ChainStepRun* run) { return run->*flag; });
}

// Steps green in a row from step 1, per unit (one chain of one model and arm);
// the mean over the units. A step without a record ends the row.
double mean_horizon(const RunList& runs) {
    std::map<std::string, std::map<std::int64_t, bool>> units;
    for (const ChainStepRun* run : runs) {
        units[run->chain][run->step] = run->green;
    }
    if (units.empty()) {
        return 0.0;
    }
    std::int64_t total = 0;
    for (const auto& [chain, steps] : units) {
        for (std::int64_t step = 1; steps.contains(step) && steps.at(step); ++step) {
            ++total;
        }
    }
    return static_cast<double>(total) / static_cast<double>(units.size());
}

struct StepCounts {
    std::int64_t n = 0;
    std::int64_t first_pass = 0;
    std::int64_t green = 0;
    std::int64_t tokens = 0;  // tokens_total of every step at the index, green or not
};
using Steps = std::map<std::int64_t, StepCounts>;

Steps count_steps(const RunList& runs) {
    Steps steps;
    for (const ChainStepRun* run : runs) {
        StepCounts& counts = steps[run->step];
        ++counts.n;
        counts.first_pass += run->first_pass ? 1 : 0;
        counts.green += run->green ? 1 : 0;
        counts.tokens += run->tokens_total;
    }
    return steps;
}

std::string first_pass_cell(const StepCounts& counts) {
    return fraction_cell(counts.first_pass, counts.n);
}

std::string green_cell(const StepCounts& counts) {
    return fraction_cell(counts.green, counts.n);
}

// The tokens of every step at the index over its green steps, rounded half up.
std::string tokens_cell(const StepCounts& counts) {
    if (counts.green == 0) {
        return "n/a";
    }
    return count_text((2 * counts.tokens + counts.green) / (2 * counts.green));
}

std::string summary_table(const Arms& arms) {
    std::string out = "| arm | units | steps green | mean horizon | steps with carried_failed |\n"
                      "|---|---|---|---|---|\n";
    for (const auto& [rank, group] : arms) {
        std::set<std::string> units;
        for (const ChainStepRun* run : group.runs) {
            units.insert(run->chain);
        }
        out += "| " + group.arm + " | " + count_text(static_cast<std::int64_t>(units.size())) +
               " | " + fraction_cell(count_if_flag(group.runs, &ChainStepRun::green),
                                     size_of(group.runs)) +
               " | " + number(mean_horizon(group.runs), 2) + " | " +
               fraction_cell(count_if_flag(group.runs, &ChainStepRun::regression),
                             size_of(group.runs)) +
               " |\n";
    }
    return out + "\n";
}

// One row per arm, one column per step index 1..last; `-` where the arm has no step.
std::string index_table(std::string_view title, const Arms& arms, std::int64_t last,
                        const std::function<std::string(const StepCounts&)>& cell) {
    std::string head = "| arm |";
    std::string rule = "|---|";
    for (std::int64_t step = 1; step <= last; ++step) {
        head += " " + count_text(step) + " |";
        rule += "---|";
    }
    std::string out = std::string(title) + "\n\n" + head + "\n" + rule + "\n";
    for (const auto& [rank, group] : arms) {
        const Steps steps = count_steps(group.runs);
        out += "| " + group.arm + " |";
        for (std::int64_t step = 1; step <= last; ++step) {
            const auto found = steps.find(step);
            out += " " + (found == steps.end() ? std::string("-") : cell(found->second)) + " |";
        }
        out += "\n";
    }
    return out + "\n";
}

using StepKey = std::pair<std::string, std::int64_t>;  // chain, step

std::map<StepKey, bool> first_pass_by_step(const RunList& runs) {
    std::map<StepKey, bool> by_step;
    for (const ChainStepRun* run : runs) {
        by_step[{run->chain, run->step}] = run->first_pass;
    }
    return by_step;
}

// Per-step first-pass of two arms: the steps both have (same chain and step) as
// counts, then each arm's first-pass over all its steps with the Wilson cell.
std::string pair_row(const Arms& arms, std::string_view first, std::string_view second) {
    const RunList& first_runs = runs_of(arms, first);
    const RunList& second_runs = runs_of(arms, second);
    const std::map<StepKey, bool> left = first_pass_by_step(first_runs);
    const std::map<StepKey, bool> right = first_pass_by_step(second_runs);
    std::int64_t common = 0, both = 0, only_first = 0, only_second = 0, neither = 0;
    for (const auto& [key, left_ok] : left) {
        const auto other = right.find(key);
        if (other == right.end()) {
            continue;
        }
        ++common;
        if (left_ok && other->second) {
            ++both;
        } else if (left_ok) {
            ++only_first;
        } else if (other->second) {
            ++only_second;
        } else {
            ++neither;
        }
    }
    return "| " + std::string(first) + " vs " + std::string(second) + " | " + count_text(common) +
           " | " + count_text(both) + " | " + count_text(only_first) + " | " +
           count_text(only_second) + " | " + count_text(neither) + " | " +
           rate_cell(count_if_flag(first_runs, &ChainStepRun::first_pass), size_of(first_runs)) +
           " | " +
           rate_cell(count_if_flag(second_runs, &ChainStepRun::first_pass), size_of(second_runs)) +
           " |\n";
}

std::int64_t last_step(const Arms& arms) {
    std::int64_t last = 0;
    for (const auto& [rank, group] : arms) {
        for (const ChainStepRun* run : group.runs) {
            last = std::max(last, run->step);
        }
    }
    return last;
}

constexpr std::string_view intro =
    "Records with a `chain` field: one per step of a chain unit (model, arm, chain), "
    "from `run --chains`. A step is green when its status is `ok` and some round passed "
    "every hidden case. The horizon of a unit is the number of steps green in a row from "
    "step 1; the table gives its mean over the units of the row. A step with a non-empty "
    "`carried_failed` failed, in its last round, a case that an earlier step or the project "
    "established (a regression). The per-index tables show k/n over the steps at that index; "
    "tokens per green step is the sum of `tokens_total` of every step at the index over its "
    "green steps. A pair counts the steps (same chain and step index) that both arms ran; "
    "the last two columns are each arm's first-pass over all its steps, with the Wilson "
    "interval and the n < 20 rule of the tables above.\n\n";

}  // namespace

std::string render_chains(const std::vector<ChainStepRun>& runs) {
    if (runs.empty()) {
        return "";
    }
    std::string out = "## Chains\n\n" + std::string(intro);
    for (const auto& [model, arms] : group_by_model(runs)) {
        const std::int64_t last = last_step(arms);
        out += "### " + model + "\n\n";
        out += summary_table(arms);
        out += index_table("First-pass by step index, k/n:", arms, last, first_pass_cell);
        out += index_table("Green by step index, k/n:", arms, last, green_cell);
        out += index_table("Tokens per green step by step index:", arms, last, tokens_cell);
        out += "Pairs on per-step first-pass:\n\n"
               "| pair | common steps | both | only first | only second | neither | "
               "first-pass first | first-pass second |\n"
               "|---|---|---|---|---|---|---|---|\n";
        out += pair_row(arms, "azri-text", "python");
        out += pair_row(arms, "azri-mcp", "python");
        out += "\n";
    }
    return out;
}

}  // namespace azri::ai
