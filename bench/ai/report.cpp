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

namespace azri::ai {

namespace {

constexpr double z_value = 1.959963984540054;
// A rate over fewer runs than this is not reported.
constexpr std::int64_t min_reported = 20;

constexpr std::array<std::string_view, 4> arm_names{"python", "cpp", "azri-text", "azri-mcp"};
constexpr std::size_t python_arm = 0;
constexpr std::size_t text_arm = 2;
constexpr std::size_t mcp_arm = 3;

std::size_t arm_index(std::string_view arm) {
    for (std::size_t index = 0; index < arm_names.size(); ++index) {
        if (arm_names[index] == arm) {
            return index;
        }
    }
    return arm_names.size();
}

// The fields of one record that the report reads.
struct Run {
    std::string key, model, arm, task, kind;
    bool first_pass = false;
    bool first_build_ok = false;
    bool green = false;
    std::int64_t repair_rounds = 0;
    std::int64_t tokens_total = 0;
    double seconds = 0.0;
    std::vector<std::pair<std::string, std::int64_t>> diagnostics;
};

bool field_error(std::string& error, std::string_view key, std::string_view wanted) {
    error = "field '" + std::string(key) + "' must be " + std::string(wanted);
    return false;
}

bool get_string(const Json& record, std::string_view key, std::string& out, std::string& error) {
    const Json* value = record.find(key);
    if (value == nullptr || !value->is_string()) {
        return field_error(error, key, "a string");
    }
    out = std::string(*value->as_string());
    return true;
}

bool get_bool(const Json& record, std::string_view key, bool& out, std::string& error) {
    const Json* value = record.find(key);
    if (value == nullptr || !value->is_bool()) {
        return field_error(error, key, "a boolean");
    }
    out = *value->as_bool();
    return true;
}

bool get_count(const Json& record, std::string_view key, std::int64_t& out, std::string& error) {
    const Json* value = record.find(key);
    const std::optional<std::int64_t> number =
        value == nullptr ? std::optional<std::int64_t>() : value->as_int64();
    if (!number || *number < 0) {
        return field_error(error, key, "a non-negative integer");
    }
    out = *number;
    return true;
}

bool get_seconds(const Json& record, std::string_view key, double& out, std::string& error) {
    const Json* value = record.find(key);
    const std::optional<std::string_view> text =
        value == nullptr ? std::optional<std::string_view>() : value->as_number_text();
    double number = 0.0;
    if (text) {
        const char* const last = text->data() + text->size();
        const auto [end, code] = std::from_chars(text->data(), last, number);
        if (code == std::errc() && end == last && std::isfinite(number) && number >= 0.0) {
            out = number;
            return true;
        }
    }
    return field_error(error, key, "a non-negative number");
}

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
    return true;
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

std::string number(double value, int decimals) {
    std::array<char, 64> buffer{};
    const int length = std::snprintf(buffer.data(), buffer.size(), "%.*f", decimals, value);
    return std::string(buffer.data(), length > 0 ? static_cast<std::size_t>(length) : 0U);
}

// At most one decimal, without a trailing `.0`.
std::string compact(double value) {
    std::string text = number(value, 1);
    if (text.size() > 2 && text.compare(text.size() - 2, 2, ".0") == 0) {
        text.resize(text.size() - 2);
    }
    return text;
}

std::string count_text(std::int64_t value) {
    return std::to_string(value);
}

std::string not_reported(std::int64_t n) {
    return "n=" + count_text(n) + " (< 20, not reported)";
}

// `k/n = rate [low, high]`, or the not-reported text when n < 20.
std::string rate_cell(std::int64_t k, std::int64_t n) {
    if (n < min_reported) {
        return not_reported(n);
    }
    const Interval interval = wilson(k, n);
    return count_text(k) + "/" + count_text(n) + " = " +
           number(static_cast<double>(k) / static_cast<double>(n), 4) + " [" +
           number(interval.low, 4) + ", " + number(interval.high, 4) + "]";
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
        models[run.model][arm_index(run.arm)].push_back(&run);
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

std::string table_row(const std::string& model, std::size_t arm, const RunList& runs) {
    const std::int64_t n = size_of(runs);
    const std::string build = arm == python_arm
                                  ? std::string("-")
                                  : rate_cell(count_flag(runs, &Run::first_build_ok), n);
    return "| " + model + " | " + std::string(arm_names[arm]) + " | " + count_text(n) + " | " +
           rate_cell(count_flag(runs, &Run::first_pass), n) + " | " + build + " | " +
           rate_cell(count_flag(runs, &Run::green), n) + " | " +
           quartile_cell(tokens_of(runs)) + " | " + number(mean(repairs_of(runs)), 2) + " | " +
           quartile_cell(repairs_of(runs)) + " | " + compact(quartiles(seconds_of(runs)).median) +
           " |\n";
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
           "green k/n [Wilson 95%] | tokens_total median [q1, q3] | repair rounds mean | "
           "repair rounds median [q1, q3] | seconds median |\n";
    out += "|---|---|---|---|---|---|---|---|---|---|\n";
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

std::string render_pairs(const Models& models) {
    std::string out = "## Pairs\n\n"
                      "First-pass counts on the tasks both arms ran. `azri-mcp vs azri-text` is the "
                      "tool effect and `azri-text vs python` the language effect.\n\n";
    for (const auto& [model, arms] : models) {
        out += "### " + model + "\n\n";
        out += "| pair | common tasks | both | only first | only second | neither |\n";
        out += "|---|---|---|---|---|---|\n";
        for (const Pair& pair : pairs) {
            out += pair_row(arms, pair);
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
    for (const std::size_t arm : {text_arm, mcp_arm}) {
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
    std::int64_t beats = 0;    // of those, the models where azri-mcp BEATS python
};

bool intervals_overlap(const Interval& a, const Interval& b) {
    return a.low <= b.high && b.low <= a.high;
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
    const std::int64_t k_mcp = count_flag(mcp, &Run::first_pass);
    const std::int64_t k_python = count_flag(python, &Run::first_pass);
    const double tokens_mcp = quartiles(tokens_of(mcp)).median;
    const double tokens_python = quartiles(tokens_of(python)).median;
    const double repair_mcp = mean(repairs_of(mcp));
    const double repair_python = mean(repairs_of(python));
    // k1/n1 > k2/n2 without a division, so a tie is never a win.
    const bool beats = k_mcp * n_python > k_python * n_mcp && tokens_mcp < tokens_python &&
                       repair_mcp < repair_python;
    if (beats) {
        ++gate.beats;
    }
    gate.text += "azri-mcp vs python: first-pass " +
                 number(static_cast<double>(k_mcp) / static_cast<double>(n_mcp), 4) + " vs " +
                 number(static_cast<double>(k_python) / static_cast<double>(n_python), 4) +
                 ", median tokens " + compact(tokens_mcp) + " vs " + compact(tokens_python) +
                 ", mean repair " + number(repair_mcp, 2) + " vs " + number(repair_python, 2) +
                 ": " + (beats ? "BEATS" : "DOES NOT BEAT") + "\n\n";
    const bool overlap = intervals_overlap(wilson(k_mcp, n_mcp), wilson(k_python, n_python));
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
        verdict = gate.beats == gate.decided ? "stop gate: PASS" : "stop gate: FAIL";
    }
    return "## Stop gate\n\n" + gate.text + verdict + "\n";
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

}  // namespace

Interval wilson(std::int64_t k, std::int64_t n) {
    if (n <= 0 || k < 0 || k > n) {
        return {0.0, 1.0};
    }
    const double count = static_cast<double>(n);
    const double p = static_cast<double>(k) / count;
    const double z_squared = z_value * z_value;
    const double scale = 1.0 + z_squared / count;
    const double center = (p + z_squared / (2.0 * count)) / scale;
    const double half =
        z_value * std::sqrt(p * (1.0 - p) / count + z_squared / (4.0 * count * count)) / scale;
    return {std::clamp(center - half, 0.0, 1.0), std::clamp(center + half, 0.0, 1.0)};
}

Quartiles quartiles(std::vector<double> values) {
    Quartiles result;
    if (values.empty()) {
        return result;
    }
    std::sort(values.begin(), values.end());
    const std::size_t count = values.size();
    // The 1-based nearest rank ceil(q * count) for q = 1/4 and 3/4, in integers.
    result.q1 = values[std::max<std::size_t>(1, (count + 3) / 4) - 1];
    result.q3 = values[std::max<std::size_t>(1, (3 * count + 3) / 4) - 1];
    const std::size_t middle = count / 2;
    result.median = count % 2 == 1 ? values[middle] : (values[middle - 1] + values[middle]) / 2.0;
    return result;
}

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

std::string render_report(const std::vector<Json>& records) {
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
    out += render_gate(models);
    return out;
}

}  // namespace azri::ai
