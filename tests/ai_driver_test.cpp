// Tests of the `run` driver (bench/ai/driver.hpp) and the stream-json reader
// (bench/ai/stream.hpp): the exact argv per arm, golden first and repair
// messages, the seed-1 schedule, resume with a torn last line, records that
// report.hpp accepts, and usage and AZ-code counting over the hand-written
// stream lines in tests/ai_fixtures/stream/.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <doctest.h>

#include "ai/chain_run.hpp"
#include "ai/chains.hpp"
#include "ai/driver.hpp"
#include "ai/files.hpp"
#include "ai/lang.hpp"
#include "ai/process.hpp"
#include "ai/report.hpp"
#include "ai/stream.hpp"
#include "scratch_dir.hpp"

namespace {

using azri::ai::Arm;
using azri::ai::Case;
using azri::ai::CaseResult;
using azri::ai::Evaluation;
using azri::ai::Planned;
using azri::ai::RoundRecord;
using azri::ai::RunRecord;
using azri::ai::Usage;

const std::vector<std::string> models{"claude-opus-5-5", "claude-sonnet-5-5"};
const std::vector<Arm> arms(azri::ai::all_arms.begin(), azri::ai::all_arms.end());
const std::vector<std::string> tasks{"t1", "t2", "t3"};

std::vector<std::string> keys_of(const std::vector<Planned>& runs) {
    std::vector<std::string> keys;
    for (const Planned& run : runs) {
        keys.push_back(run.key);
    }
    return keys;
}

azri::ai::Task greenfield_task() {
    azri::ai::Task task;
    task.id = "green-x";
    task.kind = "greenfield";
    task.category = "greenfield";
    task.prompt = "Print the arguments in reverse order, one per line.";
    task.visible = {Case{"three", {"a", "b", "c"}, {}, "c\nb\na\n", 0},
                    Case{"file", {"in.txt"}, {{"in.txt", "x"}}, "x\n", 0}};
    return task;
}

azri::ai::Task brownfield_task() {
    azri::ai::Task task;
    task.id = "sum-count";
    task.kind = "brownfield";
    task.project = "sum";
    task.category = "feature";
    task.prompt = "Add a command `count`.";
    task.visible = {Case{"count", {"count", "x"}, {}, "1\n", 0}};
    return task;
}

RoundRecord round_of(std::size_t number, Usage usage, bool build_ok, std::size_t passed,
                     std::vector<std::string> failed) {
    RoundRecord round;
    round.round = number;
    round.usage = usage;
    round.seconds = 12.5;
    round.build_ok = build_ok;
    round.passed = passed;
    round.total = 3;
    round.failed = std::move(failed);
    return round;
}

// Green in round 2: one repair round.
RunRecord green_record() {
    RunRecord record;
    record.key = "claude-opus-5-5/azri-text/t1";
    record.label = "test";
    record.task = "t1";
    record.kind = "greenfield";
    record.category = "greenfield";
    record.arm = Arm::azri_text;
    record.model = "claude-opus-5-5";
    record.seed = 1;
    record.order = 3;
    record.started = "2026-12-08T10:00:00Z";
    record.reference_bytes = 1234;
    record.rounds = {round_of(1, Usage{100, 2000, 3000, 400, 3}, true, 2, {"three"}),
                     round_of(2, Usage{50, 0, 6000, 300, 40}, true, 3, {})};
    record.rounds[0].denials = 1;
    record.rounds[1].self_tests = 2;
    record.diagnostics = {{"AZ-E0301", 2}};
    record.seconds = 30.25;
    return record;
}

// Four rounds, never green; round 1 does not build.
RunRecord never_green_record() {
    RunRecord record;
    record.key = "claude-sonnet-5-5/cpp/t2";
    record.label = "test";
    record.task = "t2";
    record.kind = "brownfield";
    record.category = "bugfix";
    record.project = "sum";
    record.arm = Arm::cpp;
    record.model = "claude-sonnet-5-5";
    record.seed = 1;
    record.order = 7;
    record.started = "2026-12-08T10:01:00Z";
    record.rounds = {round_of(1, Usage{10, 0, 0, 1, 1}, false, 0, {"a", "b", "c"}),
                     round_of(2, Usage{10, 0, 0, 1, 1}, true, 1, {"b", "c"}),
                     round_of(3, Usage{10, 0, 0, 1, 1}, true, 1, {"b", "c"}),
                     round_of(4, Usage{10, 0, 0, 1, 1}, true, 2, {"c"})};
    record.seconds = 61;
    return record;
}

}  // namespace

TEST_CASE("claude argv per arm") {
    const std::filesystem::path claude = azri::ai::utf8_path("claude");
    const std::filesystem::path azri = azri::ai::utf8_path("C:\\tools\\azri.exe");
    const std::vector<std::string> common{
        "claude",       "-p",           "--input-format",     "stream-json",
        "--output-format", "stream-json", "--verbose",        "--model",
        "claude-sonnet-5-5", "--restricted", "--strict-mcp-config", "--permission-prompts",
        "none",         "--no-session-persistence", "--max-turns", "40",
        "--tools"};
    std::vector<std::string> text_arm = common;
    text_arm.insert(text_arm.end(), {"Read,Edit,Write,Bash", "--allowedTools",
                                     "Read,Edit,Write,Bash(bash test.sh)"});
    // azri-compact: azri-text's argv exactly (same tools, no MCP config).
    for (const Arm arm : {Arm::python, Arm::cpp, Arm::azri_text, Arm::azri_compact}) {
        CHECK(azri::ai::claude_argv(claude, "claude-sonnet-5-5", arm, azri) == text_arm);
    }
    CHECK(azri::ai::claude_argv(claude, "claude-sonnet-5-5", Arm::azri_compact, azri) ==
          azri::ai::claude_argv(claude, "claude-sonnet-5-5", Arm::azri_text, azri));
    std::vector<std::string> mcp_arm = common;
    mcp_arm.insert(mcp_arm.end(),
                   {"Bash", "--allowedTools",
                    "Bash(bash test.sh),mcp__azri__read,mcp__azri__edit,mcp__azri__transaction,"
                    "mcp__azri__check,mcp__azri__test,mcp__azri__run,mcp__azri__explain",
                    "--mcp-config",
                    R"({"mcpServers":{"azri":{"command":"C:\\tools\\azri.exe","args":["mcp","."]}}})"});
    CHECK(azri::ai::claude_argv(claude, "claude-sonnet-5-5", Arm::azri_mcp, azri) == mcp_arm);

    // azri-skel: azri-mcp's argv, and only its allowed tools add the skeleton tool.
    const std::size_t allowed_index = common.size() + 2;
    std::vector<std::string> skel_argv = mcp_arm;
    skel_argv[allowed_index] += ",mcp__azri__skeleton";
    CHECK(azri::ai::claude_argv(claude, "claude-sonnet-5-5", Arm::azri_skel, azri) == skel_argv);
    CHECK(skel_argv[allowed_index] ==
          "Bash(bash test.sh),mcp__azri__read,mcp__azri__edit,mcp__azri__transaction,"
          "mcp__azri__check,mcp__azri__test,mcp__azri__run,mcp__azri__explain,"
          "mcp__azri__skeleton");
    CHECK(mcp_arm[allowed_index].find("skeleton") == std::string::npos);
    CHECK(mcp_arm[allowed_index - 1] == "--allowedTools");
}

