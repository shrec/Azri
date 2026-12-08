// The chain section of the report (report_chains.hpp).

#include "report_chains.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <string_view>
#include <utility>

#include "report.hpp"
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
    std::int64_t tokens = 0;   // tokens_total of every step at the index, green or not
    std::int64_t repairs = 0;  // repair rounds (rounds after round 1) of every step at the index
};
using Steps = std::map<std::int64_t, StepCounts>;

// A step's repair rounds: its rounds after round 1.
std::int64_t repair_rounds_of(const ChainStepRun& run) {
    return run.rounds.empty() ? 0 : static_cast<std::int64_t>(run.rounds.size()) - 1;
}

Steps count_steps(const RunList& runs) {
    Steps steps;
    for (const ChainStepRun* run : runs) {
        StepCounts& counts = steps[run->step];
        ++counts.n;
        counts.first_pass += run->first_pass ? 1 : 0;
        counts.green += run->green ? 1 : 0;
        counts.tokens += run->tokens_total;
        counts.repairs += repair_rounds_of(*run);
    }
    return steps;
}

std::string first_pass_cell(const StepCounts& counts) {
    return fraction_cell(counts.first_pass, counts.n);
}

std::string green_cell(const StepCounts& counts) {
    return fraction_cell(counts.green, counts.n);
}

