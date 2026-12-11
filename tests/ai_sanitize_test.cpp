// Tests of the sanitizer mode of the AI benchmark (`--sanitize`, bench/ai/sanitize.hpp;
// Docs/measurements/2026-12-07-p3.md, section Protocol, "Sanitizers"): the list, the C++
// build argv, real programs built by the default toolchain with and without AddressSanitizer
// and UBSan, python cases, the record fields, test.sh and the report section. Every case
// name starts with `sanitize` (ctest azri_tests_sanitize). Programs are built under
// `.scratch/ai_sanitize_test-*` of the source tree, removed when the test ends.

#include <cstddef>
#include <filesystem>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <doctest.h>

#include "ai/commands.hpp"
#include "ai/driver.hpp"
#include "ai/files.hpp"
#include "ai/lang.hpp"
#include "ai/process.hpp"
#include "ai/program.hpp"
#include "ai/report.hpp"
#include "ai/sanitize.hpp"
#include "azri/json.hpp"
#include "scratch_dir.hpp"

namespace {

namespace fs = std::filesystem;
using azri::ai::Case;
using azri::ai::CaseResult;
using azri::ai::Lang;
using azri::ai::Toolchain;

azri::ai::Toolchain sanitized(std::vector<std::string> names) {
    Toolchain tools = azri::ai::default_toolchain();
    tools.sanitizers = std::move(names);
    return tools;
}

Case probe(std::string stdout_text, int exit_code) {
    Case item;
    item.name = "probe";
    item.stdout_text = std::move(stdout_text);
    item.exit_code = exit_code;
    return item;
}

// Writes `source` as main.<ext> of the fresh directory `root`/`name`, builds it with
// `tools` and runs `item` on it once.
CaseResult build_and_run(const fs::path& root, const std::string& name, Lang lang,
                         const std::string& source, const Case& item, const Toolchain& tools) {
    const fs::path dir = root / name;
    fs::create_directories(dir);
    REQUIRE(azri::ai::write_file(dir / std::string(azri::ai::source_name(lang)), source));
    const azri::ai::BuildResult built = azri::ai::build(lang, dir, tools);
    INFO(built.output);
    REQUIRE(built.ok);
    const std::vector<CaseResult> results =
        azri::ai::run_cases(lang, dir, {item}, tools, root / (name + "-cases"));
    REQUIRE(results.size() == 1);
    return results.front();
}

// A dangling reference into a std::vector that grew: it prints 103 and exits 0, then
// reads the freed first buffer. Without a sanitizer that read goes unseen.
const std::string dangling_source =
    "#include <cstdio>\n"
    "#include <vector>\n"
    "int main() {\n"
    "    std::vector<int> values{1, 2, 3};\n"
    "    int& first = values[0];\n"
    "    for (int i = 0; i < 100; ++i) {\n"
    "        values.push_back(i);\n"
    "    }\n"
    "    std::printf(\"%d\\n\", static_cast<int>(values.size()));\n"
    "    std::fflush(stdout);\n"
    "    volatile int sink = first;  // reads the freed first buffer\n"
    "    (void)sink;\n"
    "    return 0;\n"
    "}\n";

// A signed int overflow (INT_MAX + 1, argc is 1) after the expected stdout, in a program
// whose expected exit is 1: under UBSan its exit and stdout still match.
const std::string overflow_source =
    "#include <climits>\n"
    "#include <cstdio>\n"
    "int main(int argc, char**) {\n"
    "    std::puts(\"sum\");\n"
    "    std::fflush(stdout);\n"
    "    volatile int big = INT_MAX;\n"
    "    const int total = big + argc;  // signed overflow\n"
    "    volatile int sink = total;\n"
    "    (void)sink;\n"
    "    return 1;\n"
    "}\n";

// A record of two rounds: round 1 failed b (by a sanitizer report) and c, round 2 passed.
azri::ai::RunRecord two_round_record(azri::ai::Arm arm, std::string key) {
    azri::ai::RunRecord record;
    record.key = std::move(key);
    record.label = "san";
    record.task = "t1";
    record.kind = "greenfield";
    record.category = "basic";
    record.arm = arm;
    record.model = "claude-opus-5-5";
    record.seed = 1;
    record.order = 1;
    record.started = "2026-12-11T00:00:00Z";
    azri::ai::RoundRecord first;
    first.round = 1;
    first.build_ok = true;
    first.passed = 1;
    first.total = 3;
    first.failed = {"b", "c"};
    first.sanitizer_failed = {"b"};
    azri::ai::RoundRecord second;
    second.round = 2;
    second.build_ok = true;
    second.passed = 3;
    second.total = 3;
    record.rounds = {first, second};
    return record;
}

// Inserts `inserted` right after the next `marker` at or after `from`; `from` moves past it.
void insert_after_marker(std::string& text, std::size_t& from, std::string_view marker,
                         std::string_view inserted) {
    const std::size_t found = text.find(marker, from);
    REQUIRE(found != std::string::npos);
    const std::size_t at = found + marker.size();
    text.insert(at, inserted);
    from = at + inserted.size();
}

}  // namespace