TEST_CASE("arm names round-trip") {
    for (const Arm arm : azri::ai::all_arms) {
        CHECK(azri::ai::parse_arm(azri::ai::arm_name(arm)) == arm);
    }
    CHECK(azri::ai::arm_name(Arm::azri_text) == "azri-text");
    CHECK(azri::ai::arm_name(Arm::azri_mcp) == "azri-mcp");
    CHECK(azri::ai::arm_name(Arm::azri_skel) == "azri-skel");
    CHECK(azri::ai::arm_name(Arm::azri_compact) == "azri-compact");
    CHECK_FALSE(azri::ai::parse_arm("azri").has_value());
    // The retired arm of inferred-1: a record still names it, `run --arms` no longer takes it.
    CHECK(azri::ai::parse_arm("azri-inferred") == Arm::azri_inferred);
    CHECK_FALSE(azri::ai::parse_run_arm("azri-inferred").has_value());
    // The retired arms of regular-1: read by the report, refused by `run --arms`.
    CHECK(azri::ai::parse_arm("azri-named-all") == Arm::azri_named_all);
    CHECK(azri::ai::parse_arm("azri-optional-names") == Arm::azri_optional_names);
    CHECK_FALSE(azri::ai::parse_run_arm("azri-named-all").has_value());
    CHECK_FALSE(azri::ai::parse_run_arm("azri-optional-names").has_value());
    for (const Arm arm : azri::ai::retired_arms) {
        CHECK(azri::ai::parse_arm(azri::ai::arm_name(arm)) == arm);
        CHECK_FALSE(azri::ai::parse_run_arm(azri::ai::arm_name(arm)).has_value());
        CHECK(azri::ai::is_azri_arm(arm));
        CHECK(azri::ai::arm_lang(arm) == azri::ai::Lang::azri);
    }
    // The retired arms come last; a new live arm (c, HARN-3) goes before them.
    CHECK(static_cast<int>(Arm::c) == 6);
    CHECK(static_cast<int>(Arm::azri_inferred) == 7);
    CHECK(static_cast<int>(Arm::azri_named_all) == 8);
    CHECK(static_cast<int>(Arm::azri_optional_names) == 9);
    CHECK(azri::ai::parse_run_arm("azri-compact") == Arm::azri_compact);
    CHECK(azri::ai::arm_lang(Arm::azri_mcp) == azri::ai::Lang::azri);
    CHECK(azri::ai::arm_lang(Arm::cpp) == azri::ai::Lang::cpp);
}

TEST_CASE("azri-skel is a known arm but not a default arm") {
    CHECK(azri::ai::parse_arm("azri-skel") == Arm::azri_skel);
    CHECK(azri::ai::arm_lang(Arm::azri_skel) == azri::ai::Lang::azri);
    CHECK(azri::ai::is_azri_arm(Arm::azri_skel));
    CHECK(azri::ai::is_mcp_arm(Arm::azri_skel));
    CHECK(azri::ai::is_mcp_arm(Arm::azri_mcp));
    CHECK_FALSE(azri::ai::is_mcp_arm(Arm::azri_text));
    CHECK((azri::ai::all_arms.size() == 4U));
    for (const Arm arm : azri::ai::all_arms) {
        CHECK(arm != Arm::azri_skel);
    }
    CHECK((azri::ai::known_arms.size() == 7U));
    for (const Arm arm : azri::ai::known_arms) {
        CHECK(azri::ai::parse_arm(azri::ai::arm_name(arm)) == arm);
    }
    // The opt-in arm azri-compact is known, never default, an azri arm that does not run
    // through MCP.
    const Arm arm = Arm::azri_compact;
    CHECK(azri::ai::parse_arm("azri-compact") == arm);
    CHECK(azri::ai::arm_lang(arm) == azri::ai::Lang::azri);
    CHECK(azri::ai::is_azri_arm(arm));
    CHECK_FALSE(azri::ai::is_mcp_arm(arm));
    CHECK((std::find(azri::ai::known_arms.begin(), azri::ai::known_arms.end(), arm) !=
           azri::ai::known_arms.end()));
    CHECK((std::find(azri::ai::all_arms.begin(), azri::ai::all_arms.end(), arm) ==
           azri::ai::all_arms.end()));
}

TEST_CASE("azri-compact is a known arm but not a default arm") {
    CHECK(azri::ai::parse_arm("azri-compact") == Arm::azri_compact);
    CHECK(azri::ai::arm_lang(Arm::azri_compact) == azri::ai::Lang::azri);
    CHECK(azri::ai::is_azri_arm(Arm::azri_compact));
    CHECK_FALSE(azri::ai::is_mcp_arm(Arm::azri_compact));
    for (const Arm arm : azri::ai::all_arms) {
        CHECK(arm != Arm::azri_compact);
    }
    bool known = false;
    for (const Arm arm : azri::ai::known_arms) {
        known = known || arm == Arm::azri_compact;
    }
    CHECK(known);
    // The schedule of `--arms azri-compact` holds that arm and no other.
    const std::vector<Planned> runs = azri::ai::schedule({"m"}, {Arm::azri_compact}, {"t1", "t2"}, 1);
    REQUIRE((runs.size() == 2));
    for (const Planned& run : runs) {
        CHECK(run.arm == Arm::azri_compact);
        CHECK(run.key == "m/azri-compact/" + run.task);
    }
}

