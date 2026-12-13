// The report of the AI benchmark (report.hpp): Wilson intervals, per-arm tables,
// paired counts, diagnostics and the stop gate.

#include "report.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <set>
#include <system_error>
#include <utility>

#include "report_chains.hpp"
#include "report_size.hpp"
#include "report_format.hpp"
#include "report_suites.hpp"
#include "sanitize.hpp"

namespace azri::ai {

namespace {

// The cells shared with the chain section (report_format.hpp).
using report_text::count_text;
using report_text::fraction_cell;
using report_text::min_reported;
using report_text::number;
using report_text::rate_cell;

// The report's arm order is the order of Arm (driver.hpp): live arms first, then the retired
// arms (retired_arms) in a stable order.
constexpr std::array<std::string_view, 9> arm_names{
    "python",       "cpp",           "azri-text",      "azri-mcp",           "azri-skel",
    "azri-compact", "azri-inferred", "azri-named-all", "azri-optional-names"};
constexpr std::size_t python_arm = 0;
constexpr std::size_t text_arm = 2;
constexpr std::size_t mcp_arm = 3;
constexpr std::size_t skel_arm = 4;
constexpr std::size_t compact_arm = 5;
constexpr std::size_t inferred_arm = 6;

std::size_t arm_index(std::string_view arm) {
    for (std::size_t index = 0; index < arm_names.size(); ++index) {
        if (arm_names[index] == arm) {
            return index;
        }
    }
    return arm_names.size();
}

// The fields of one record that the report reads. `rounds` is optional: round 1's
// passed, total and self_tests are read when present.
struct Run {
    std::string key, model, arm, task, kind;
    bool first_pass = false;
    bool first_build_ok = false;
    bool green = false;
    std::int64_t repair_rounds = 0;
    std::int64_t tokens_total = 0;
    double seconds = 0.0;
    std::vector<std::pair<std::string, std::int64_t>> diagnostics;
    bool has_round1 = false;  // rounds[0] carries passed and total
    std::int64_t round1_passed = 0;
    std::int64_t round1_total = 0;
    std::optional<std::int64_t> round1_self_tests;  // absent in pilot-1, pilot-2 and calib-1
    // A chain step (`run --chains`) only; read by the chain section.
    std::optional<std::string> chain;
    std::int64_t step = 0;
    bool regression = false;  // carried_failed is not empty
    bool after_reset = false;
    std::string category;
    std::vector<ChainRound> rounds;
    std::string status = "ok";
    bool suite = false;  // a suite step (`run --suites`): only in `## Suites`
};

// The field readers shared with the chain section (report_format.hpp).
using report_text::field_error;
using report_text::get_bool;
using report_text::get_count;
using report_text::get_seconds;
using report_text::get_string;

bool get_diagnostics(const Json& record, Run& run, std::string& error) {
    const Json* value = record.find("diagnostics");
    if (value == nullptr || !value->is_object()) {
        return field_error(error, "diagnostics", "an object");
    }
    for (const Json::Member& member : value->members()) {
        const std::optional<std::int64_t> count = member.second.as_int64();
        if (!count || *count < 0) {
            return field_error(error, "diagnostics", "an object of non-negative integers");
        }
        run.diagnostics.emplace_back(member.first, *count);
    }
    return true;
}

std::optional<std::int64_t> optional_count(const Json& object, std::string_view key) {
    const Json* value = object.find(key);
    const std::optional<std::int64_t> number =
        value == nullptr ? std::optional<std::int64_t>() : value->as_int64();
    return number && *number >= 0 ? number : std::optional<std::int64_t>();
}

// Reads round 1 (passed, total, self_tests) when `rounds` has one. These fields
// are optional: an older record, or one without rounds, stays usable and is
// left out of the columns that need them.
void read_round1(const Json& record, Run& run) {
    const Json* rounds = record.find("rounds");
    if (rounds == nullptr) {
        return;
    }
    for (const Json& round : rounds->items()) {
        const std::optional<std::int64_t> passed = optional_count(round, "passed");
        const std::optional<std::int64_t> total = optional_count(round, "total");
        if (passed && total) {
            run.has_round1 = true;
            run.round1_passed = *passed;
            run.round1_total = *total;
        }
        run.round1_self_tests = optional_count(round, "self_tests");
        return;  // only the first element is round 1
    }
}

// The fields of a chain step's record: `chain`, `step`, `after_reset`, `carried_failed`,
// `category` and `rounds` (each round with seconds, build_ok, passed and total). A
// record without `chain` is no chain step and stays valid; one with it must carry all
// of them, well typed. `status` is read for chain steps only.
bool read_chain(const Json& record, Run& run, std::string& error) {
    const Json* chain = record.find("chain");
    if (chain == nullptr) {
        return true;
    }
    std::string name;
    std::int64_t step = 0;
    bool after_reset = false;
    if (!get_string(record, "chain", name, error) || !get_count(record, "step", step, error) ||
        !get_bool(record, "after_reset", after_reset, error)) {
        return false;
    }
    const Json* carried = record.find("carried_failed");
    if (name.empty() || step < 1 || carried == nullptr || !carried->is_array()) {
        error = "chain fields must be a non-empty chain, a step of 1 or more and carried_failed an array";
        return false;
    }
    for (const Json& item : carried->items()) {
        if (!item.is_string()) {
            error = "field 'carried_failed' must be an array of strings";
            return false;
        }
    }
    if (!get_string(record, "category", run.category, error) ||
        !read_chain_rounds(record, run.rounds, error)) {
        return false;
    }
    const Json* status = record.find("status");
    if (status != nullptr && status->is_string()) {
        run.status = std::string(*status->as_string());
    }
    run.chain = std::move(name);
    run.step = step;
    run.after_reset = after_reset;
    run.regression = !carried->items().empty();
    return true;
}

// Reads the fields of `record` into `run`; false with the reason in `error`.
bool read_run(const Json& record, Run& run, std::string& error) {
    if (!record.is_object()) {
        error = "record is not an object";
        return false;
    }
    const bool ok = get_string(record, "key", run.key, error) &&
                    get_string(record, "model", run.model, error) &&
                    get_string(record, "arm", run.arm, error) &&
                    get_string(record, "task", run.task, error) &&
                    get_string(record, "kind", run.kind, error) &&
                    get_bool(record, "first_pass", run.first_pass, error) &&
                    get_bool(record, "first_build_ok", run.first_build_ok, error) &&
                    get_bool(record, "green", run.green, error) &&
                    get_count(record, "repair_rounds", run.repair_rounds, error) &&
                    get_count(record, "tokens_total", run.tokens_total, error) &&
                    get_seconds(record, "seconds", run.seconds, error) &&
                    get_diagnostics(record, run, error);
    if (!ok) {
        return false;
    }
    if (arm_index(run.arm) == arm_names.size()) {
        error = "unknown arm '" + run.arm + "'";
        return false;
    }
    if (run.kind != "brownfield" && run.kind != "greenfield") {
        error = "unknown kind '" + run.kind + "'";
        return false;
    }
    read_round1(record, run);
    run.suite = is_suite_record(record);
    return read_chain(record, run, error) && read_sanitize_fields(record, error) &&
           read_suite_fields(record, error);
}

struct Collected {
    std::vector<Run> runs;
    std::vector<RecordError> errors;
};

Collected collect(const std::vector<Json>& records) {
    Collected out;
    out.errors = record_errors(records);
    std::set<std::size_t> unusable;
    for (const RecordError& error : out.errors) {
        unusable.insert(error.index);
    }
    for (std::size_t index = 0; index < records.size(); ++index) {
        Run run;
        std::string error;
        if (unusable.count(index) == 0 && read_run(records[index], run, error)) {
            out.runs.push_back(std::move(run));
        }
    }
    return out;
}

// ---- formatting ----

// At most one decimal, without a trailing `.0`.
std::string compact(double value) {
    std::string text = number(value, 1);
    if (text.size() > 2 && text.compare(text.size() - 2, 2, ".0") == 0) {
        text.resize(text.size() - 2);
    }
    return text;
}

std::string quartile_cell(const std::vector<double>& values) {
    const Quartiles result = quartiles(values);
    return compact(result.median) + " [" + compact(result.q1) + ", " + compact(result.q3) + "]";
}

// ---- grouping ----

using RunList = std::vector<const Run*>;
using ArmRuns = std::array<RunList, arm_names.size()>;
using Models = std::map<std::string, ArmRuns, std::less<>>;

Models group(const std::vector<Run>& runs) {
    Models models;
    for (const Run& run : runs) {
        if (!run.suite) {  // suite steps are measured in `## Suites` only (report_suites.cpp)
            models[run.model][arm_index(run.arm)].push_back(&run);
        }
    }
    return models;
}

std::int64_t size_of(const RunList& runs) {
    return static_cast<std::int64_t>(runs.size());
}

std::int64_t count_flag(const RunList& runs, bool Run::*flag) {
    std::int64_t count = 0;
    for (const Run* run : runs) {
        if (run->*flag) {
            ++count;
        }
    }
    return count;
}

std::vector<double> tokens_of(const RunList& runs) {
    std::vector<double> values;
    for (const Run* run : runs) {
        values.push_back(static_cast<double>(run->tokens_total));
    }
    return values;
}

std::vector<double> repairs_of(const RunList& runs) {
    std::vector<double> values;
    for (const Run* run : runs) {
        values.push_back(static_cast<double>(run->repair_rounds));
    }
    return values;
}

std::vector<double> seconds_of(const RunList& runs) {
    std::vector<double> values;
    for (const Run* run : runs) {
        values.push_back(run->seconds);
    }
    return values;
}

double mean(const std::vector<double>& values) {
    if (values.empty()) {
        return 0.0;
    }
    double sum = 0.0;
    for (const double value : values) {
        sum += value;
    }
    return sum / static_cast<double>(values.size());
}

// ---- per-arm tables ----

enum class Scope { all, brownfield, greenfield };

RunList in_scope(const RunList& runs, Scope scope) {
    RunList kept;
    for (const Run* run : runs) {
        const bool wanted = scope == Scope::all ||
                            (scope == Scope::brownfield && run->kind == "brownfield") ||
                            (scope == Scope::greenfield && run->kind == "greenfield");
        if (wanted) {
            kept.push_back(run);
        }
    }
    return kept;
}

// Sum of tokens_total over ALL runs (failed and repaired included) / the green
// count, an integer rounded half up; `n/a` without a green run.
std::string tokens_per_green(const RunList& runs) {
    const std::int64_t green = count_flag(runs, &Run::green);
    if (green == 0) {
        return "n/a";
    }
    std::int64_t total = 0;
    for (const Run* run : runs) {
        total += run->tokens_total;
    }
    return count_text((2 * total + green) / (2 * green));
}

// Hidden cases passed over cases run, in round 1 of the runs that have a round 1.
std::string round1_cases_cell(const RunList& runs) {
    std::int64_t passed = 0, total = 0;
    for (const Run* run : runs) {
        if (run->has_round1) {
            passed += run->round1_passed;
            total += run->round1_total;
        }
    }
    return fraction_cell(passed, total);
}

// Runs whose round 1 ran the visible tests at least once, over the runs whose
// round 1 carries `self_tests`; older records are left out of n.
std::string round1_self_test_cell(const RunList& runs) {
    std::int64_t checked = 0, known = 0;
    for (const Run* run : runs) {
        if (run->round1_self_tests) {
            ++known;
            checked += *run->round1_self_tests >= 1 ? 1 : 0;
        }
    }
    return fraction_cell(checked, known);
}

std::string table_row(const std::string& model, std::size_t arm, const RunList& runs) {
    const std::int64_t n = size_of(runs);
    const std::string build = arm == python_arm
                                  ? std::string("-")
                                  : rate_cell(count_flag(runs, &Run::first_build_ok), n);
    return "| " + model + " | " + std::string(arm_names[arm]) + " | " + count_text(n) + " | " +
           rate_cell(count_flag(runs, &Run::first_pass), n) + " | " + build + " | " +
           rate_cell(count_flag(runs, &Run::green), n) + " | " +
           quartile_cell(tokens_of(runs)) + " | " + tokens_per_green(runs) + " | " +
           number(mean(repairs_of(runs)), 2) + " | " + quartile_cell(repairs_of(runs)) + " | " +
           compact(quartiles(seconds_of(runs)).median) + " | " + round1_cases_cell(runs) + " | " +
           round1_self_test_cell(runs) + " |\n";
}

std::string render_table(const std::string& title, Scope scope, const Models& models) {
    std::string rows;
    for (const auto& [model, arms] : models) {
        for (std::size_t arm = 0; arm < arms.size(); ++arm) {
            const RunList runs = in_scope(arms[arm], scope);
            if (!runs.empty()) {
                rows += table_row(model, arm, runs);
            }
        }
    }
    std::string out = "## " + title + "\n\n";
    if (rows.empty()) {
        return out + "No runs.\n\n";
    }
    out += "| model | arm | n | first-pass k/n [Wilson 95%] | first-build k/n [Wilson 95%] | "
           "green k/n [Wilson 95%] | tokens_total median [q1, q3] | tokens per green run | "
           "repair rounds mean | repair rounds median [q1, q3] | seconds median | "
           "round-1 cases k/n | round-1 self-test k/n |\n";
    out += "|---|---|---|---|---|---|---|---|---|---|---|---|---|\n";
    return out + rows + "\n";
}

// ---- pairs ----

struct Pair {
    std::size_t first;
    std::size_t second;
};

constexpr std::array<Pair, 3> pairs{{{mcp_arm, python_arm}, {mcp_arm, text_arm}, {text_arm, python_arm}}};

std::map<std::string, bool> first_pass_by_task(const RunList& runs) {
    std::map<std::string, bool> by_task;
    for (const Run* run : runs) {
        by_task[run->task] = run->first_pass;
    }
    return by_task;
}

std::string pair_row(const ArmRuns& arms, const Pair& pair) {
    const std::map<std::string, bool> first = first_pass_by_task(arms[pair.first]);
    const std::map<std::string, bool> second = first_pass_by_task(arms[pair.second]);
    std::int64_t common = 0, both = 0, only_first = 0, only_second = 0, neither = 0;
    for (const auto& [task, first_ok] : first) {
        const auto other = second.find(task);
        if (other == second.end()) {
            continue;
        }
        ++common;
        if (first_ok && other->second) {
            ++both;
        } else if (first_ok) {
            ++only_first;
        } else if (other->second) {
            ++only_second;
        } else {
            ++neither;
        }
    }
    return "| " + std::string(arm_names[pair.first]) + " vs " +
           std::string(arm_names[pair.second]) + " | " + count_text(common) + " | " +
           count_text(both) + " | " + count_text(only_first) + " | " + count_text(only_second) +
           " | " + count_text(neither) + " |\n";
}

// True when some model has a record of the opt-in arm `arm` (azri-skel, azri-compact,
// azri-inferred). Without such a record the Pairs and Diagnostics sections are exactly what
// they were before the arm.
bool has_records(const Models& models, std::size_t arm) {
    for (const auto& [model, arms] : models) {
        if (!arms[arm].empty()) {
            return true;
        }
    }
    return false;
}

std::string render_pairs(const Models& models) {
    const bool skel = has_records(models, skel_arm);
    const bool compact = has_records(models, compact_arm);
    const bool inferred = has_records(models, inferred_arm);
    std::string out = "## Pairs\n\n"
                      "First-pass counts on the tasks both arms ran. `azri-mcp vs azri-text` is the "
                      "tool effect and `azri-text vs python` the language effect.";
    if (skel) {
        out += " `azri-skel vs azri-mcp` is the template effect.";
    }
    if (compact) {
        out += " `azri-compact vs azri-text` is the reference effect.";
    }
    if (inferred) {
        out += " `azri-inferred vs azri-compact` is the inference effect.";
    }
    out += "\n\n";
    for (const auto& [model, arms] : models) {
        out += "### " + model + "\n\n";
        out += "| pair | common tasks | both | only first | only second | neither |\n";
        out += "|---|---|---|---|---|---|\n";
        for (const Pair& pair : pairs) {
            out += pair_row(arms, pair);
        }
        if (skel) {
            out += pair_row(arms, Pair{skel_arm, mcp_arm});
        }
        if (compact) {
            out += pair_row(arms, Pair{compact_arm, text_arm});
        }
        if (inferred) {
            out += pair_row(arms, Pair{inferred_arm, compact_arm});
        }
        out += "\n";
    }
    if (models.empty()) {
        out += "No runs.\n\n";
    }
    return out;
}

// ---- diagnostics ----

struct DiagnosticCount {
    std::string code;
    std::int64_t total = 0;
    std::int64_t runs = 0;
};

std::vector<DiagnosticCount> count_diagnostics(const std::vector<const Run*>& runs) {
    std::map<std::string, DiagnosticCount> by_code;
    for (const Run* run : runs) {
        for (const auto& [code, count] : run->diagnostics) {
            if (count == 0) {
                continue;
            }
            DiagnosticCount& entry = by_code[code];
            entry.code = code;
            entry.total += count;
            ++entry.runs;
        }
    }
    std::vector<DiagnosticCount> sorted;
    for (const auto& [code, entry] : by_code) {
        sorted.push_back(entry);
    }
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const DiagnosticCount& a, const DiagnosticCount& b) { return a.total > b.total; });
    return sorted;
}