TEST_CASE("sanitize list accepts address and undefined and refuses empty, duplicate and unknown names") {
    for (const std::string_view list :
         {"address", "undefined", "address,undefined", "undefined,address"}) {
        CHECK_FALSE(azri::ai::sanitize_list_error(list).has_value());
    }
    CHECK(azri::ai::parse_sanitize_list("undefined,address") ==
          std::vector<std::string>{"undefined", "address"});
    CHECK(azri::ai::parse_sanitize_list("").empty());
    CHECK(azri::ai::sanitize_list_text({"address", "undefined"}) == "address,undefined");
    CHECK(azri::ai::sanitize_argument({}).empty());
    CHECK(azri::ai::sanitize_argument({"undefined"}) == " --sanitize undefined");

    const auto error = [](std::string_view list) {
        return azri::ai::sanitize_list_error(list).value_or("");
    };
    CHECK(error("") == "--sanitize '' has an empty element");
    CHECK(error("address,") == "--sanitize 'address,' has an empty element");
    CHECK(error(",undefined") == "--sanitize ',undefined' has an empty element");
    CHECK(error("address,address") == "sanitizer 'address' is given twice in --sanitize");
    CHECK(error("leak") == "unknown sanitizer 'leak' (--sanitize takes address and undefined)");
    CHECK(error("address,thread") ==
          "unknown sanitizer 'thread' (--sanitize takes address and undefined)");
    CHECK(error("Address") == "unknown sanitizer 'Address' (--sanitize takes address and undefined)");
}

TEST_CASE("sanitize reads the SUMMARY line of a sanitizer report and nothing else") {
    CHECK(azri::ai::sanitizer_summary(
              "==1==ERROR: AddressSanitizer: heap-use-after-free\r\n"
              "SUMMARY: AddressSanitizer: heap-use-after-free t.cpp:7:3 in main\r\n")
              .value_or("") == "AddressSanitizer: heap-use-after-free t.cpp:7:3 in main");
    CHECK(azri::ai::sanitizer_summary(
              "t.cpp:7:40: runtime error: signed integer overflow\n"
              "SUMMARY: UndefinedBehaviorSanitizer: undefined-behavior t.cpp:7:40")
              .value_or("") == "UndefinedBehaviorSanitizer: undefined-behavior t.cpp:7:40");
    CHECK_FALSE(azri::ai::sanitizer_summary("SUMMARY: 3 tests passed\n").has_value());
    CHECK_FALSE(azri::ai::sanitizer_summary("  SUMMARY: AddressSanitizer: x\n").has_value());
    CHECK_FALSE(azri::ai::sanitizer_summary("").has_value());
}