// The repair rounds summed over the steps at the index / the steps at the index.
std::string repairs_cell(const StepCounts& counts) {
    return fraction_cell(counts.repairs, counts.n);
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

// ---- repeated repairs, time, logic-bug surface, finding a bug, stage 4 ----

// repair_rounds_of (above) counts a step's rounds after round 1.

// A round is a pass when it built and passed every hidden case.
bool round_passed(const ChainRound& round) {
    return round.build_ok && round.passed >= round.total;
}

std::int64_t count_units(const RunList& runs) {
    std::set<std::string> units;
    for (const ChainStepRun* run : runs) {
        units.insert(run->chain);
    }
    return static_cast<std::int64_t>(units.size());
}

// `median` of `values` with one decimal; `-` without values.
std::string median_cell(const std::vector<double>& values) {
    return values.empty() ? std::string("-") : number(quartiles(values).median, 1);
}

std::string repairs_table(const Arms& arms) {
    std::string out = "| arm | units | repair rounds | repair rounds per unit |\n"
                      "|---|---|---|---|\n";
    for (const auto& [rank, group] : arms) {
        std::int64_t sum = 0;
        for (const ChainStepRun* run : group.runs) {
            sum += repair_rounds_of(*run);
        }
        const std::int64_t units = count_units(group.runs);
        out += "| " + group.arm + " | " + count_text(units) + " | " + count_text(sum) + " | " +
               number(units == 0 ? 0.0 : static_cast<double>(sum) / static_cast<double>(units), 2) +
               " |\n";
    }
    return out + "\n";
}

// The last step any arm recorded for each chain of the model: the chain's last step.
std::map<std::string, std::int64_t> chain_lengths(const Arms& arms) {
    std::map<std::string, std::int64_t> lengths;
    for (const auto& [rank, group] : arms) {
        for (const ChainStepRun* run : group.runs) {
            std::int64_t& length = lengths[run->chain];
            length = std::max(length, run->step);
        }
    }
    return lengths;
}

double seconds_of(const ChainStepRun& run) {
    double sum = 0.0;
    for (const ChainRound& round : run.rounds) {
        sum += round.seconds;
    }
    return sum;
}

// The summed seconds of every unit of the arm, and of those that are finished: the last
// recorded step is the chain's last step and is green.
struct UnitTimes {
    std::vector<double> all;
    std::vector<double> finished;
};

UnitTimes unit_times(const RunList& runs, const std::map<std::string, std::int64_t>& lengths) {
    struct Unit {
        double seconds = 0.0;
        std::int64_t last = 0;
        bool last_green = false;
    };
    std::map<std::string, Unit> units;
    for (const ChainStepRun* run : runs) {
        Unit& unit = units[run->chain];
        unit.seconds += seconds_of(*run);
        if (run->step >= unit.last) {
            unit.last = run->step;
            unit.last_green = run->green;
        }
    }
    UnitTimes times;
    for (const auto& [chain, unit] : units) {
        times.all.push_back(unit.seconds);
        if (unit.last_green && unit.last == lengths.at(chain)) {
            times.finished.push_back(unit.seconds);
        }
    }
    return times;
}

std::string time_table(const Arms& arms) {
    const std::map<std::string, std::int64_t> lengths = chain_lengths(arms);
    std::string out = "| arm | finished units | median finished-unit seconds | "
                      "median all-unit seconds |\n|---|---|---|---|\n";
    for (const auto& [rank, group] : arms) {
        const UnitTimes times = unit_times(group.runs, lengths);
        out += "| " + group.arm + " | " +
               fraction_cell(static_cast<std::int64_t>(times.finished.size()),
                             static_cast<std::int64_t>(times.all.size())) +
               " | " + median_cell(times.finished) + " | " + median_cell(times.all) + " |\n";
    }
    return out + "\n";
}

std::string surface_table(const Arms& arms) {
    std::string out = "| arm | rounds built, hidden case failed | steps with carried_failed | "
                      "steps after reset |\n|---|---|---|---|\n";
    for (const auto& [rank, group] : arms) {
        std::int64_t rounds = 0, hidden_failed = 0;
        for (const ChainStepRun* run : group.runs) {
            for (const ChainRound& round : run->rounds) {
                ++rounds;
                hidden_failed += round.build_ok && round.passed < round.total ? 1 : 0;
            }
        }
        out += "| " + group.arm + " | " + fraction_cell(hidden_failed, rounds) + " | " +
               fraction_cell(count_if_flag(group.runs, &ChainStepRun::regression),
                             size_of(group.runs)) +
               " | " +
               fraction_cell(count_if_flag(group.runs, &ChainStepRun::after_reset),
                             size_of(group.runs)) +
               " |\n";
    }
    return out + "\n";
}

// The steps whose round 1 is not a pass: n, the median of their repair rounds and of the
// summed seconds of their rounds 2..last, and how many never turned green.
std::string bug_table(const Arms& arms, bool bugfix_only) {
    std::string out = "| arm | steps | median repair rounds | median seconds | never green |\n"
                      "|---|---|---|---|---|\n";
    for (const auto& [rank, group] : arms) {
        std::vector<double> repairs, seconds;
        std::int64_t never_green = 0;
        for (const ChainStepRun* run : group.runs) {
            if ((bugfix_only && run->category != "bugfix") || run->rounds.empty() ||
                round_passed(run->rounds.front())) {
                continue;
            }
            repairs.push_back(static_cast<double>(repair_rounds_of(*run)));
            double repair_seconds = 0.0;  // rounds 2..last
            for (std::size_t index = 1; index < run->rounds.size(); ++index) {
                repair_seconds += run->rounds[index].seconds;
            }
            seconds.push_back(repair_seconds);
            never_green += run->green ? 0 : 1;
        }
        const auto n = static_cast<std::int64_t>(repairs.size());
        out += "| " + group.arm + " | " + count_text(n) + " | " + median_cell(repairs) + " | " +
               median_cell(seconds) + " | " + fraction_cell(never_green, n) + " |\n";
    }
    return out + "\n";
}

// Stage 4 (escaped): over all rounds, the builds that failed and the builds that passed
// but failed a hidden case; over the steps, those with a carried case failing in the last round.
std::string stage4_table(const Arms& arms) {
    std::string out = "| arm | rounds build failed | rounds built, hidden case failed | "
                      "steps carried case failed |\n|---|---|---|---|\n";
    for (const auto& [rank, group] : arms) {
        std::int64_t rounds = 0, build_failed = 0, hidden_failed = 0;
        for (const ChainStepRun* run : group.runs) {
            for (const ChainRound& round : run->rounds) {
                ++rounds;
                build_failed += round.build_ok ? 0 : 1;
                hidden_failed += round.build_ok && round.passed < round.total ? 1 : 0;
            }
        }
        out += "| " + group.arm + " | " + fraction_cell(build_failed, rounds) + " | " +
               fraction_cell(hidden_failed, rounds) + " | " +
               fraction_cell(count_if_flag(group.runs, &ChainStepRun::regression),
                             size_of(group.runs)) +
               " |\n";
    }
    return out + "\n";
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
    "interval and the n < 20 rule of the tables above.\n\n"
    "The deciding measures come from the rounds of the records, one row per arm. A step's "
    "repair rounds are its rounds after round 1; `repair rounds per unit` is their sum "
    "over the arm's steps divided by its units, and the by-index table gives the sum at a "
    "step index over the steps at that index. A unit's seconds are the summed `seconds` of "
    "its rounds over its steps; a unit is finished when its last recorded step is the last "
    "step that any arm recorded for the chain and is green, `finished units` is k/n over the "
    "arm's units, and the medians are in seconds with one decimal (`-` without a unit). A "
    "round that built (`build_ok`) but passed fewer hidden cases than `total` is a hidden "
    "failure; `steps after reset` are the steps marked `after_reset`. Finding a bug takes "
    "the steps whose round 1 did not build or failed a hidden case: `median repair rounds` "
    "is the median of their repair rounds, `median seconds` that of the summed seconds of "
    "their rounds 2..last, and `never green` is k/n of them that did not end green; a second "
    "table keeps the steps whose `category` is `bugfix`. Stage 4 (escaped) counts failures "
    "that reached the evaluation: rounds whose build failed and rounds that built but failed "
    "a hidden case, each k/n over all rounds, and the steps whose `carried_failed` is not "
    "empty, k/n over the steps. These are counts, so the n < 20 rule does not apply.\n\n";

void append_pairs(std::string& out, const Arms& arms) {
    out += "Pairs on per-step first-pass:\n\n"
           "| pair | common steps | both | only first | only second | neither | "
           "first-pass first | first-pass second |\n"
           "|---|---|---|---|---|---|---|---|\n";
    for (const std::string_view arm : {"azri-text", "azri-mcp"}) {
        out += pair_row(arms, arm, "python");
    }
    for (const std::string_view arm : {"azri-text", "azri-mcp"}) {
        out += pair_row(arms, arm, "cpp");
    }
    out += "\n";
}

}  // namespace

bool read_chain_rounds(const Json& record, std::vector<ChainRound>& rounds, std::string& error) {
    const Json* list = record.find("rounds");
    if (list == nullptr || !list->is_array()) {
        return report_text::field_error(error, "rounds", "an array");
    }
    rounds.clear();
    for (const Json& item : list->items()) {
        ChainRound round;
        std::string reason = "field 'rounds' must be an array of objects";
        if (!item.is_object() ||
            !(report_text::get_seconds(item, "seconds", round.seconds, reason) &&
              report_text::get_bool(item, "build_ok", round.build_ok, reason) &&
              report_text::get_count(item, "passed", round.passed, reason) &&
              report_text::get_count(item, "total", round.total, reason))) {
            error = "round " + count_text(static_cast<std::int64_t>(rounds.size()) + 1) + ": " + reason;
            return false;
        }
        rounds.push_back(round);
    }
    return true;
}

std::string render_chains(const std::vector<ChainStepRun>& runs) {
    if (runs.empty()) {
        return "";
    }
    std::string out = "## Chains\n\n" + std::string(intro);
    for (const auto& [model, arms] : group_by_model(runs)) {
        const std::int64_t last = last_step(arms);
        out += "### " + model + "\n\n";
        out += summary_table(arms);
        out += "Repeated repairs:\n\n" + repairs_table(arms);
        out += index_table("Repair rounds by step index, summed repair rounds / steps:", arms, last,
                           repairs_cell);
        out += "Time:\n\n" + time_table(arms);
        out += "Logic-bug surface:\n\n" + surface_table(arms);
        out += "Finding a bug, steps whose round 1 failed:\n\n" + bug_table(arms, false);
        out += "Finding a bug, bugfix steps only:\n\n" + bug_table(arms, true);
        out += "Stage 4 (escaped):\n\n" + stage4_table(arms);
        out += index_table("First-pass by step index, k/n:", arms, last, first_pass_cell);
        out += index_table("Green by step index, k/n:", arms, last, green_cell);
        out += index_table("Tokens per green step by step index:", arms, last, tokens_cell);
        append_pairs(out, arms);
    }
    return out;
}

}  // namespace azri::ai