std::string render_diagnostics(const Models& models) {
    std::string out = "## Diagnostics\n\n";
    std::vector<std::size_t> shown{text_arm, mcp_arm};
    for (std::size_t optional_arm = skel_arm; optional_arm < arm_names.size(); ++optional_arm) {
        if (has_records(models, optional_arm)) {
            shown.push_back(optional_arm);
        }
    }
    for (const std::size_t arm : shown) {
        RunList runs;
        for (const auto& [model, arms] : models) {
            runs.insert(runs.end(), arms[arm].begin(), arms[arm].end());
        }
        out += "### " + std::string(arm_names[arm]) + "\n\n";
        const std::vector<DiagnosticCount> counts = count_diagnostics(runs);
        if (counts.empty()) {
            out += "No diagnostics.\n\n";
            continue;
        }
        out += "| code | count | runs |\n|---|---|---|\n";
        for (const DiagnosticCount& entry : counts) {
            out += "| " + entry.code + " | " + count_text(entry.total) + " | " +
                   count_text(entry.runs) + " |\n";
        }
        out += "\n";
    }
    return out;
}

// ---- stop gate ----

struct Gate {
    std::string text;
    std::int64_t decided = 0;  // models with n >= 20 in both arms
    std::int64_t ahead = 0;    // of those, the models where azri-mcp is AHEAD of python
    std::int64_t parity = 0;   // ... at PARITY with python
    std::int64_t behind = 0;   // ... BEHIND python
};

