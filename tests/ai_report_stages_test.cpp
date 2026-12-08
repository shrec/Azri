// Tests of the stage section of the AI benchmark report (bench/ai/report_stages.hpp):
// every pattern of every language (the table of Docs/measurements/2026-12-07-p3.md,
// section Report), neutral output, the Bash tool results of a stream-json transcript,
// and the rendered section on the fixture transcripts of tests/ai_fixtures/stages.
// The fixture transcripts are hand-written in the CLI's stream-json event shape, not
// recorded from a real session.

#include <cstddef>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <doctest.h>

#include "ai/report.hpp"
#include "ai/report_stages.hpp"
#include "azri/json.hpp"

namespace {

using azri::Json;
using azri::ai::bash_tool_results;
using azri::ai::classify_tool_result;
using azri::ai::render_report;
using azri::ai::render_stages;
using azri::ai::Stage;
using azri::ai::TranscriptReader;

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

constexpr std::string_view table_head =
    "| model | arm | tool results classified | stage 1 static | stage 2 crash | "
    "stage 3 visible | stage 1 share | stage 2 share | stage 3 share | "
    "steps with stage 1 k/n | steps with stage 2 k/n | steps with stage 3 k/n | "
    "transcripts missing k/n |\n"
    "|---|---|---|---|---|---|---|---|---|---|---|---|---|\n";

bool is(std::string_view arm, std::string_view text, Stage stage) {
    return classify_tool_result(arm, text) == stage;
}

std::optional<std::string> read_text(const std::string& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return std::nullopt;
    }
    return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

const std::string fixtures = std::string(AZRI_SOURCE_DIR) + "/tests/ai_fixtures/stages";

TranscriptReader fixture_transcripts() {
    return [](const std::string& name) { return read_text(fixtures + "/transcripts/" + name); };
}

std::string fixture_runs_text() {
    const std::optional<std::string> text = read_text(fixtures + "/runs.jsonl");
    REQUIRE(text.has_value());
    return *text;
}

std::vector<Json> fixture_records(const std::string& text) {
    const azri::ai::ParsedRecords parsed = azri::ai::parse_records(text);
    REQUIRE(parsed.errors.empty());
    return parsed.records;
}

// The section "## Stages" of a report: up to the stop gate.
std::string stages_of(const std::string& report) {
    const std::size_t begin = report.find("## Stages\n\n");
    const std::size_t end = report.find("## Stop gate");
    REQUIRE(begin != std::string::npos);
    REQUIRE(end != std::string::npos);
    REQUIRE(begin < end);
    return report.substr(begin, end - begin);
}

}  // namespace

TEST_CASE("AZRI patterns: build failed, error[AZ-E and four digits, AZ-P and four digits") {
    for (const std::string_view arm : {"azri-text", "azri-mcp", "azri-skel", "azri-compact"}) {
        CHECK(is(arm, "build failed\n", Stage::static_check));
        CHECK(is(arm, "error[AZ-E0301]: main.azr:4:5: unknown name 'x'\n", Stage::static_check));
        CHECK(is(arm, "panic[AZ-P0004]: main.azr:9:5: require failed\n", Stage::crash));
        CHECK(is(arm, "panic[AZ-P0010]: main.azr:1:1: step limit\n", Stage::crash));
        CHECK(is(arm, "fail add\n  expected exit 0, got 4\n", Stage::visible));
    }
}

TEST_CASE("AZRI near misses are none") {
    CHECK(is("azri-text", "error[AZ-E03]: too few digits\n", Stage::none));
    CHECK(is("azri-text", "error[AZ-Exxxx]: not digits\n", Stage::none));
    CHECK(is("azri-text", "warning[AZ-W0001]: unreachable function\n", Stage::none));
    CHECK(is("azri-text", "AZ-P12\n", Stage::none));
    CHECK(is("azri-text", "AZ-E0301 without the error[ opening\n", Stage::none));
    // Other languages' patterns do not apply to AZRI.
    CHECK(is("azri-text", "SyntaxError\nTraceback (most recent call last)\n", Stage::none));
    CHECK(is("azri-text", "main.cpp:5:3: error: x\nSegmentation fault\n", Stage::none));
}

TEST_CASE("C++ patterns: compiler and linker errors, terminate, segmentation fault, assertion") {
    CHECK(is("cpp", "build failed\n", Stage::static_check));
    CHECK(is("cpp", "main.cpp:5:3: error: 'x' was not declared in this scope\n", Stage::static_check));
    CHECK(is("cpp", "clang: main.cpp:1:1: error: expected unqualified-id\n", Stage::static_check));
    CHECK(is("cpp", "main.o: in function `main': undefined reference to `foo()'\n", Stage::static_check));
    CHECK(is("cpp", "terminate called after throwing an instance of 'std::out_of_range'\n", Stage::crash));
    CHECK(is("cpp", "Segmentation fault\n", Stage::crash));
    CHECK(is("cpp", "Assertion failed: n > 0, file main.cpp, line 9\n", Stage::crash));
    CHECK(is("cpp", "fail zero\n  expected exit 0, got 1\n", Stage::visible));
}