// The record of an azri-compact run (what the fake-claude test of `run --arms azri-compact`
// reads back): the arm name, the byte count of the compact reference, and the report reads it.
TEST_CASE("an azri-compact run record names the arm") {
    RunRecord record = green_record();
    record.key = "claude-sonnet-5-5/azri-compact/t1";
    record.arm = Arm::azri_compact;
    record.model = "claude-sonnet-5-5";
    record.reference_bytes = 14000;
    const std::string line = azri::ai::record_json(record);
    CHECK(line.find(R"("key":"claude-sonnet-5-5/azri-compact/t1")") != std::string::npos);
    CHECK(line.find(R"("arm":"azri-compact")") != std::string::npos);
    CHECK(line.find(R"("reference_bytes":14000)") != std::string::npos);
    const azri::ai::ParsedRecords parsed = azri::ai::parse_records(line + "\n");
    CHECK(parsed.errors.empty());
    CHECK(azri::ai::record_errors(parsed.records).empty());
    CHECK(azri::ai::read_recorded(line + "\n").keys ==
          std::set<std::string, std::less<>>{"claude-sonnet-5-5/azri-compact/t1"});
}

TEST_CASE("first message of an AZRI arm, greenfield") {
    const std::string expected =
        "The program is written in AZRI, a new language. Its reference follows between the lines "
        "BEGIN REFERENCE and END REFERENCE.\n"
        "BEGIN REFERENCE\n"
        "# AZRI\n"
        "rules\n"
        "END REFERENCE\n"
        "\n"
        "Write a program in AZRI as the single file main.azr in the current directory.\n"
        "\n"
        "The program is run with command-line arguments from a directory holding its input "
        "files; it writes its answer to stdout, and its exit code is checked.\n"
        "\n"
        "Task: Print the arguments in reverse order, one per line.\n"
        "\n"
        "Visible tests (hidden tests check more cases):\n"
        "- three: args [\"a\",\"b\",\"c\"]; exit 0\n"
        "  stdout:\n"
        "c\n"
        "b\n"
        "a\n"
        "- file: args [\"in.txt\"]; exit 0\n"
        "  file in.txt:\n"
        "x\n"
        "  stdout:\n"
        "x\n"
        "\n"
        "Use the Read, Edit and Write tools for the source.\n"
        "\n"
        "Run `bash test.sh` to build the program and run the visible tests; it is the only shell "
        "command allowed, and other shell commands are refused. Stop when you are done.\n";
    CHECK(azri::ai::first_message(Arm::azri_text, greenfield_task(), "", "# AZRI\nrules") ==
          expected);

    const std::string mcp = azri::ai::first_message(Arm::azri_mcp, greenfield_task(), "", "R\n");
    CHECK(mcp.find("BEGIN REFERENCE\nR\nEND REFERENCE\n") != std::string::npos);
    CHECK(mcp.find("Read and change the program only through the azri tools (read, edit, "
                   "transaction, check, test, run, explain); you have no file tools.\n") !=
          std::string::npos);
    CHECK(mcp.find("Use the Read, Edit and Write tools") == std::string::npos);
    CHECK(mcp.find("Templates:") == std::string::npos);
    CHECK(mcp.find("skeleton") == std::string::npos);
}

// azri-skel's first message is azri-mcp's with the tool line replaced and the
// templates paragraph inserted before the last line, byte for byte.
TEST_CASE("first message of azri-skel") {
    const std::string mcp_tool_line =
        "Read and change the program only through the azri tools (read, edit, transaction, "
        "check, test, run, explain); you have no file tools.\n";
    const std::string skel_tool_line =
        "Read and change the program only through the azri tools (read, edit, transaction, "
        "check, test, run, explain, skeleton); you have no file tools.\n";
    const std::string paragraph =
        "Templates: for a function whose structure is routine, first write only its signature "
        "with the body `hole` and call the check tool. If that function's AZ-H0001 task lists "
        "`templates:`, call the skeleton tool with the file and the function name: it inserts "
        "tested structure and new part functions whose bodies are `hole`. Then write only those "
        "bodies. `run` and `test` refuse a program that still has a hole.\n";
    const std::string last_line =
        "Run `bash test.sh` to build the program and run the visible tests; it is the only shell "
        "command allowed, and other shell commands are refused. Stop when you are done.\n";

    std::string expected = azri::ai::first_message(Arm::azri_mcp, greenfield_task(), "", "R\n");
    const std::size_t tool = expected.find(mcp_tool_line);
    REQUIRE((tool != std::string::npos));
    expected.replace(tool, mcp_tool_line.size(), skel_tool_line);
    const std::size_t last = expected.find(last_line);
    REQUIRE((last != std::string::npos));
    expected.insert(last, paragraph + "\n");
    CHECK(azri::ai::first_message(Arm::azri_skel, greenfield_task(), "", "R\n") == expected);
    CHECK(expected.ends_with(skel_tool_line + "\n" + paragraph + "\n" + last_line));

    // Brownfield too: the reference, the description and the task are azri-mcp's.
    std::string brown = azri::ai::first_message(Arm::azri_mcp, brownfield_task(), "D\n", "R\n");
    brown.replace(brown.find(mcp_tool_line), mcp_tool_line.size(), skel_tool_line);
    brown.insert(brown.find(last_line), paragraph + "\n");
    CHECK(azri::ai::first_message(Arm::azri_skel, brownfield_task(), "D\n", "R\n") == brown);
}

