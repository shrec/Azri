// Tests of the azri-inferred part of the AI benchmark report (bench/ai/report.hpp,
// bench/ai/report_size.hpp): the arm's place in the table, the pair and the diagnostics, and
// the section "Output and program size" (output tokens, source bytes, lexer tokens and
// lex+parse time, with n/a for what the records and files cannot give). Split from
// ai_report_test.cpp to keep both files small.

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <doctest.h>

#include "ai/report.hpp"
#include "ai/report_size.hpp"
#include "azri/json.hpp"

namespace {

using azri::Json;

bool size_has(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

// One run record in the plan's format.
std::string size_record_text(const std::string& model, const std::string& arm,
                             const std::string& task, bool first_pass, int repair, int tokens,
                             const std::string& kind = "brownfield",
                             const std::string& diagnostics = "{}") {
    const std::string flag = first_pass ? "true" : "false";
    const std::string green = repair < 4 ? "true" : "false";
    return R"({"key":")" + model + "/" + arm + "/" + task + R"(","label":"t","task":")" + task +
           R"(","kind":")" + kind + R"(","category":"bugfix","project":null,"arm":")" + arm +
           R"(","model":")" + model + R"(","seed":1,"order":1,"started":"2026-12-07T10:00:00Z",)" +
           R"("status":"ok","error":"","reference_bytes":null,"rounds":[],"first_pass":)" + flag +
           R"(,"first_build_ok":true,"green":)" + green + R"(,"repair_rounds":)" +
           std::to_string(repair) + R"(,"tokens_input":1,"tokens_output":1,"tokens_total":)" +
           std::to_string(tokens) + R"(,"seconds":12.5,"diagnostics":)" + diagnostics + "}";
}

Json size_parsed(const std::string& text) {
    std::string error;
    const std::optional<Json> value = azri::parse_json(text, &error);
    REQUIRE_MESSAGE(value.has_value(), error);
    return *value;
}

}  // namespace

// azri-inferred is opt-in too: without a record of it the report is what it was, with no
// mention of the arm and no size section, even when the transcripts directory is given.
TEST_CASE("a report without azri-inferred records does not mention the arm") {
    std::vector<Json> records;
    for (const char* arm : {"python", "cpp", "azri-text", "azri-mcp", "azri-skel", "azri-compact"}) {
        records.push_back(size_parsed(size_record_text("m", arm, "t0", true, 0, 100)));
    }
    const azri::ai::TranscriptReader reader = [](const std::string&) {
        return std::optional<std::string>("x");
    };
    for (const std::string& report :
         {azri::ai::render_report(records), azri::ai::render_report(records, reader)}) {
        CHECK_FALSE(size_has(report, "azri-inferred"));
        CHECK_FALSE(size_has(report, "inference effect"));
        CHECK_FALSE(size_has(report, "Output and program size"));
    }
}

TEST_CASE("the report lists azri-inferred after azri-compact and adds the pair azri-inferred vs azri-compact") {
    std::vector<Json> records;
    for (const char* arm : {"python", "cpp", "azri-text", "azri-mcp", "azri-skel", "azri-compact"}) {
        records.push_back(size_parsed(size_record_text("m", arm, "t0", true, 0, 100)));
    }
    // The inferred run failed first time (one repair round) and met AZ-E0104 twice.
    records.push_back(size_parsed(size_record_text("m", "azri-inferred", "t0", false, 1, 100,
                                                   "brownfield", R"({"AZ-E0104":2})")));
    CHECK(azri::ai::record_errors(records).empty());
    const std::string report = azri::ai::render_report(records);
    CHECK(size_has(report, "7 usable runs of 7 records."));

    // Table rows: azri-inferred comes after azri-compact.
    const std::size_t compact_row = report.find("| m | azri-compact | 1 |");
    const std::size_t inferred_row = report.find("| m | azri-inferred | 1 |");
    REQUIRE((compact_row != std::string::npos));
    REQUIRE((inferred_row != std::string::npos));
    CHECK((compact_row < inferred_row));

    // Pairs: the reference effect, then the inference effect (inferred first, compact second).
    CHECK(size_has(report, " `azri-compact vs azri-text` is the reference effect."
                           " `azri-inferred vs azri-compact` is the inference effect.\n\n### m\n"));
    CHECK(size_has(report, "| azri-compact vs azri-text | 1 | 1 | 0 | 0 | 0 |\n"
                           "| azri-inferred vs azri-compact | 1 | 0 | 0 | 1 | 0 |\n\n"));

    // Diagnostics: azri-inferred after azri-compact, with its own counts.
    const std::size_t diag = report.find("## Diagnostics");
    REQUIRE((diag != std::string::npos));
    const std::string diagnostics = report.substr(diag);
    CHECK((diagnostics.find("### azri-compact") < diagnostics.find("### azri-inferred")));
    CHECK(size_has(diagnostics,
                   "### azri-inferred\n\n| code | count | runs |\n|---|---|---|\n| AZ-E0104 | 2 | 1 |\n"));

    // The size section comes after the diagnostics and before the stop gate.
    const std::size_t size_at = report.find("## Output and program size");
    REQUIRE((size_at != std::string::npos));
    CHECK((diag < size_at));
    CHECK((size_at < report.find("## Stop gate")));

    // The stop gate is azri-mcp vs python and does not change.
    const std::string without = azri::ai::render_report(
        std::vector<Json>(records.begin(), records.end() - 1));
    CHECK_FALSE(size_has(without, "azri-inferred"));
    CHECK(report.substr(report.find("## Stop gate")) == without.substr(without.find("## Stop gate")));
}