enum class Standing { ahead, parity, behind };

bool intervals_overlap(const Interval& a, const Interval& b) {
    return a.low <= b.high && b.low <= a.high;
}

std::int64_t sum_repairs(const RunList& runs) {
    std::int64_t sum = 0;
    for (const Run* run : runs) {
        sum += run->repair_rounds;
    }
    return sum;
}

// azri-mcp against python, by cross-multiplication so that no rate is divided:
//   AHEAD:  first-pass strictly higher, green not lower, mean repair not higher;
//   PARITY: first-pass equal, green not lower, mean repair not higher;
//   BEHIND: anything else.
// Tokens do not take part; they are reported as tokens per green run.
Standing standing_of(const RunList& mcp, const RunList& python) {
    const std::int64_t n1 = size_of(mcp);
    const std::int64_t n2 = size_of(python);
    const std::int64_t first1 = count_flag(mcp, &Run::first_pass);
    const std::int64_t first2 = count_flag(python, &Run::first_pass);
    const bool green_kept = count_flag(mcp, &Run::green) * n2 >= count_flag(python, &Run::green) * n1;
    const bool repair_kept = sum_repairs(mcp) * n2 <= sum_repairs(python) * n1;
    if (!green_kept || !repair_kept || first1 * n2 < first2 * n1) {
        return Standing::behind;
    }
    return first1 * n2 > first2 * n1 ? Standing::ahead : Standing::parity;
}