TEST_CASE("C++ near misses are none, a crash code under fail is a visible failure") {
    CHECK(is("cpp", "error: no leading colon\n", Stage::none));
    CHECK(is("cpp", "SyntaxError\nTraceback (most recent call last)\nAZ-P0004\n", Stage::none));
    // The runner shows only the exit code, so a crash it runs counts as stage 3 in every
    // language alike (the plan's note under the stage table).
    CHECK(is("cpp", "fail zero\n  expected exit 0, got -1073741819\n", Stage::visible));
    CHECK(is("cpp", "fail zero\n  expected exit 0, got 139\n", Stage::visible));
}

TEST_CASE("Python patterns: SyntaxError, IndentationError, TabError, Traceback") {
    CHECK(is("python", "build failed\n", Stage::static_check));
    CHECK(is("python", "SyntaxError: '(' was never closed\n", Stage::static_check));
    CHECK(is("python", "IndentationError: unexpected indent\n", Stage::static_check));
    CHECK(is("python", "TabError: inconsistent use of tabs and spaces\n", Stage::static_check));
    CHECK(is("python", "Traceback (most recent call last):\n  File \"main.py\", line 7\n", Stage::crash));
    CHECK(is("python", "fail zero\n  expected exit 0, got 1\n", Stage::visible));
    CHECK(is("python", "main.cpp:5:3: error: x\nAZ-P0004\nSegmentation fault\n", Stage::none));
    CHECK(is("python", "Traceback (most recent\n", Stage::none));
}

TEST_CASE("neutral output is none in every language") {
    for (const std::string_view arm :
         {"python", "cpp", "azri-text", "azri-mcp", "azri-skel", "azri-compact"}) {
        CHECK(is(arm, "", Stage::none));
        CHECK(is(arm, "pass zero\n1/1 passed\n", Stage::none));
        CHECK(is(arm, "3\n", Stage::none));
        // `fail` must start a line and be followed by a case name.
        CHECK(is(arm, "  fail zero\n", Stage::none));
        CHECK(is(arm, "this will fail\n", Stage::none));
        CHECK(is(arm, "fail \n", Stage::none));
        CHECK(is(arm, "fail", Stage::none));
    }
    CHECK(is("rust", "build failed\nfail zero\n", Stage::none));
    CHECK(is("", "build failed\n", Stage::none));
}

TEST_CASE("the first matching stage wins: static, then crash, then visible") {
    CHECK(is("cpp", "fail zero\nSegmentation fault\nmain.cpp:1:1: error: x\n", Stage::static_check));
    CHECK(is("python", "fail zero\nTraceback (most recent call last):\n", Stage::crash));
    CHECK(is("azri-mcp", "fail one\npanic[AZ-P0005]: x\n", Stage::crash));
    CHECK(is("azri-mcp", "pass one\nfail two\n", Stage::visible));
}

TEST_CASE("bash_tool_results keeps the results that answer a Bash tool use, in order") {
    const std::string transcript =
        R"({"type":"system","subtype":"init"})" "\r\n"
        "not json\n"
        "\n"
        R"({"type":"assistant","message":{"content":[{"type":"tool_use","id":"a","name":"Bash","input":{"command":"bash test.sh"}},{"type":"tool_use","id":"b","name":"Edit","input":{}}]}})" "\r\n"
        R"({"type":"user","message":{"content":[{"type":"tool_result","tool_use_id":"b","content":"edit result"},{"type":"tool_result","tool_use_id":"a","is_error":true,"content":"first"}]}})" "\n"
        R"({"type":"user","message":{"content":[{"type":"tool_result","tool_use_id":"never-used","content":"unknown id"}]}})" "\n"
        R"({"type":"assistant","message":{"content":[{"type":"text","text":"Bash"},{"type":"tool_use","id":"c","name":"Bash","input":{}}]}})" "\n"
        R"({"type":"user","message":{"content":[{"type":"tool_result","tool_use_id":"c","content":[{"type":"text","text":"one"},{"type":"image"},{"type":"text","text":"two"}]}]}})" "\n"
        R"({"type":"assistant","message":{"content":[{"type":"tool_use","id":"d","name":"Bash","input":{}}]}})" "\n"
        R"({"type":"user","message":{"content":[{"type":"tool_result","tool_use_id":"d"}]}})" "\n"
        R"({"type":"user","message":{"content":"a plain string"}})" "\n"
        R"({"type":"result","subtype":"success"})";
    const std::vector<std::string> results = bash_tool_results(transcript);
    REQUIRE(results.size() == 3);
    CHECK(results[0] == "first");
    CHECK(results[1] == "one\ntwo");
    CHECK(results[2].empty());
    CHECK(bash_tool_results("").empty());
    CHECK(bash_tool_results("{\"type\":\"result\"}").empty());
}