namespace {

// `text` (a record_text record) with `output` as the value of tokens_output.
std::string with_output(std::string text, const std::string& output) {
    const std::string field = R"("tokens_output":1,)";
    const std::size_t at = text.find(field);
    REQUIRE((at != std::string::npos));
    text.replace(at, field.size(), R"("tokens_output":)" + output + ",");
    return text;
}

// A transcripts directory of files: a name it does not hold cannot be read.
azri::ai::TranscriptReader directory_of(std::map<std::string, std::string> files) {
    return [files = std::move(files)](const std::string& name) -> std::optional<std::string> {
        const auto found = files.find(name);
        if (found == files.end()) {
            return std::nullopt;
        }
        return found->second;
    };
}

// The program of tests/ai_fixtures/fake/round2: it lexes and parses without a diagnostic.
const std::string green_program =
    "module Main\n"
    "\n"
    "entry main() -> ExitCode\n"
    "effects: io.stdout, process\n"
    "{\n"
    "    let words: List<String> = args()\n"
    "    let mut index: Int64 = words.length()\n"
    "    while index > 0 {\n"
    "        index = index - 1\n"
    "        print(text: words[index].clone())\n"
    "    }\n"
    "    return ExitCode.Success\n"
    "}\n";

// The text of the size section of `report`, up to the next section.
std::string size_section(const std::string& report) {
    const std::size_t at = report.find("## Output and program size");
    REQUIRE((at != std::string::npos));
    const std::size_t end = report.find("\n## ", at + 1);
    return report.substr(at, end == std::string::npos ? std::string::npos : end - at);
}

// The row of `model` and `arm` in the size section, without its LF.
std::string size_row(const std::string& report, const std::string& model, const std::string& arm) {
    const std::string section = size_section(report);
    const std::string start = "| " + model + " | " + arm + " | ";
    const std::size_t at = section.find(start);
    REQUIRE((at != std::string::npos));
    return section.substr(at, section.find('\n', at) - at);
}

// compact: two green runs with 120 and 80 output tokens; inferred: one green run with 60 and
// one that never turned green with 40.
std::vector<Json> size_records() {
    std::vector<Json> records;
    records.push_back(size_parsed(
        with_output(size_record_text("m", "azri-compact", "t0", true, 0, 100), "120")));
    records.push_back(size_parsed(
        with_output(size_record_text("m", "azri-compact", "t1", true, 0, 100), "80")));
    records.push_back(size_parsed(
        with_output(size_record_text("m", "azri-inferred", "t0", true, 0, 100), "60")));
    records.push_back(size_parsed(
        with_output(size_record_text("m", "azri-inferred", "t1", false, 4, 100), "40")));
    records.push_back(size_parsed(size_record_text("m", "python", "t0", true, 0, 100)));
    return records;
}

}  // namespace

