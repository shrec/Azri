// The size section of the report (report_size.hpp).

#include "report_size.hpp"

#include <algorithm>
#include <chrono>
#include <map>
#include <set>
#include <utility>

#include "azri/diag.hpp"
#include "azri/lexer.hpp"
#include "azri/parser.hpp"
#include "azri/source.hpp"
#include "driver.hpp"
#include "final_program.hpp"
#include "report.hpp"
#include "report_format.hpp"

namespace azri::ai {

namespace {

using report_text::count_text;
using report_text::fraction_cell;
using report_text::number;

constexpr std::size_t inferred_rank = static_cast<std::size_t>(Arm::azri_inferred);

// The fields of one usable AZRI record that this section reads.
struct Entry {
    std::string key;
    std::optional<std::int64_t> output_tokens;  // absent in an older record
    bool green_final = false;                    // status ok and some round passed every case
};

using Rows = std::map<std::pair<std::string, std::size_t>, std::vector<Entry>>;  // model, arm rank

std::optional<std::string_view> text_field(const Json& record, std::string_view name) {
    const Json* value = record.find(name);
    return value == nullptr ? std::nullopt : value->as_string();
}

Rows collect_rows(const std::vector<Json>& records) {
    std::set<std::size_t> unusable;
    for (const RecordError& error : record_errors(records)) {
        unusable.insert(error.index);
    }
    Rows rows;
    for (std::size_t index = 0; index < records.size(); ++index) {
        const Json& record = records[index];
        const std::optional<std::string_view> arm_text = text_field(record, "arm");
        const std::optional<std::string_view> model = text_field(record, "model");
        const std::optional<std::string_view> key = text_field(record, "key");
        const std::optional<Arm> arm = arm_text ? parse_arm(*arm_text) : std::nullopt;
        if (unusable.contains(index) || !arm || !model || !key || !is_azri_arm(*arm)) {
            continue;
        }
        Entry entry;
        entry.key = std::string(*key);
        const Json* output = record.find("tokens_output");
        const std::optional<std::int64_t> count =
            output == nullptr ? std::nullopt : output->as_int64();
        if (count && *count >= 0) {
            entry.output_tokens = count;
        }
        const Json* green = record.find("green");
        entry.green_final = green != nullptr && green->as_bool().value_or(false) &&
                            text_field(record, "status").value_or("ok") == "ok";
        rows[{std::string(*model), static_cast<std::size_t>(*arm)}].push_back(std::move(entry));
    }
    return rows;
}

// At most one decimal, without a trailing `.0`.
std::string median_text(const std::vector<double>& values, int decimals) {
    std::string text = number(quartiles(values).median, decimals);
    if (decimals == 1 && text.size() > 2 && text.compare(text.size() - 2, 2, ".0") == 0) {
        text.resize(text.size() - 2);
    }
    return text;
}

struct Cells {
    std::string output = "n/a";
    std::string read = "-";
    std::string bytes = "n/a";
    std::string tokens = "n/a";
    std::string time = "n/a";
};

Cells row_cells(const std::vector<Entry>& entries, const TranscriptReader& programs) {
    Cells cells;
    std::vector<double> outputs;
    std::vector<double> bytes;
    std::vector<double> tokens;
    std::vector<double> times;
    std::int64_t green = 0;
    for (const Entry& entry : entries) {
        if (entry.output_tokens) {
            outputs.push_back(static_cast<double>(*entry.output_tokens));
        }
        if (!entry.green_final) {
            continue;
        }
        ++green;
        const std::optional<std::string> text =
            programs ? programs(final_program_name(entry.key)) : std::nullopt;
        const std::optional<ProgramShape> shape =
            text ? measure_program(*text) : std::optional<ProgramShape>();
        if (shape) {
            bytes.push_back(static_cast<double>(shape->bytes));
            tokens.push_back(static_cast<double>(shape->tokens));
            times.push_back(shape->microseconds);
        }
    }
    if (outputs.size() == entries.size()) {
        cells.output = median_text(outputs, 1);
    }
    const std::int64_t read = static_cast<std::int64_t>(bytes.size());
    cells.read = fraction_cell(read, green);
    if (green > 0 && read == green) {
        cells.bytes = median_text(bytes, 1);
        cells.tokens = median_text(tokens, 1);
        cells.time = median_text(times, 2);
    }
    return cells;
}

}  // namespace

std::optional<ProgramShape> measure_program(std::string_view text, int repetitions) {
    const SourceFile file("main.azr", std::string(text));
    ProgramShape shape;
    shape.bytes = text.size();
    std::vector<double> times;
    volatile std::size_t sink_total = 0;  // keeps every repetition observable
    for (int repetition = 0; repetition < std::max(repetitions, 1); ++repetition) {
        DiagnosticSink sink;
        const auto start = std::chrono::steady_clock::now();
        const std::vector<Token> tokens = lex(file, sink);
        const ast::File tree = parse(file, tokens, sink);
        const auto stop = std::chrono::steady_clock::now();
        (void)tree;
        if (sink.has_errors()) {
            return std::nullopt;
        }
        shape.tokens = tokens.size();
        sink_total = sink_total + tokens.size() + sink.all().size();
        times.push_back(std::chrono::duration<double, std::micro>(stop - start).count());
    }
    shape.microseconds = quartiles(times).median;
    return shape;
}

std::string render_size(const std::vector<Json>& records, const TranscriptReader& programs) {
    const Rows rows = collect_rows(records);
    const bool inferred = std::any_of(rows.begin(), rows.end(), [](const auto& row) {
        return row.first.second >= inferred_rank;  // a retired arm (retired_arms) is last
    });
    if (!inferred) {
        return "";
    }
    std::string out =
        "## Output and program size\n\n"
        "Output tokens are the median `tokens_output` over every run of the row. The program "
        "columns are medians over the green final programs of the row, read from the files "
        "`<key with / replaced by _>.azr` of the transcripts directory (`--transcripts`); lexer "
        "tokens count the newline and end_of_file tokens, and lex+parse time is the median of " +
        count_text(parse_repetitions) +
        " repetitions of each program, in microseconds, then the median over the programs. A "
        "cell that the records or files cannot give for every run of the row is `n/a`.\n\n"
        "| model | arm | runs | output tokens median | green programs read k/n | source bytes "
        "median | lexer tokens median | lex+parse time median (us) |\n"
        "|---|---|---|---|---|---|---|---|\n";
    for (const auto& [id, entries] : rows) {
        const Cells cells = row_cells(entries, programs);
        out += "| " + id.first + " | " + std::string(arm_name(static_cast<Arm>(id.second))) +
               " | " + count_text(static_cast<std::int64_t>(entries.size())) + " | " +
               cells.output + " | " + cells.read + " | " + cells.bytes + " | " + cells.tokens +
               " | " + cells.time + " |\n";
    }
    return out + "\n";
}

}  // namespace azri::ai