std::string_view standing_name(Standing standing) {
    switch (standing) {
    case Standing::ahead:
        return "AHEAD";
    case Standing::parity:
        return "PARITY";
    case Standing::behind:
        break;
    }
    return "BEHIND";
}

std::string rate_text(const RunList& runs, bool Run::*flag) {
    return number(static_cast<double>(count_flag(runs, flag)) / static_cast<double>(size_of(runs)),
                  4);
}

void gate_model(const std::string& model, const ArmRuns& arms, Gate& gate) {
    const RunList& mcp = arms[mcp_arm];
    const RunList& python = arms[python_arm];
    const std::int64_t n_mcp = size_of(mcp);
    const std::int64_t n_python = size_of(python);
    gate.text += "### " + model + "\n\n";
    if (n_mcp < min_reported || n_python < min_reported) {
        gate.text += "azri-mcp vs python: n=" + count_text(n_mcp) + " vs " + count_text(n_python) +
                     " (< 20, not reported)\n\n";
        return;
    }
    ++gate.decided;
    const Standing standing = standing_of(mcp, python);
    if (standing == Standing::ahead) {
        ++gate.ahead;
    } else if (standing == Standing::parity) {
        ++gate.parity;
    } else {
        ++gate.behind;
    }
    gate.text += "azri-mcp vs python: first-pass " + rate_text(mcp, &Run::first_pass) + " vs " +
                 rate_text(python, &Run::first_pass) + ", green " + rate_text(mcp, &Run::green) +
                 " vs " + rate_text(python, &Run::green) + ", mean repair " +
                 number(mean(repairs_of(mcp)), 2) + " vs " + number(mean(repairs_of(python)), 2) +
                 ": " + std::string(standing_name(standing)) + "\n\n";
    gate.text += "tokens per green run " + tokens_per_green(mcp) + " vs " +
                 tokens_per_green(python) + "\n\n";
    const bool overlap = intervals_overlap(wilson(count_flag(mcp, &Run::first_pass), n_mcp),
                                           wilson(count_flag(python, &Run::first_pass), n_python));
    gate.text += std::string("Wilson intervals overlap: ") + (overlap ? "yes" : "no") + "\n\n";
}