TEST_CASE("sanitize adds its flags to the cpp build argv after cxx_flags and nothing else") {
    const azri_test::ScratchDir scratch("ai_sanitize_test");
    const Toolchain plain = azri::ai::default_toolchain();
    const Toolchain both = sanitized({"address", "undefined"});
    std::vector<std::string> expected{azri::ai::path_utf8(plain.cxx)};
    expected.insert(expected.end(), plain.cxx_flags.begin(), plain.cxx_flags.end());
    std::vector<std::string> with_flags = expected;
    for (const char* flag : {"-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                             "-fno-omit-frame-pointer", "-g"}) {
        with_flags.emplace_back(flag);
    }
    for (const char* tail : {"main.cpp", "-o", "main.exe"}) {  // no .cpp in the directory
        expected.emplace_back(tail);
        with_flags.emplace_back(tail);
    }
    CHECK(azri::ai::build_argv(Lang::cpp, scratch.path(), plain) == expected);
    CHECK(azri::ai::build_argv(Lang::cpp, scratch.path(), both) == with_flags);
    const std::vector<std::string> undefined =
        azri::ai::build_argv(Lang::cpp, scratch.path(), sanitized({"undefined"}));
    REQUIRE(undefined.size() == expected.size() + 4);
    CHECK(undefined[expected.size() - 3] == "-fsanitize=undefined");
    for (const Lang lang : {Lang::python, Lang::azri}) {
        CHECK(azri::ai::build_argv(lang, scratch.path(), both) ==
              azri::ai::build_argv(lang, scratch.path(), plain));
    }
    // `run` grades with graded_toolchain: the list must reach the hidden evaluation.
    CHECK(azri::ai::graded_toolchain(sanitized({"address"}), azri::ai::Arm::cpp).sanitizers ==
          std::vector<std::string>{"address"});
}

TEST_CASE("sanitize address fails a dangling vector reference that passes without it") {
    const azri_test::ScratchDir scratch("ai_sanitize_test");
    const Case item = probe("103\n", 0);
    const CaseResult plain = build_and_run(scratch.path(), "plain", Lang::cpp, dangling_source,
                                           item, azri::ai::default_toolchain());
    CHECK(plain.passed);
    CHECK(plain.reason.empty());
    CHECK(plain.sanitizer.empty());

    const Toolchain address = sanitized({"address"});
    const CaseResult checked =
        build_and_run(scratch.path(), "address", Lang::cpp, dangling_source, item, address);
    CHECK_FALSE(checked.passed);
    CHECK(checked.reason.starts_with("sanitizer: AddressSanitizer: heap-use-after-free"));
    CHECK(checked.stdout_text == "103\n");
    CHECK(checked.sanitizer.find("ERROR: AddressSanitizer: heap-use-after-free") !=
          std::string::npos);
    CHECK(checked.sanitizer.size() <= azri::ai::sanitizer_report_limit);
    CHECK(checked.sanitizer.find('\r') == std::string::npos);
    CHECK(azri::ai::sanitizer_failed_names({plain, checked}) == std::vector<std::string>{"probe"});

    // The repair message shows the report after the stdout blocks.
    azri::ai::Evaluation evaluation;
    evaluation.build_ok = true;
    evaluation.results = {checked};
    const std::string message = azri::ai::repair_message(evaluation, {item});
    CHECK(message.find("  actual stdout:\n103\n  sanitizer report:\n" + checked.sanitizer) !=
          std::string::npos);

    // So does `test` (what test.sh runs), with the same toolchain.
    const fs::path workspace = scratch.path() / "workspace";
    fs::create_directories(workspace);
    REQUIRE(azri::ai::write_file(workspace / "main.cpp", dangling_source));
    REQUIRE(azri::ai::write_file(
        scratch.path() / "cases.json",
        R"([{"name": "probe", "args": [], "files": {}, "stdout": "103\n", "exit": 0}])"));
    azri::ai::TestOptions options;
    options.lang = Lang::cpp;
    options.cases = scratch.path() / "cases.json";
    options.dir = workspace;
    options.tools = address;
    std::ostringstream out;
    CHECK(azri::ai::test_command(options, out) == 1);
    const std::string text = out.str();
    CHECK(text.starts_with("fail probe\n"));
    CHECK(text.find("  actual stdout:\n103\n  sanitizer report:\n") != std::string::npos);
    CHECK(text.find("AddressSanitizer: heap-use-after-free") != std::string::npos);
    CHECK(text.ends_with("0/1 passed\n"));
}

TEST_CASE("sanitize undefined fails a signed overflow even when its exit and stdout match") {
    const azri_test::ScratchDir scratch("ai_sanitize_test");
    const Case item = probe("sum\n", 1);
    const CaseResult plain = build_and_run(scratch.path(), "plain", Lang::cpp, overflow_source,
                                           item, azri::ai::default_toolchain());
    CHECK(plain.passed);
    CHECK(plain.reason.empty());

    const CaseResult checked = build_and_run(scratch.path(), "undefined", Lang::cpp,
                                             overflow_source, item, sanitized({"undefined"}));
    CHECK_FALSE(checked.passed);
    CHECK(checked.reason.starts_with("sanitizer: UndefinedBehaviorSanitizer"));
    CHECK(checked.exit_code == 1);
    CHECK(checked.stdout_text == "sum\n");
    CHECK(checked.sanitizer.find("signed integer overflow") != std::string::npos);
}

TEST_CASE("sanitize leaves python builds and cases alone") {
    const azri_test::ScratchDir scratch("ai_sanitize_test");
    const std::string source =
        "import sys\n"
        "sys.stderr.write('SUMMARY: AddressSanitizer: heap-use-after-free main.py:1:1 in main\\n')\n"
        "print('ok')\n";
    const CaseResult result = build_and_run(scratch.path(), "python", Lang::python, source,
                                            probe("ok\n", 0), sanitized({"address", "undefined"}));
    CHECK(result.passed);
    CHECK(result.reason.empty());
    CHECK(result.sanitizer.empty());
}

TEST_CASE("sanitize record fields round-trip through parse_records and are absent without sanitizers") {
    azri::ai::RunRecord record = two_round_record(azri::ai::Arm::cpp, "claude-opus-5-5/cpp/t1");
    const std::string plain = azri::ai::record_json(record);
    CHECK(azri::ai::sanitized_record_json(record) == plain);
    CHECK(plain.find("sanitize") == std::string::npos);

    record.sanitize = "address,undefined";
    CHECK(azri::ai::record_json(record) == plain);
    std::string expected = plain;
    std::size_t from = 0;
    insert_after_marker(expected, from, "\"denials\":0", ",\"sanitizer_failed\":[\"b\"]");
    insert_after_marker(expected, from, "\"denials\":0", ",\"sanitizer_failed\":[]");
    expected.insert(expected.size() - 1, ",\"sanitize\":\"address,undefined\"");
    const std::string line = azri::ai::sanitized_record_json(record);
    CHECK(line == expected);

    const azri::ai::ParsedRecords parsed = azri::ai::parse_records(line + "\n");
    CHECK(parsed.errors.empty());
    REQUIRE(parsed.records.size() == 1);
    const azri::Json& read = parsed.records.front();
    REQUIRE(read.find("sanitize") != nullptr);
    CHECK(read.find("sanitize")->as_string().value_or("") == "address,undefined");
    REQUIRE(read.find("rounds") != nullptr);
    const std::vector<azri::Json>& rounds = read.find("rounds")->items();
    REQUIRE(rounds.size() == 2);
    REQUIRE(rounds[0].find("sanitizer_failed") != nullptr);
    REQUIRE(rounds[1].find("sanitizer_failed") != nullptr);
    CHECK(azri::to_json(*rounds[0].find("sanitizer_failed")) == "[\"b\"]");
    CHECK(azri::to_json(*rounds[1].find("sanitizer_failed")) == "[]");

    std::string bad_list = line;
    bad_list.replace(bad_list.find("address,undefined"), 17, "leak");
    const azri::ai::ParsedRecords refused = azri::ai::parse_records(bad_list + "\n");
    REQUIRE(refused.errors.size() == 1);
    CHECK(refused.errors.front().find("field 'sanitize'") != std::string::npos);

    std::string bad_round = line;
    bad_round.replace(bad_round.find("[\"b\"]"), 5, "[1]");
    const azri::ai::ParsedRecords refused_round = azri::ai::parse_records(bad_round + "\n");
    REQUIRE(refused_round.errors.size() == 1);
    CHECK(refused_round.errors.front().find("field 'sanitizer_failed'") != std::string::npos);
}

TEST_CASE("sanitize test.sh carries --sanitize only when the run has it") {
    Toolchain tools;
    tools.azri = "/x/azri";
    tools.cxx = "/x/c++";
    const fs::path bench = "/x/azri_ai_bench";
    const std::string prefix =
        "#!/bin/sh\nexec '/x/azri_ai_bench' test --lang cpp --cases visible.json";
    CHECK(azri::ai::test_script(bench, Lang::cpp, azri::ai::ProgramForm::one_file, tools) ==
          prefix + " --azri '/x/azri' --cxx '/x/c++'\n");
    tools.sanitizers = {"address", "undefined"};
    CHECK(azri::ai::test_script(bench, Lang::cpp, azri::ai::ProgramForm::one_file, tools) ==
          prefix + " --azri '/x/azri' --cxx '/x/c++' --sanitize address,undefined\n");
    CHECK(azri::ai::test_script(bench, Lang::python, azri::ai::ProgramForm::directory, tools)
              .ends_with(" --form directory --azri '/x/azri' --cxx '/x/c++' --sanitize "
                         "address,undefined\n"));
}

TEST_CASE("sanitize report section appears only with sanitized records") {
    const std::optional<azri::Json> plain = azri::parse_json(azri::ai::sanitized_record_json(
        two_round_record(azri::ai::Arm::cpp, "claude-opus-5-5/cpp/t1")));
    REQUIRE(plain.has_value());
    CHECK(azri::ai::render_report({*plain}).find("## Sanitizer") == std::string::npos);
    CHECK(azri::ai::render_sanitizer({*plain}).empty());

    azri::ai::RunRecord cpp = two_round_record(azri::ai::Arm::cpp, "claude-opus-5-5/cpp/t2");
    cpp.task = "t2";
    cpp.sanitize = "address";
    azri::ai::RunRecord python =
        two_round_record(azri::ai::Arm::python, "claude-opus-5-5/python/t2");
    python.task = "t2";
    python.sanitize = "address";
    python.rounds[0].sanitizer_failed.clear();
    std::vector<azri::Json> records{*plain};
    for (const azri::ai::RunRecord* record : {&cpp, &python}) {
        const std::optional<azri::Json> json =
            azri::parse_json(azri::ai::sanitized_record_json(*record));
        REQUIRE(json.has_value());
        records.push_back(*json);
    }
    const std::string report = azri::ai::render_report(records);
    const std::size_t at = report.find("## Sanitizer\n");
    REQUIRE(at != std::string::npos);
    CHECK(at < report.find("## Stop gate"));
    CHECK(report.find("## Sanitizer", at + 1) == std::string::npos);
    // The unsanitized record is not counted; python comes before cpp (the order of Arm).
    CHECK(report.find("| claude-opus-5-5 | python | 1 | 0 | 0 | 0 |\n"
                      "| claude-opus-5-5 | cpp | 1 | 1 | 1 | 1 |\n") != std::string::npos);
}