// azri-compact's first message is azri-text's with the reference part replaced, byte for
// byte: it carries the compact text and not the full one.
TEST_CASE("first message of azri-compact") {
    const std::string full = "# AZRI full\nrules of the full reference\n";
    const std::string compact = "# AZRI compact\nrules of the compact reference\n";
    const std::string full_part = "BEGIN REFERENCE\n" + full + "END REFERENCE\n";
    const std::string compact_part = "BEGIN REFERENCE\n" + compact + "END REFERENCE\n";

    for (const azri::ai::Task& task : {greenfield_task(), brownfield_task()}) {
        const std::string description = task.kind == "brownfield" ? "D\n" : "";
        std::string expected = azri::ai::first_message(Arm::azri_text, task, description, full);
        const std::size_t at = expected.find(full_part);
        REQUIRE((at != std::string::npos));
        expected.replace(at, full_part.size(), compact_part);
        const std::string message =
            azri::ai::first_message(Arm::azri_compact, task, description, compact);
        CHECK(message == expected);
        CHECK(message.find(compact) != std::string::npos);
        CHECK(message.find(full) == std::string::npos);
        // The same tool line as azri-text: file tools, no azri tools, no templates.
        CHECK(message.find("Use the Read, Edit and Write tools for the source.\n") !=
              std::string::npos);
        CHECK(message.find("azri tools") == std::string::npos);
        CHECK(message.find("Templates:") == std::string::npos);
    }
    // The reference part is the only difference when both arms get the same text.
    CHECK(azri::ai::first_message(Arm::azri_compact, greenfield_task(), "", "# AZRI\nrules") ==
          azri::ai::first_message(Arm::azri_text, greenfield_task(), "", "# AZRI\nrules"));
}

TEST_CASE("first message of a text arm, brownfield") {
    const std::string expected =
        "The current directory holds a program in Python 3: main.py.\n"
        "Sums numbers.\n"
        "Two commands.\n"
        "\n"
        "The program is run with command-line arguments from a directory holding its input "
        "files; it writes its answer to stdout, and its exit code is checked.\n"
        "\n"
        "Task: Add a command `count`.\n"
        "\n"
        "Visible tests (hidden tests check more cases):\n"
        "- count: args [\"count\",\"x\"]; exit 0\n"
        "  stdout:\n"
        "1\n"
        "\n"
        "Use the Read, Edit and Write tools for the source.\n"
        "\n"
        "Run `bash test.sh` to build the program and run the visible tests; it is the only shell "
        "command allowed, and other shell commands are refused. Stop when you are done.\n";
    CHECK(azri::ai::first_message(Arm::python, brownfield_task(), "Sums numbers.\nTwo commands.\n",
                                  "unused reference") == expected);
    const std::string cpp = azri::ai::first_message(Arm::cpp, brownfield_task(), "D\n", "R\n");
    CHECK(cpp.starts_with("The current directory holds a program in C++23: main.cpp.\nD\n\n"));
    CHECK(cpp.find("REFERENCE") == std::string::npos);
}

TEST_CASE("repair message shows at most 3 failing cases") {
    const std::vector<Case> hidden{Case{"c1", {"1"}, {}, "one\n", 0},
                                   Case{"c2", {"2"}, {}, "two\n", 0},
                                   Case{"c3", {"3"}, {}, std::string(2500, 'x'), 0},
                                   Case{"c4", {"4"}, {}, "", 1},
                                   Case{"c5", {"5"}, {}, "five\n", 0}};
    const Evaluation evaluation{true,
                                "",
                                {CaseResult{"c1", true, 0, "one\n", false, false, ""},
                                 CaseResult{"c2", false, 3, "deux\n", false, false, "exit 3, want 0"},
                                 CaseResult{"c3", false, 0, "", false, false, "stdout differs"},
                                 CaseResult{"c4", false, -1, "", true, false, "timeout"},
                                 CaseResult{"c5", false, 0, "five?\n", false, false,
                                            "stdout differs"}},
                                1};
    CHECK_FALSE(azri::ai::all_passed(evaluation));
    const std::string expected = "Hidden tests failed on your program:\n"
                                 "\n"
                                 "- c2: args [\"2\"]; expected exit 0, got 3\n"
                                 "  expected stdout:\n"
                                 "two\n"
                                 "  actual stdout:\n"
                                 "deux\n"
                                 "- c3: args [\"3\"]; expected exit 0, got 0\n"
                                 "  expected stdout:\n" +
                                 std::string(2000, 'x') +
                                 "\n"
                                 "  actual stdout:\n"
                                 "- c4: args [\"4\"]; expected exit 1, got a timeout after 10 s\n"
                                 "  expected stdout:\n"
                                 "  actual stdout:\n"
                                 "\n"
                                 "(1 more failing cases not shown)\n"
                                 "\n"
                                 "Fix the program. Run `bash test.sh` to check the visible tests.\n";
    CHECK(azri::ai::repair_message(evaluation, hidden) == expected);
}

TEST_CASE("repair message for a program that does not build") {
    const std::vector<Case> hidden{Case{"c1", {}, {}, "", 0}};
    const Evaluation failed{false, "error[AZ-E0301]: main.azr:1:1-1:2: unknown name", {}, 0};
    CHECK(azri::ai::repair_message(failed, hidden) ==
          "Hidden tests failed on your program:\n"
          "\n"
          "The program does not build:\n"
          "error[AZ-E0301]: main.azr:1:1-1:2: unknown name\n"
          "\n"
          "Fix the program. Run `bash test.sh` to check the visible tests.\n");
    const Evaluation long_output{false, std::string(9000, 'e'), {}, 0};
    const std::string message = azri::ai::repair_message(long_output, hidden);
    CHECK(message.find(std::string(8000, 'e') + "\n") != std::string::npos);
    CHECK(message.find(std::string(8001, 'e')) == std::string::npos);
}

TEST_CASE("a message is one stream-json user line") {
    CHECK(azri::ai::user_line("a\nb \"q\"") ==
          R"({"type":"user","message":{"role":"user","content":"a\nb \"q\""}})"
          "\n");
}