TEST_CASE("the size section: output tokens, source bytes, lexer tokens and lex+parse time") {
    const std::string size = std::to_string(green_program.size());
    const azri::ai::TranscriptReader programs =
        directory_of({{"m_azri-compact_t0.azr", green_program},
                      {"m_azri-compact_t1.azr", green_program},
                      {"m_azri-inferred_t0.azr", green_program}});
    const std::string report = azri::ai::render_report(size_records(), programs);
    const std::string section = size_section(report);
    CHECK(size_has(section, "| model | arm | runs | output tokens median | green programs read k/n | "
                            "source bytes median | lexer tokens median | lex+parse time median (us) |\n"));
    // Output tokens: the median over every run of the row. The rest: the green final programs.
    const std::string compact_row = size_row(report, "m", "azri-compact");
    const std::string inferred_row = size_row(report, "m", "azri-inferred");
    CHECK(size_has(compact_row, "| m | azri-compact | 2 | 100 | 2/2 | " + size + " | "));
    CHECK(size_has(inferred_row, "| m | azri-inferred | 2 | 50 | 1/1 | " + size + " | "));
    CHECK_FALSE(size_has(compact_row, "n/a"));
    CHECK_FALSE(size_has(inferred_row, "n/a"));
    // The row of a language that is no AZRI arm is not in the section.
    CHECK_FALSE(size_has(section, "| python |"));
    // The 20 repetitions are the report's, not the record's.
    CHECK(azri::ai::parse_repetitions == 20);
}

TEST_CASE("the size section prints n/a for what the records and files cannot give") {
    // Without --transcripts no program can be read: output tokens only.
    const std::string no_programs = azri::ai::render_report(size_records());
    CHECK(size_has(size_row(no_programs, "m", "azri-compact"),
                   "| m | azri-compact | 2 | 100 | 0/2 | n/a | n/a | n/a |"));
    // A row whose one green program cannot be read has no program column to give.
    CHECK(size_has(size_row(no_programs, "m", "azri-inferred"),
                   "| m | azri-inferred | 2 | 50 | 0/1 | n/a | n/a | n/a |"));

    // One of two green programs missing: the medians are never taken over the one that is there.
    const std::string half = azri::ai::render_report(
        size_records(), directory_of({{"m_azri-compact_t0.azr", green_program}}));
    CHECK(size_has(size_row(half, "m", "azri-compact"),
                   "| m | azri-compact | 2 | 100 | 1/2 | n/a | n/a | n/a |"));

    // A program that does not lex and parse is not measured.
    const std::string broken = azri::ai::render_report(
        size_records(), directory_of({{"m_azri-compact_t0.azr", "entry {{{ @\n"},
                                      {"m_azri-compact_t1.azr", green_program}}));
    CHECK(size_has(size_row(broken, "m", "azri-compact"),
                   "| m | azri-compact | 2 | 100 | 1/2 | n/a | n/a | n/a |"));

    // A row with no green final run at all.
    std::vector<Json> only_failed;
    only_failed.push_back(size_parsed(
        with_output(size_record_text("m", "azri-inferred", "t1", false, 4, 100), "40")));
    const std::string failed = azri::ai::render_report(only_failed);
    CHECK(size_has(size_row(failed, "m", "azri-inferred"),
                   "| m | azri-inferred | 1 | 40 | - | n/a | n/a | n/a |"));

    // A record without the output token count: n/a, not a median over the others.
    std::vector<Json> missing = size_records();
    missing.push_back(size_parsed(
        with_output(size_record_text("m", "azri-inferred", "t2", true, 0, 100), "null")));
    const std::string missing_report = azri::ai::render_report(missing);
    CHECK(azri::ai::record_errors(missing).empty());
    CHECK(size_has(size_row(missing_report, "m", "azri-inferred"),
                   "| m | azri-inferred | 3 | n/a | 0/2 | n/a | n/a | n/a |"));
}

TEST_CASE("the program measure counts bytes and tokens and fails on a program with errors") {
    const std::optional<azri::ai::ProgramShape> shape =
        azri::ai::measure_program(green_program, 3);
    REQUIRE(shape.has_value());
    CHECK(shape->bytes == green_program.size());
    CHECK(shape->tokens > 0);
    CHECK(shape->microseconds >= 0.0);
    CHECK_FALSE(azri::ai::measure_program("entry {{{ @\n", 1).has_value());
}