TEST_CASE("the transcript of a record is its key with / replaced by _ and .jsonl") {
    CHECK(azri::ai::transcript_file_name("claude-sonnet-5-5/azri-text/t1") ==
          "claude-sonnet-5-5_azri-text_t1.jsonl");
    CHECK(azri::ai::transcript_file_name("opencode-go/glm-5.3/python/ledger-chain-2") ==
          "opencode-go_glm-5.3_python_ledger-chain-2.jsonl");
}

TEST_CASE("the section on the fixture transcripts, with one transcript missing") {
    const std::vector<Json> records = fixture_records(fixture_runs_text());
    REQUIRE(records.size() == 5);
    const std::string expected =
        "## Stages\n\n" + std::string(intro) + std::string(table_head) +
        "| claude-sonnet-5-5 | python | 4 | 1 | 1 | 1 | 33.3% | 33.3% | 33.3% | 1/1 | 1/1 | 1/1 | 0/1 |\n"
        "| claude-sonnet-5-5 | cpp | 4 | 1 | 2 | 1 | 25.0% | 50.0% | 25.0% | 1/1 | 1/1 | 1/1 | 0/1 |\n"
        "| claude-sonnet-5-5 | azri-text | 6 | 1 | 1 | 3 | 20.0% | 20.0% | 60.0% | 1/2 | 1/2 | 2/2 | 0/2 |\n"
        "| claude-sonnet-5-5 | azri-mcp | 0 | 0 | 0 | 0 | - | - | - | - | - | - | 1/1 |\n"
        "\n";
    CHECK(render_stages(records, fixture_transcripts()) == expected);
    CHECK(stages_of(render_report(records, fixture_transcripts())) == expected);
}

TEST_CASE("every transcript missing is counted, never an error") {
    const std::vector<Json> records = fixture_records(fixture_runs_text());
    const TranscriptReader none = [](const std::string&) { return std::optional<std::string>(); };
    const std::string expected =
        "## Stages\n\n" + std::string(intro) + std::string(table_head) +
        "| claude-sonnet-5-5 | python | 0 | 0 | 0 | 0 | - | - | - | - | - | - | 1/1 |\n"
        "| claude-sonnet-5-5 | cpp | 0 | 0 | 0 | 0 | - | - | - | - | - | - | 1/1 |\n"
        "| claude-sonnet-5-5 | azri-text | 0 | 0 | 0 | 0 | - | - | - | - | - | - | 2/2 |\n"
        "| claude-sonnet-5-5 | azri-mcp | 0 | 0 | 0 | 0 | - | - | - | - | - | - | 1/1 |\n"
        "\n";
    CHECK(render_stages(records, none) == expected);
}

TEST_CASE("without --transcripts the report is unchanged, with it only the section is added") {
    const std::vector<Json> records = fixture_records(fixture_runs_text());
    const std::string plain = render_report(records);
    CHECK(plain == render_report(records, TranscriptReader()));
    CHECK(plain.find("Stages") == std::string::npos);
    CHECK(render_stages(records, TranscriptReader()).empty());
    std::string with = render_report(records, fixture_transcripts());
    const std::string section = stages_of(with);
    with.erase(with.find(section), section.size());
    CHECK(with == plain);
    CHECK(render_report(records, fixture_transcripts()).ends_with("stop gate: not decided (n < 20)\n"));
}

TEST_CASE("the section follows the chain section and precedes the stop gate") {
    std::string text = fixture_runs_text();
    const std::string tail = R"("diagnostics":{}})";
    const std::size_t at = text.find(tail);
    REQUIRE(at != std::string::npos);
    text.replace(at, tail.size(),
                 R"("diagnostics":{},"chain":"c1","step":1,"after_reset":false,"carried_failed":[]})");
    const std::string report = render_report(fixture_records(text), fixture_transcripts());
    const std::size_t chains = report.find("## Chains\n\n");
    const std::size_t stages = report.find("## Stages\n\n");
    const std::size_t gate = report.find("## Stop gate\n\n");
    REQUIRE(chains != std::string::npos);
    CHECK(chains < stages);
    CHECK(stages < gate);
}

TEST_CASE("a duplicate key is unusable and leaves the section as it was") {
    std::vector<Json> records = fixture_records(fixture_runs_text());
    const std::string once = render_stages(records, fixture_transcripts());
    records.push_back(records.front());
    CHECK(render_stages(records, fixture_transcripts()) == once);
}

TEST_CASE("no records give an empty section with its intro") {
    CHECK(render_stages({}, fixture_transcripts()) ==
          "## Stages\n\n" + std::string(intro) + "No runs.\n\n");
}