TEST_CASE("seed 1 schedule over 3 tasks x 4 arms x 2 models") {
    const std::vector<std::string> expected{
        "claude-sonnet-5-5/azri-text/t3", "claude-sonnet-5-5/azri-mcp/t3",
        "claude-opus-5-5/cpp/t2",         "claude-opus-5-5/python/t2",
        "claude-sonnet-5-5/python/t3",    "claude-opus-5-5/python/t3",
        "claude-opus-5-5/azri-text/t1",   "claude-opus-5-5/azri-mcp/t2",
        "claude-opus-5-5/python/t1",      "claude-sonnet-5-5/azri-text/t1",
        "claude-sonnet-5-5/azri-mcp/t2",  "claude-opus-5-5/azri-text/t3",
        "claude-opus-5-5/cpp/t1",         "claude-sonnet-5-5/cpp/t3",
        "claude-sonnet-5-5/cpp/t2",       "claude-sonnet-5-5/cpp/t1",
        "claude-sonnet-5-5/python/t1",    "claude-opus-5-5/azri-mcp/t3",
        "claude-sonnet-5-5/azri-text/t2", "claude-sonnet-5-5/python/t2",
        "claude-sonnet-5-5/azri-mcp/t1",  "claude-opus-5-5/azri-mcp/t1",
        "claude-opus-5-5/azri-text/t2",   "claude-opus-5-5/cpp/t3"};
    const std::vector<Planned> runs = azri::ai::schedule(models, arms, tasks, 1);
    CHECK(keys_of(runs) == expected);
    for (std::size_t index = 0; index < runs.size(); ++index) {
        const Planned& run = runs[index];
        CHECK(run.order == index + 1);
        CHECK(run.key == run.model + "/" + std::string(azri::ai::arm_name(run.arm)) + "/" + run.task);
    }
    // The inputs are sorted first, so their order does not matter.
    const std::vector<Planned> shuffled_inputs = azri::ai::schedule(
        {"claude-sonnet-5-5", "claude-opus-5-5"},
        {Arm::azri_mcp, Arm::cpp, Arm::python, Arm::azri_text}, {"t3", "t1", "t2"}, 1);
    CHECK(keys_of(shuffled_inputs) == expected);
    CHECK(keys_of(azri::ai::schedule(models, arms, tasks, 2)) != expected);
    CHECK((azri::ai::schedule({"m"}, {Arm::cpp, Arm::cpp}, {"t"}, 1).size() == 1));
}

TEST_CASE("run records: derived fields and the exact line") {
    const azri::ai::RunTotals green = azri::ai::run_totals(green_record());
    CHECK_FALSE(green.first_pass);
    CHECK(green.first_build_ok);
    CHECK(green.green);
    CHECK((green.repair_rounds == 1));
    CHECK(green.tokens_input == 11150);
    CHECK(green.tokens_output == 700);
    CHECK(green.tokens_total == 11850);
    CHECK(azri::ai::record_json(green_record()) ==
          R"({"key":"claude-opus-5-5/azri-text/t1","label":"test","task":"t1","kind":"greenfield",)"
          R"("category":"greenfield","project":null,"arm":"azri-text","model":"claude-opus-5-5",)"
          R"("seed":1,"order":3,"started":"2026-12-08T10:00:00Z","status":"ok","error":"",)"
          R"("reference_bytes":1234,"rounds":[{"round":1,"input":100,"cache_creation":2000,)"
          R"("cache_read":3000,"output":400,"turns":3,"seconds":12.500,"build_ok":true,"passed":2,)"
          R"("total":3,"failed":["three"],"self_tests":0,"denials":1},{"round":2,"input":50,)"
          R"("cache_creation":0,"cache_read":6000,"output":300,"turns":40,"seconds":12.500,)"
          R"("build_ok":true,"passed":3,"total":3,"failed":[],"self_tests":2,"denials":0}],)"
          R"("first_pass":false,"first_build_ok":true,)"
          R"("green":true,"repair_rounds":1,"tokens_input":11150,"tokens_output":700,)"
          R"("tokens_total":11850,"seconds":30.250,"diagnostics":{"AZ-E0301":2}})");

    const azri::ai::RunTotals never = azri::ai::run_totals(never_green_record());
    CHECK_FALSE(never.first_pass);
    CHECK_FALSE(never.first_build_ok);
    CHECK_FALSE(never.green);
    CHECK((never.repair_rounds == 4));
    CHECK(never.tokens_total == 44);

    RunRecord error = never_green_record();
    error.key = "claude-sonnet-5-5/cpp/t3";
    error.status = "error";
    error.error = "claude did not start: no such file";
    error.rounds.clear();
    CHECK((azri::ai::run_totals(error).repair_rounds == 4));
    CHECK_FALSE(azri::ai::run_totals(error).first_pass);

    // The report (P3-03) reads every one of them without an error.
    const std::string text = azri::ai::record_json(green_record()) + "\n" +
                             azri::ai::record_json(never_green_record()) + "\n" +
                             azri::ai::record_json(error) + "\n";
    const azri::ai::ParsedRecords parsed = azri::ai::parse_records(text);
    CHECK(parsed.errors.empty());
    CHECK((parsed.records.size() == 3));
    CHECK_FALSE(parsed.torn_line.has_value());
    CHECK(azri::ai::record_errors(parsed.records).empty());
}

TEST_CASE("resume skips recorded keys and runs a torn last line again") {
    const std::string green = azri::ai::record_json(green_record()) + "\n";
    const std::string never = azri::ai::record_json(never_green_record()) + "\n";
    const std::string torn = R"({"key":"claude-opus-5-5/python/t3","label":"te)";
    const azri::ai::RecordedRuns recorded = azri::ai::read_recorded(green + never + torn);
    CHECK(recorded.errors.empty());
    CHECK(recorded.torn_line == std::optional<std::size_t>(3));
    CHECK(recorded.keep_bytes == green.size() + never.size());
    CHECK(recorded.keys == std::set<std::string, std::less<>>{"claude-opus-5-5/azri-text/t1",
                                                              "claude-sonnet-5-5/cpp/t2"});

    const std::vector<Planned> planned = azri::ai::schedule(models, arms, tasks, 1);
    const std::vector<Planned> pending = azri::ai::pending_runs(planned, recorded);
    CHECK(pending.size() == planned.size() - 2);
    std::vector<std::string> expected;
    for (const Planned& run : planned) {
        if (run.key != "claude-opus-5-5/azri-text/t1" && run.key != "claude-sonnet-5-5/cpp/t2") {
            expected.push_back(run.key);
        }
    }
    CHECK(keys_of(pending) == expected);  // schedule order kept; the torn key runs again

    // Cut at keep_bytes, the next append yields a file the report reads cleanly.
    RunRecord again = green_record();
    again.key = "claude-opus-5-5/python/t3";
    again.arm = Arm::python;
    again.reference_bytes.reset();
    const std::string resumed = (green + never + torn).substr(0, recorded.keep_bytes) +
                                azri::ai::record_json(again) + "\n";
    const azri::ai::ParsedRecords parsed = azri::ai::parse_records(resumed);
    CHECK(parsed.errors.empty());
    CHECK((parsed.records.size() == 3));
    CHECK_FALSE(parsed.torn_line.has_value());

    const azri::ai::RecordedRuns empty = azri::ai::read_recorded("");
    CHECK(empty.keys.empty());
    CHECK((empty.keep_bytes == 0));
    CHECK_FALSE(empty.torn_line.has_value());
    CHECK(azri::ai::pending_runs(planned, empty).size() == planned.size());
}

