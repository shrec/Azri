// The stage section of the report (report_stages.hpp).

#include "report_stages.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <span>
#include <utility>

#include "driver.hpp"
#include "report.hpp"
#include "report_format.hpp"

namespace azri::ai {

namespace {

using report_text::count_text;
using report_text::fraction_cell;
using report_text::number;

// ---- the patterns ----
//
// The table of Docs/measurements/2026-12-07-p3.md, section Report, fixed before
// chains-1 (it is the table of the plan, H-LH5). A change needs a new label.

enum class Match {
    literal,     // the text occurs
    coded,       // the text occurs, directly followed by four digits
    line_start,  // a line starts with the text and goes on after it
};

struct Pattern {
    Stage stage;
    Match how;
    std::string_view text;
};

constexpr std::array<Pattern, 4> azri_patterns{{
    {Stage::static_check, Match::literal, "build failed"},
    {Stage::static_check, Match::coded, "error[AZ-E"},
    {Stage::crash, Match::coded, "AZ-P"},
    {Stage::visible, Match::line_start, "fail "},
}};

constexpr std::array<Pattern, 7> cpp_patterns{{
    {Stage::static_check, Match::literal, "build failed"},
    {Stage::static_check, Match::literal, ": error:"},
    {Stage::static_check, Match::literal, "undefined reference"},
    {Stage::crash, Match::literal, "terminate called"},
    {Stage::crash, Match::literal, "Segmentation fault"},
    {Stage::crash, Match::literal, "Assertion failed"},
    {Stage::visible, Match::line_start, "fail "},
}};

constexpr std::array<Pattern, 6> python_patterns{{
    {Stage::static_check, Match::literal, "build failed"},
    {Stage::static_check, Match::literal, "SyntaxError"},
    {Stage::static_check, Match::literal, "IndentationError"},
    {Stage::static_check, Match::literal, "TabError"},
    {Stage::crash, Match::literal, "Traceback (most recent call last)"},
    {Stage::visible, Match::line_start, "fail "},
}};

constexpr std::size_t digits_after_code = 4;

bool four_digits_follow(std::string_view text, std::size_t from) {
    if (from + digits_after_code > text.size()) {
        return false;
    }
    for (std::size_t index = from; index < from + digits_after_code; ++index) {
        if (text[index] < '0' || text[index] > '9') {
            return false;
        }
    }
    return true;
}

bool matches(std::string_view text, const Pattern& pattern) {
    for (std::size_t at = text.find(pattern.text); at != std::string_view::npos;
         at = text.find(pattern.text, at + 1)) {
        const std::size_t after = at + pattern.text.size();
        switch (pattern.how) {
        case Match::literal:
            return true;
        case Match::coded:
            if (four_digits_follow(text, after)) {
                return true;
            }
            break;
        case Match::line_start:
            if ((at == 0 || text[at - 1] == '\n') && after < text.size() && text[after] != '\n' &&
                text[after] != '\r') {
                return true;
            }
            break;
        }
    }
    return false;
}

std::span<const Pattern> patterns_of(std::string_view arm) {
    const std::optional<Arm> parsed = parse_arm(arm);
    if (!parsed) {
        return {};
    }
    if (is_azri_arm(*parsed)) {
        return azri_patterns;
    }
    // c is compiled by the same driver as cpp, so its build and crash texts are cpp's.
    return *parsed == Arm::cpp || *parsed == Arm::c ? std::span<const Pattern>(cpp_patterns)
                                                    : std::span<const Pattern>(python_patterns);
}

// ---- the transcript ----

bool has_type(const Json& value, std::string_view type) {
    const Json* field = value.find("type");
    return field != nullptr && field->is_string() && *field->as_string() == type;
}

bool has_string(const Json& value, std::string_view key, std::string_view wanted) {
    const Json* field = value.find(key);
    return field != nullptr && field->is_string() && *field->as_string() == wanted;
}

// The text of a tool result's `content`: a string, or the text parts of an array
// joined by LF.
std::string result_text(const Json& content) {
    if (content.is_string()) {
        return std::string(*content.as_string());
    }
    std::string text;
    for (const Json& part : content.items()) {
        const Json* piece = part.find("text");
        if (piece != nullptr && piece->is_string()) {
            text += text.empty() ? "" : "\n";
            text += *piece->as_string();
        }
    }
    return text;
}

// One block of a message: a Bash tool use is remembered by its id, a tool result
// that answers one is collected.
void read_block(const Json& block, std::set<std::string, std::less<>>& bash_ids,
                std::vector<std::string>& results) {
    if (has_type(block, "tool_use") && has_string(block, "name", "Bash")) {
        const Json* id = block.find("id");
        if (id != nullptr && id->is_string()) {
            bash_ids.emplace(*id->as_string());
        }
        return;
    }
    const Json* use = has_type(block, "tool_result") ? block.find("tool_use_id") : nullptr;
    if (use == nullptr || !use->is_string() || !bash_ids.contains(*use->as_string())) {
        return;
    }
    const Json* content = block.find("content");
    results.push_back(content == nullptr ? std::string() : result_text(*content));
}

// ---- the section ----

constexpr std::string_view intro =
    "Stages 1-3 of how early a failure shows (H-LH5), from the transcripts: every tool "
    "result that answers a Bash tool use, that is, one command the model ran inside the "
    "session, is placed at the lowest stage whose pattern it contains (stage 1 static, "
    "stage 2 crash, stage 3 visible) or at none; the patterns are the table of "
    "Docs/measurements/2026-12-07-p3.md, section Report. Tool results classified counts "
    "every such result, none included. A share is the stage's count over the stage 1-3 "
    "total of the row, `-` when that total is 0. Steps with stage k are the records with at "
    "least one stage-k result, k/n over the records whose transcript was read. Transcripts "
    "missing are the records whose transcript file cannot be read, k/n over the records of "
    "the row. Tool results of the azri MCP tools are not Bash results and are not counted. "
    "A row is a model and an arm; a step is a record.\n\n";

struct Tally {
    std::string arm;
    std::int64_t records = 0;
    std::int64_t missing = 0;
    std::int64_t results = 0;                       // Bash tool results, none included
    std::array<std::int64_t, 3> stage_results{};   // stage 1..3
    std::array<std::int64_t, 3> steps_with{};      // records with a stage-k result
};

// Adds the Bash results of one record's transcript (nullopt: missing) to `tally`.
void add_record(Tally& tally, const std::optional<std::string>& transcript) {
    ++tally.records;
    if (!transcript) {
        ++tally.missing;
        return;
    }
    std::array<bool, 3> seen{};
    for (const std::string& text : bash_tool_results(*transcript)) {
        ++tally.results;
        const Stage stage = classify_tool_result(tally.arm, text);
        if (stage != Stage::none) {
            const std::size_t index = static_cast<std::size_t>(stage) - 1;
            ++tally.stage_results[index];
            seen[index] = true;
        }
    }
    for (std::size_t index = 0; index < seen.size(); ++index) {
        tally.steps_with[index] += seen[index] ? 1 : 0;
    }
}

std::string share_cell(std::int64_t count, std::int64_t total) {
    if (total == 0) {
        return "-";
    }
    return number(100.0 * static_cast<double>(count) / static_cast<double>(total), 1) + "%";
}

std::string row_of(const std::string& model, const Tally& tally) {
    const std::int64_t total =
        tally.stage_results[0] + tally.stage_results[1] + tally.stage_results[2];
    const std::int64_t read = tally.records - tally.missing;
    std::string row = "| " + model + " | " + tally.arm + " | " + count_text(tally.results) + " |";
    for (const std::int64_t count : tally.stage_results) {
        row += " " + count_text(count) + " |";
    }
    for (const std::int64_t count : tally.stage_results) {
        row += " " + share_cell(count, total) + " |";
    }
    for (const std::int64_t count : tally.steps_with) {
        row += " " + fraction_cell(count, read) + " |";
    }
    return row + " " + fraction_cell(tally.missing, tally.records) + " |\n";
}

using Arms = std::map<std::size_t, Tally>;  // by arm rank, the report's arm order

// The tallies of the usable records, per model.
std::map<std::string, Arms, std::less<>> tally_records(const std::vector<Json>& records,
                                                       const TranscriptReader& transcripts) {
    std::set<std::size_t> unusable;
    for (const RecordError& error : record_errors(records)) {
        unusable.insert(error.index);
    }
    std::map<std::string, Arms, std::less<>> models;
    for (std::size_t index = 0; index < records.size(); ++index) {
        const Json& record = records[index];
        const Json* key = record.find("key");
        const Json* model = record.find("model");
        const Json* arm = record.find("arm");
        if (unusable.contains(index) || key == nullptr || model == nullptr || arm == nullptr) {
            continue;
        }
        const std::optional<Arm> parsed = parse_arm(*arm->as_string());
        if (!parsed) {
            continue;
        }
        Tally& tally = models[std::string(*model->as_string())][static_cast<std::size_t>(*parsed)];
        tally.arm = std::string(*arm->as_string());
        add_record(tally, transcripts(transcript_file_name(*key->as_string())));
    }
    return models;
}

}  // namespace

Stage classify_tool_result(std::string_view arm, std::string_view text) {
    Stage best = Stage::none;
    for (const Pattern& pattern : patterns_of(arm)) {
        if ((best == Stage::none || pattern.stage < best) && matches(text, pattern)) {
            best = pattern.stage;
        }
    }
    return best;
}

std::vector<std::string> bash_tool_results(std::string_view transcript) {
    std::vector<std::string> results;
    std::set<std::string, std::less<>> bash_ids;
    std::size_t position = 0;
    while (position < transcript.size()) {
        const std::size_t end = transcript.find('\n', position);
        std::string_view line = transcript.substr(
            position, end == std::string_view::npos ? std::string_view::npos : end - position);
        position = end == std::string_view::npos ? transcript.size() : end + 1;
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        std::string error;
        const std::optional<Json> event = line.empty() ? std::nullopt : parse_json(line, &error);
        const Json* message = event ? event->find("message") : nullptr;
        const Json* content = message == nullptr ? nullptr : message->find("content");
        if (content == nullptr) {
            continue;
        }
        for (const Json& block : content->items()) {
            read_block(block, bash_ids, results);
        }
    }
    return results;
}

std::string transcript_file_name(std::string_view key) {
    return key_dir(key) + ".jsonl";
}

std::string render_stages(const std::vector<Json>& records, const TranscriptReader& transcripts) {
    if (!transcripts) {
        return "";
    }
    std::string rows;
    for (const auto& [model, arms] : tally_records(records, transcripts)) {
        for (const auto& [rank, tally] : arms) {
            rows += row_of(model, tally);
        }
    }
    std::string out = "## Stages\n\n" + std::string(intro);
    if (rows.empty()) {
        return out + "No runs.\n\n";
    }
    out += "| model | arm | tool results classified | stage 1 static | stage 2 crash | "
           "stage 3 visible | stage 1 share | stage 2 share | stage 3 share | "
           "steps with stage 1 k/n | steps with stage 2 k/n | steps with stage 3 k/n | "
           "transcripts missing k/n |\n";
    out += "|---|---|---|---|---|---|---|---|---|---|---|---|---|\n";
    return out + rows + "\n";
}

}  // namespace azri::ai