// The last section of the report, so that the gate verdict is its last line.
std::string render_gate(const Models& models) {
    Gate gate;
    for (const auto& [model, arms] : models) {
        gate_model(model, arms, gate);
    }
    std::string verdict = "stop gate: not decided (n < 20)";
    if (gate.decided > 0) {
        verdict = gate.behind == 0 ? "stop gate: PASS" : "stop gate: FAIL";
    }
    const std::string of = " of " + count_text(gate.decided);
    return "## Stop gate\n\n" + gate.text + "ahead " + count_text(gate.ahead) + of + ", parity " +
           count_text(gate.parity) + of + ", behind " + count_text(gate.behind) + of + "\n\n" +
           verdict + "\n";
}

std::string render_invalid(const std::vector<RecordError>& errors) {
    if (errors.empty()) {
        return "";
    }
    std::string out = "## Unusable records\n\nThese records are left out of every table below.\n\n";
    for (const RecordError& error : errors) {
        out += "- record " + std::to_string(error.index + 1) + ": " + error.reason + "\n";
    }
    return out + "\n";
}

// The chain steps among the usable runs, for the chain section.
std::vector<ChainStepRun> chain_runs(const std::vector<Run>& runs) {
    std::vector<ChainStepRun> rows;
    for (const Run& run : runs) {
        if (!run.chain || run.suite) {  // a suite step is in `## Suites` only
            continue;
        }
        ChainStepRun row;
        row.model = run.model;
        row.arm = run.arm;
        row.chain = *run.chain;
        row.arm_rank = arm_index(run.arm);
        row.step = run.step;
        row.first_pass = run.first_pass;
        row.green = run.green && run.status == "ok";
        row.regression = run.regression;
        row.tokens_total = run.tokens_total;
        row.category = run.category;
        row.after_reset = run.after_reset;
        row.rounds = run.rounds;
        rows.push_back(std::move(row));
    }
    return rows;
}

}  // namespace