TEST_CASE("stream lines: usage per round and AZ-codes from tool results") {
    const std::optional<std::string> text = azri::ai::read_file(
        azri::ai::utf8_path(AZRI_SOURCE_DIR "/tests/ai_fixtures/stream/two_rounds.jsonl"));
    REQUIRE(text.has_value());
    const azri::ai::StreamSummary summary = azri::ai::summarize_stream(*text);
    REQUIRE((summary.results.size() == 2));
    const Usage& first = summary.results[0].usage;
    CHECK(first.input == 100);
    CHECK(first.cache_creation == 2000);
    CHECK(first.cache_read == 3000);
    CHECK(first.output == 400);
    CHECK(first.turns == 3);
    CHECK_FALSE(summary.results[0].is_error);
    const Usage& second = summary.results[1].usage;
    CHECK(second.input == 50);
    CHECK(second.cache_creation == 0);
    CHECK(second.cache_read == 6000);
    CHECK(second.output == 300);
    CHECK(second.turns == 40);
    CHECK(summary.results[1].is_error);
    // Only tool_result text counts, not the model's own text.
    CHECK(summary.diagnostics ==
          azri::ai::DiagnosticCounts{{"AZ-E0301", 2}, {"AZ-P0010", 1}, {"AZ-W0002", 1}});

    // The rounds of this transcript sum like the green record's.
    RunRecord record = green_record();
    record.rounds[0].usage = summary.results[0].usage;
    record.rounds[1].usage = summary.results[1].usage;
    CHECK(azri::ai::run_totals(record).tokens_input == 11150);
    CHECK(azri::ai::run_totals(record).tokens_total == 11850);
}

TEST_CASE("AZ-code matching and single stream lines") {
    azri::ai::DiagnosticCounts counts;
    azri::ai::count_diagnostics("AZ-E0301AZ-W0002 xAZ-P9999 AZ-E030 AZ-X0001 AZ-e0001 AZ-", counts);
    CHECK(counts == azri::ai::DiagnosticCounts{{"AZ-E0301", 1}, {"AZ-P9999", 1}, {"AZ-W0002", 1}});

    const azri::ai::StreamLine result =
        azri::ai::read_stream_line("{\"type\":\"result\",\"usage\":{\"input_tokens\":7}}\r");
    REQUIRE(result.result.has_value());
    CHECK(result.result->usage.input == 7);
    CHECK(result.result->usage.output == 0);
    CHECK_FALSE(result.result->is_error);
    CHECK_FALSE(azri::ai::read_stream_line("not json").result.has_value());
    CHECK(azri::ai::read_stream_line(R"({"type":"assistant","message":{"content":[]}})")
              .tool_texts.empty());
}

TEST_CASE("stream rounds count self-tests and denials between result events") {
    const std::optional<std::string> text = azri::ai::read_file(
        azri::ai::utf8_path(AZRI_SOURCE_DIR "/tests/ai_fixtures/stream/self_tests.jsonl"));
    REQUIRE(text.has_value());
    const azri::ai::StreamSummary summary = azri::ai::summarize_stream(*text);
    REQUIRE((summary.results.size() == 3));
    REQUIRE((summary.rounds.size() == summary.results.size()));
    // Round 1: `  bash test.sh\n` (trimmed) and mcp__azri__test count; `bash test.sh 2>&1`,
    // mcp__azri__check, Read and a non-system permission_denied do not. One denial.
    CHECK((summary.rounds[0].self_tests == 2));
    CHECK((summary.rounds[0].denials == 1));
    // Round 2: a command in an Edit tool_use is no self-test; two denials, `status` is none.
    CHECK((summary.rounds[1].self_tests == 0));
    CHECK((summary.rounds[1].denials == 2));
    // Round 3: both forms in one assistant message. The last line follows the last result
    // and belongs to no round.
    CHECK((summary.rounds[2].self_tests == 2));
    CHECK((summary.rounds[2].denials == 0));
    CHECK(summary.results[2].is_error);

    const azri::ai::StreamLine denied = azri::ai::read_stream_line(
        R"({"type":"system","subtype":"permission_denied"})");
    CHECK((denied.denials == 1));
    CHECK((denied.self_tests == 0));
    const azri::ai::StreamLine test_tool = azri::ai::read_stream_line(
        R"({"type":"assistant","message":{"content":[{"type":"tool_use","name":"mcp__azri__test"}]}})");
    CHECK((test_tool.self_tests == 1));
    CHECK((azri::ai::read_stream_line("not json").self_tests == 0));
    CHECK((azri::ai::read_stream_line(R"({"type":"system","subtype":"init"})").denials == 0));
}

TEST_CASE("the run record carries self_tests and denials per round") {
    const std::string line = azri::ai::record_json(green_record());
    CHECK(line.find(R"("failed":["three"],"self_tests":0,"denials":1})") != std::string::npos);
    CHECK(line.find(R"("failed":[],"self_tests":2,"denials":0})") != std::string::npos);
    // An old record without the new fields stays usable.
    const std::string old_round = R"("failed":[],"self_tests":2,"denials":0})";
    std::string old_line = line;
    old_line.replace(old_line.find(old_round), old_round.size(), R"("failed":[]})");
    const azri::ai::ParsedRecords parsed = azri::ai::parse_records(old_line + "\n");
    CHECK(parsed.errors.empty());
    CHECK((parsed.records.size() == 1));
}

TEST_CASE("line 7 of the first message is the same for every arm") {
    const std::string line7 =
        "Run `bash test.sh` to build the program and run the visible tests; it is the only shell "
        "command allowed, and other shell commands are refused. Stop when you are done.\n";
    for (const Arm arm : azri::ai::all_arms) {
        const std::string message =
            azri::ai::first_message(arm, greenfield_task(), "", "R\n");
        CHECK(message.ends_with("\n\n" + line7));
    }
}

// ---- chain units (bench/ai/chain_run.hpp) ----

namespace {

namespace fs = std::filesystem;
using azri::ai::Chain;
using azri::ai::ChainFields;
using azri::ai::PendingChain;

// A chain of three steps over the program "s0\n": step k edits s<k-1> into s<k>, so
// state_k is "s<k>\n". Every step carries the cases a and b.
Chain make_chain(const std::string& id, const fs::path& project_dir) {
    Chain chain;
    chain.id = id;
    chain.project = "p";
    chain.project_dir = project_dir;
    for (std::size_t k = 1; k <= 3; ++k) {
        azri::ai::ChainStep step;
        step.task.id = id + "-" + std::to_string(k);
        step.carried = {"a", "b"};
        step.edits[0] = "<<<<<<< FIND\ns" + std::to_string(k - 1) + "\n=======\ns" +
                        std::to_string(k) + "\n>>>>>>> REPLACE\n";
        chain.steps.push_back(std::move(step));
    }
    return chain;
}

// A step's record: one round that passes every hidden case (3), or one that fails `failed`.
RunRecord step_record(const Planned& step, bool green, const std::vector<std::string>& failed = {}) {
    RunRecord record;
    record.key = step.key;
    record.task = step.task;
    record.kind = "brownfield";
    record.arm = step.arm;
    record.model = step.model;
    record.order = step.order;
    record.rounds = {round_of(1, Usage{1, 0, 0, 1, 1}, true, green ? 3U : 1U,
                              green ? std::vector<std::string>{} : failed)};
    return record;
}

const Planned unit_of_c{"m", Arm::azri_text, "c", "m/azri-text/c", 4};

// The record line of step `step` of chain `chain`, unit m/azri-text/<chain>.
std::string chain_line(const std::string& chain, std::size_t step, bool green, bool after_reset) {
    const Planned unit{"m", Arm::azri_text, chain, "m/azri-text/" + chain, 1};
    RunRecord record = step_record(
        azri::ai::step_planned(unit, make_chain(chain, {}).steps[step - 1]), green, {"a"});
    record.chain = ChainFields{chain, step, after_reset, {}};
    return azri::ai::record_json(record) + "\n";
}

struct UnitRun {
    std::vector<std::string> seen;  // the workspace program each step found
    std::vector<RunRecord> records;
    std::optional<std::string> failure;
};

// Chain c over a scratch project, run with a stand-in for run_one: step k writes the program
// "m<k>"; step 2 never turns green (it fails the carried case b and a new case z).
struct Scenario {
    azri_test::ScratchDir scratch{"ai_driver_test"};
    Chain chain{make_chain("c", scratch.path() / "project")};
    azri::ai::RunSettings settings;

    Scenario() {
        fs::create_directories(scratch.path() / "project");
        azri::ai::write_file(scratch.path() / "project" / "main.azr", "s0\n");
        settings.work = scratch.path() / "work";
        settings.transcripts = scratch.path() / "transcripts";
    }

    UnitRun run(std::size_t first, bool from_saved, bool after_reset) const {
        UnitRun out;
        const PendingChain pending{unit_of_c, &chain, first, after_reset, from_saved};
        const azri::ai::StepRunner run_step = [&out](const azri::ai::Task& task, const Planned& step,
                                                     const fs::path& workspace) {
            out.seen.push_back(azri::ai::read_file(workspace / "main.azr").value_or("<none>"));
            REQUIRE(azri::ai::write_file(workspace / "main.azr", "m" + task.id.substr(2)));
            return step_record(step, task.id.back() != '2', {"b", "z"});
        };
        out.failure = azri::ai::run_chain_unit(
            pending, settings, run_step,
            [&out](const RunRecord& record) { out.records.push_back(record); });
        return out;
    }
};

}  // namespace

TEST_CASE("chain units are scheduled like triples and each step is derived from its unit") {
    const std::vector<std::string> chains{"ledger-chain", "stackvm-chain", "stock-chain"};
    const std::vector<Planned> units = azri::ai::schedule(models, arms, chains, 1);
    const std::vector<Planned> triples = azri::ai::schedule(models, arms, tasks, 1);
    REQUIRE((units.size() == triples.size()));
    for (std::size_t index = 0; index < units.size(); ++index) {  // t1 < t2 < t3 sort like these
        const Planned& triple = triples[index];
        const std::string& chain = chains[static_cast<std::size_t>(triple.task.back() - '1')];
        CHECK(units[index].key ==
              triple.model + "/" + std::string(azri::ai::arm_name(triple.arm)) + "/" + chain);
        CHECK(units[index].order == index + 1);
    }
    const Planned step = azri::ai::step_planned(units[3], make_chain("ledger-chain", {}).steps[1]);
    CHECK(((step.task == "ledger-chain-2") && (step.order == units[3].order)));  // the unit's order
    CHECK(step.key == units[3].model + "/" + std::string(azri::ai::arm_name(units[3].arm)) +
                          "/ledger-chain-2");
}