std::vector<RecordError> record_errors(const std::vector<Json>& records) {
    std::vector<RecordError> errors;
    std::set<std::string> keys;
    for (std::size_t index = 0; index < records.size(); ++index) {
        Run run;
        std::string reason;
        if (!read_run(records[index], run, reason)) {
            errors.push_back({index, reason});
        } else if (!keys.insert(run.key).second) {
            errors.push_back({index, "duplicate key '" + run.key + "'"});
        }
    }
    return errors;
}

ParsedRecords parse_records(std::string_view text) {
    ParsedRecords out;
    std::vector<Json> parsed;
    std::vector<std::size_t> parsed_lines;
    std::vector<std::pair<std::size_t, std::string>> problems;  // line, reason
    std::size_t line_number = 0;
    std::size_t position = 0;
    while (position < text.size()) {
        ++line_number;
        const std::size_t end = text.find('\n', position);
        if (end == std::string_view::npos) {
            out.torn_line = line_number;
            break;
        }
        std::string_view line = text.substr(position, end - position);
        position = end + 1;
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        std::string error = "empty line";
        std::optional<Json> value;
        if (!line.empty()) {
            value = parse_json(line, &error);
        }
        if (!value) {
            problems.emplace_back(line_number, error);
            continue;
        }
        parsed.push_back(std::move(*value));
        parsed_lines.push_back(line_number);
    }
    std::set<std::size_t> unusable;
    for (const RecordError& error : record_errors(parsed)) {
        unusable.insert(error.index);
        problems.emplace_back(parsed_lines[error.index], error.reason);
    }
    for (std::size_t index = 0; index < parsed.size(); ++index) {
        if (unusable.count(index) == 0) {
            out.records.push_back(std::move(parsed[index]));
            out.lines.push_back(parsed_lines[index]);
        }
    }
    std::stable_sort(problems.begin(), problems.end(),
                     [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& [line, reason] : problems) {
        out.errors.push_back("line " + std::to_string(line) + ": " + reason);
    }
    return out;
}

std::string render_report(const std::vector<Json>& records, const TranscriptReader& transcripts) {
    const Collected data = collect(records);
    const Models models = group(data.runs);
    std::string out = "# AZRI AI benchmark report\n\n";
    out += count_text(static_cast<std::int64_t>(data.runs.size())) + " usable runs of " +
           count_text(static_cast<std::int64_t>(records.size())) + " records. A rate over fewer than " +
           count_text(min_reported) + " runs is not reported; intervals are Wilson 95%.\n\n";
    out += render_invalid(data.errors);
    out += render_table("All tasks", Scope::all, models);
    out += render_table("Brownfield tasks", Scope::brownfield, models);
    out += render_table("Greenfield tasks", Scope::greenfield, models);
    out += render_pairs(models);
    out += render_diagnostics(models);
    out += render_size(records, transcripts);     // "" without an azri-inferred record
    out += render_chains(chain_runs(data.runs));  // "" without chain records
    out += render_suites(records);                // "" without suite records
    out += render_stages(records, transcripts);   // "" without --transcripts
    out += render_sanitizer(records);             // "" without a record with `sanitize`
    out += render_gate(models);
    return out;
}

}  // namespace azri::ai