TEST_CASE("a step is green with status ok and a passing round; carried_failed lists carried failures") {
    const Chain chain = make_chain("c", {});
    const Planned planned = azri::ai::step_planned(unit_of_c, chain.steps[0]);
    RunRecord record = step_record(planned, true);
    CHECK(azri::ai::step_green(record));
    record.status = "timeout";  // the last evaluation passed, but the step timed out
    CHECK_FALSE(azri::ai::step_green(record));
    record = step_record(planned, false, {"z", "b", "new", "a"});
    CHECK_FALSE(azri::ai::step_green(record));
    CHECK((azri::ai::carried_failed(chain.steps[0], record) == std::vector<std::string>{"b", "a"}));
    record.rounds.push_back(round_of(2, Usage{1, 0, 0, 1, 1}, true, 2, {"new"}));  // the last round counts
    CHECK(azri::ai::carried_failed(chain.steps[0], record).empty());
}

TEST_CASE("a chain step's record adds four fields after diagnostics; resume reads them by unit") {
    const std::string plain = azri::ai::record_json(green_record());
    RunRecord record = green_record();
    record.chain = ChainFields{"c", 2, true, {"x", "y"}};
    CHECK(azri::ai::record_json(record) ==
          plain.substr(0, plain.size() - 1) +
              R"(,"chain":"c","step":2,"after_reset":true,"carried_failed":["x","y"]})");
    const std::string text = chain_line("c", 2, false, false) + chain_line("c", 1, true, false) +
                             chain_line("d", 1, false, false) + chain_line("c", 3, true, true) +
                             plain + "\n";
    CHECK(azri::ai::parse_records(text).errors.empty());  // valid beside a record without them
    const azri::ai::RecordedRuns recorded = azri::ai::read_recorded(text);
    REQUIRE((recorded.chain_steps.size() == 2));
    const std::vector<azri::ai::RecordedStep>& c = recorded.chain_steps.at("m/azri-text/c");
    REQUIRE((c.size() == 3));
    CHECK(((c[0].step == 1) && c[0].green && !c[0].after_reset));  // in step order
    CHECK(((c[1].step == 2) && !c[1].green));
    CHECK(((c[2].step == 3) && c[2].green && c[2].after_reset));
}

TEST_CASE("a unit restarts at the first step without a record") {
    const std::vector<Chain> chains{make_chain("c", {}), make_chain("d", {})};
    const std::vector<Planned> units = azri::ai::schedule({"m"}, {Arm::azri_text}, {"c", "d"}, 1);
    struct Row {
        std::string records;
        std::size_t first;
        bool from_saved;
        bool after_reset;
    };
    const std::vector<Row> table{
        {"", 1, false, false},
        {chain_line("c", 1, true, false), 2, true, false},  // carried on from the saved program
        {chain_line("c", 1, true, false) + chain_line("c", 2, false, false), 3, false, true},
        {chain_line("c", 1, false, false) + chain_line("c", 2, true, true), 3, true, true},
        {chain_line("c", 1, true, false) + chain_line("c", 3, true, false), 2, true, false}};  // gap
    for (const Row& row : table) {
        const std::vector<PendingChain> pending =
            azri::ai::pending_chains(units, chains, azri::ai::read_recorded(row.records));
        REQUIRE((pending.size() == 2));  // d has no record: it starts at step 1
        const PendingChain& c = pending[0].chain->id == "c" ? pending[0] : pending[1];
        CHECK(((c.first_step == row.first) && (c.from_saved == row.from_saved)));
        CHECK(c.after_reset == row.after_reset);
    }
    const std::string all = chain_line("c", 1, true, false) + chain_line("c", 2, true, false) +
                            chain_line("c", 3, true, false);  // every step recorded: skipped
    const std::vector<PendingChain> rest =
        azri::ai::pending_chains(units, chains, azri::ai::read_recorded(all));
    REQUIRE((rest.size() == 1));
    CHECK(rest[0].chain->id == "d");
}

TEST_CASE("a green step carries its program, any other step resets to state_k; a unit resumes") {
    const Scenario scenario;
    const UnitRun run = scenario.run(1, false, false);
    CHECK_FALSE(run.failure.has_value());
    // Step 1 finds the project program (state_0); step 2 finds step 1's (green: carried);
    // step 3 finds state_2 (step 2 never turned green: reset, not the program it left).
    CHECK((run.seen == std::vector<std::string>{"s0\n", "m1", "s2\n"}));
    REQUIRE((run.records.size() == 3));
    const std::vector<bool> after_reset{false, false, true};  // every step after a reset
    const std::vector<std::vector<std::string>> carried_failed{{}, {"b"}, {}};  // z is new
    for (std::size_t index = 0; index < 3; ++index) {
        const ChainFields& fields = run.records[index].chain.value();
        CHECK(((fields.chain == "c") && (fields.step == index + 1)));
        CHECK(fields.after_reset == after_reset[index]);
        CHECK(fields.carried_failed == carried_failed[index]);
        // The program as the step left it, saved before any reset (step 2's is not state_2).
        CHECK(azri::ai::read_file(scenario.settings.transcripts /
                                  ("m_azri-text_c-" + std::to_string(index + 1) + ".azr")) ==
              std::optional<std::string>("m" + std::to_string(index + 1)));
    }
    CHECK_FALSE(fs::exists(scenario.settings.work / "m_azri-text_c"));  // one workspace, removed
    // Resume at step 2: from step 1's saved program (green), or from state_1 (not green).
    CHECK((scenario.run(2, true, false).seen == std::vector<std::string>{"m1", "s2\n"}));
    const UnitRun reset = scenario.run(2, false, true);
    CHECK((reset.seen == std::vector<std::string>{"s1\n", "s2\n"}));
    CHECK(reset.records[0].chain->after_reset);  // after_reset continues from the records
    fs::remove(scenario.settings.transcripts / "m_azri-text_c-1.azr");  // a green step's program is gone
    const UnitRun missing = scenario.run(2, true, false);
    CHECK((missing.failure.has_value() && missing.records.empty() && missing.seen.empty()));
    CHECK(missing.failure.value_or("").find("cannot read the saved program") != std::string::npos);
    Chain broken = scenario.chain;  // state_k: an edit that does not apply names its step
    broken.steps[1].edits[0] = "<<<<<<< FIND\nnot there\n=======\nx\n>>>>>>> REPLACE\n";
    std::string error;
    CHECK_FALSE(azri::ai::chain_state(broken, azri::ai::Lang::azri, 2, &error).has_value());
    CHECK(error.find("c-2") != std::string::npos);
}
