// Tests of the opencode driver (bench/ai/opencode.hpp, bench/ai/stream.hpp): the
// line parser (session id, turns, self-tests, denials, AZ-code texts), the
// opencode.json of each arm, the argv of a round and of the export, the token
// deltas, the --claude/--opencode choice and the model ids, and the workspace and
// config-directory preparation. The end-to-end run is ctest azri_ai_run_fake_opencode
// and the exit code 2 of the usage errors is ctest azri_ai_run_harness_usage.

#include <cstdint>
#include <cstdlib>
#include <optional>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <doctest.h>

#include "ai/driver.hpp"
#include "ai/files.hpp"
#include "ai/opencode.hpp"
#include "ai/process.hpp"
#include "ai/stream.hpp"

namespace {

namespace fs = std::filesystem;
using azri::ai::Arm;
using azri::ai::OpencodeLine;
using azri::ai::read_opencode_line;
using azri::ai::SessionTokens;

// A tool_use line with the given part.tool and part.state (compact JSON text).
std::string tool_line(std::string_view tool, std::string_view state) {
    return R"json({"type":"tool_use","timestamp":1,"sessionID":"ses_1","part":{"tool":")json" +
           std::string(tool) + R"json(","state":)json" + std::string(state) + "}}";
}

std::string shell_line(std::string_view command_json) {
    return tool_line("shell", R"json({"status":"completed","input":{"command":)json" +
                                  std::string(command_json) + "}}");
}

std::string execute_line(std::string_view code_json) {
    return tool_line("execute", R"json({"status":"completed","input":{"code":)json" +
                                    std::string(code_json) + "}}");
}

// An empty directory under .scratch that is removed again.
class Scratch {
public:
    Scratch() {
        std::error_code ignored;
        fs::remove_all(directory(), ignored);
        fs::create_directories(directory(), ignored);
    }
    Scratch(const Scratch&) = delete;
    Scratch& operator=(const Scratch&) = delete;
    ~Scratch() {
        std::error_code ignored;
        fs::remove_all(directory(), ignored);
    }
    static fs::path directory() { return azri::ai::utf8_path(AZRI_SOURCE_DIR "/.scratch/ai_opencode_test"); }
};

}  // namespace

TEST_CASE("opencode line: type, session id and non-JSON lines") {
    const OpencodeLine start = read_opencode_line(
        R"json({"type":"step_start","timestamp":1,"sessionID":"ses_1","part":{"type":"step-start"}})json");
    CHECK(start.json);
    CHECK(start.step_start);
    CHECK_FALSE(start.is_error);
    REQUIRE(start.session_id.has_value());
    CHECK(*start.session_id == "ses_1");

    const OpencodeLine text = read_opencode_line(
        R"json({"type":"text","sessionID":"ses_1","part":{"text":"AZ-E0301 in the model's own text"}})json");
    CHECK(text.json);
    CHECK_FALSE(text.step_start);
    CHECK(text.tool_texts.empty());  // only tool_use parts are scanned

    const OpencodeLine error = read_opencode_line(R"json({"type":"error","error":{"name":"x"}})json");
    CHECK(error.json);
    CHECK(error.is_error);
    CHECK_FALSE(error.session_id.has_value());

    const OpencodeLine crlf = read_opencode_line("{\"type\":\"step_start\",\"sessionID\":\"s\"}\r");
    CHECK(crlf.step_start);

    CHECK_FALSE(read_opencode_line("not json").json);
    CHECK_FALSE(read_opencode_line("").json);
    CHECK_FALSE(read_opencode_line("[1]").json);
    const OpencodeLine numeric = read_opencode_line(R"json({"type":"step_start","sessionID":7})json");
    CHECK(numeric.json);
    CHECK_FALSE(numeric.session_id.has_value());  // a sessionID that is not a string is none
}

TEST_CASE("opencode line: self-tests are `bash test.sh` in shell and azri.test( in execute") {
    CHECK(read_opencode_line(shell_line(R"json("bash test.sh")json")).self_tests == 1);
    CHECK(read_opencode_line(shell_line(R"json("  bash test.sh \n")json")).self_tests == 1);
    CHECK(read_opencode_line(shell_line(R"json("bash test.sh 2>&1")json")).self_tests == 0);
    CHECK(read_opencode_line(shell_line(R"json("bash test.sh && ls")json")).self_tests == 0);
    CHECK(read_opencode_line(shell_line(R"json("ls")json")).self_tests == 0);
    // the same command in another tool is not a self-test
    CHECK(read_opencode_line(tool_line("write", R"json({"status":"completed","input":{"command":"bash test.sh"}})json"))
              .self_tests == 0);

    CHECK(read_opencode_line(execute_line(R"json("const r = await tools.azri.test({});")json")).self_tests == 1);
    CHECK(read_opencode_line(execute_line(R"json("await tools.azri.check({})")json")).self_tests == 0);
    CHECK(read_opencode_line(tool_line("shell", R"json({"status":"completed","input":{"code":"azri.test("}})json"))
              .self_tests == 0);
    // a tool_use without state or input is none of these
    CHECK(read_opencode_line(R"json({"type":"tool_use","part":{"tool":"shell"}})json").self_tests == 0);
    CHECK(read_opencode_line(R"json({"type":"tool_use"})json").self_tests == 0);
}

TEST_CASE("opencode line: denials are tool_use errors starting with Permission denied") {
    const auto denied = [](std::string_view error) {
        return read_opencode_line(tool_line("shell", R"json({"status":"error","input":{"command":"ls"},"error":")json" +
                                                         std::string(error) + R"json("})json"))
            .denials;
    };
    CHECK(denied("Permission denied: shell") == 1);
    CHECK(denied("Permission denied: external_directory") == 1);
    CHECK(denied("permission denied: shell") == 0);
    CHECK(denied("The tool failed: Permission denied") == 0);
    // a completed tool_use is never a denial, whatever its output says
    CHECK(read_opencode_line(tool_line("shell", R"json({"status":"completed","input":{"command":"ls"},"output":"Permission denied"})json"))
              .denials == 0);
    CHECK(read_opencode_line(tool_line("shell", R"json({"status":"error","error":"boom"})json")).denials == 0);
    // another line type with the same words is not a denial either
    CHECK(read_opencode_line(R"json({"type":"text","part":{"state":{"status":"error","error":"Permission denied: x"}}})json")
              .denials == 0);
}

TEST_CASE("opencode line: the output and the error of a tool_use feed the AZ-code count") {
    const OpencodeLine line = read_opencode_line(
        tool_line("write", R"json({"status":"error","input":{"path":"main.azr","content":"AZ-E9999"},"output":"AZ-E0301 AZ-W0001","error":"AZ-E0301 failed"})json"));
    REQUIRE(line.tool_texts.size() == 2U);
    azri::ai::DiagnosticCounts counts;
    for (const std::string& text : line.tool_texts) {
        azri::ai::count_diagnostics(text, counts);
    }
    CHECK(counts.size() == 2U);
    CHECK(counts["AZ-E0301"] == 2);
    CHECK(counts["AZ-W0001"] == 1);  // the input (AZ-E9999) is not scanned
}

TEST_CASE("opencode.json of each arm") {
    const fs::path azri = "C:\\tools\\azri.exe";
    const std::string text_arm =
        R"json({"permission":{"edit":"allow","read":"allow","glob":"deny","grep":"deny","list":"deny",)json"
        R"json("task":"deny","todowrite":"deny","websearch":"deny","codesearch":"deny","webfetch":"deny",)json"
        R"json("browser":"deny","external_directory":"deny","bash":{"*":"deny","bash test.sh":"allow"}}})json";
    CHECK(azri::ai::opencode_json(Arm::python, azri) == text_arm);
    CHECK(azri::ai::opencode_json(Arm::cpp, azri) == text_arm);
    CHECK(azri::ai::opencode_json(Arm::azri_text, azri) == text_arm);

    CHECK(azri::ai::opencode_json(Arm::azri_mcp, azri) ==
          R"json({"permission":{"edit":"deny","read":"deny","glob":"deny","grep":"deny","list":"deny",)json"
          R"json("task":"deny","todowrite":"deny","websearch":"deny","codesearch":"deny","webfetch":"deny",)json"
          R"json("browser":"deny","external_directory":"deny","bash":{"*":"deny","bash test.sh":"allow"}},)json"
          R"json("mcp":{"azri":{"type":"local","command":["C:\\tools\\azri.exe","mcp","."],"enabled":true}}})json");
}

TEST_CASE("opencode argv: the message is never positional") {
    const fs::path opencode = "opencode.exe";
    CHECK(azri::ai::opencode_run_argv(opencode, "opencode-go/glm-5.3", "") ==
          std::vector<std::string>{"opencode.exe", "run", "--standalone", "--format", "json",
                                   "--model", "opencode-go/glm-5.3"});
    CHECK(azri::ai::opencode_run_argv(opencode, "opencode-go/glm-5.3", "ses_abc") ==
          std::vector<std::string>{"opencode.exe", "run", "--standalone", "--format", "json",
                                   "--model", "opencode-go/glm-5.3", "--session", "ses_abc"});
    CHECK(azri::ai::opencode_export_argv(opencode, "ses_abc") ==
          std::vector<std::string>{"opencode.exe", "session", "export", "--standalone", "ses_abc"});
}

TEST_CASE("opencode export tokens and the round usage as a difference") {
    // The two exports measured on 2026-12-08 (Docs/measurements/2026-12-07-p3.md);
    // cache.write was 0 there, so this one has a value of its own.
    const std::optional<SessionTokens> first = azri::ai::read_export_tokens(
        R"json({"info":{"id":"ses_1","tokens":{"input":9610,"output":421,"reasoning":1006,"cache":{"read":35776,"write":100}},"cost":0},"messages":[]})json");
    const std::optional<SessionTokens> second = azri::ai::read_export_tokens(
        R"json({"info":{"id":"ses_1","tokens":{"input":9752,"output":424,"reasoning":1029,"cache":{"read":48384,"write":160}},"cost":0},"messages":[{"x":1}]})json");
    REQUIRE(first.has_value());
    REQUIRE(second.has_value());
    CHECK(first->input == 9610);
    CHECK(first->output == 421);
    CHECK(first->reasoning == 1006);
    CHECK(first->cache_read == 35776);
    CHECK(first->cache_write == 100);

    const azri::ai::Usage round1 = azri::ai::usage_between(SessionTokens{}, *first);
    CHECK(round1.input == 9610);
    CHECK(round1.cache_creation == 100);
    CHECK(round1.cache_read == 35776);
    CHECK(round1.output == 421 + 1006);  // output + reasoning

    const azri::ai::Usage round2 = azri::ai::usage_between(*first, *second);
    CHECK(round2.input == 142);
    CHECK(round2.cache_creation == 60);
    CHECK(round2.cache_read == 12608);
    CHECK(round2.output == (424 + 1029) - (421 + 1006));

    // a missing count is 0; no info.tokens, or no JSON, is no export
    const std::optional<SessionTokens> sparse =
        azri::ai::read_export_tokens(R"json({"info":{"tokens":{"input":5}}})json");
    REQUIRE(sparse.has_value());
    CHECK(sparse->input == 5);
    CHECK(sparse->cache_read == 0);
    CHECK_FALSE(azri::ai::read_export_tokens(R"json({"info":{"id":"x"}})json").has_value());
    CHECK_FALSE(azri::ai::read_export_tokens(R"json({"messages":[]})json").has_value());
    CHECK_FALSE(azri::ai::read_export_tokens("not json").has_value());
}

TEST_CASE("run takes exactly one of --claude and --opencode") {
    CHECK_FALSE(azri::ai::harness_choice_error(true, false).has_value());
    CHECK_FALSE(azri::ai::harness_choice_error(false, true).has_value());
    const std::optional<std::string> both = azri::ai::harness_choice_error(true, true);
    REQUIRE(both.has_value());
    CHECK(both->find("exactly one of --claude and --opencode") != std::string::npos);
    const std::optional<std::string> neither = azri::ai::harness_choice_error(false, false);
    REQUIRE(neither.has_value());
    CHECK(neither->find("missing --claude or --opencode") != std::string::npos);
}

TEST_CASE("opencode model ids are provider/model") {
    CHECK(azri::ai::valid_opencode_model("opencode-go/glm-5.3"));
    CHECK(azri::ai::valid_opencode_model("openrouter/anthropic/claude"));
    CHECK_FALSE(azri::ai::valid_opencode_model(""));
    CHECK_FALSE(azri::ai::valid_opencode_model("glm-5.3"));
    CHECK_FALSE(azri::ai::valid_opencode_model("/glm"));
    CHECK_FALSE(azri::ai::valid_opencode_model("opencode-go/"));
    CHECK_FALSE(azri::ai::valid_opencode_model("a//b"));
    CHECK_FALSE(azri::ai::valid_opencode_model("a/../b"));
    CHECK_FALSE(azri::ai::valid_opencode_model("a\\b/c"));
    CHECK_FALSE(azri::ai::valid_opencode_model("a:b/c"));
}

TEST_CASE("the opencode workspace is a git project holding opencode.json") {
    const Scratch scratch;
    const fs::path workspace = Scratch::directory() / "ws";
    std::error_code error;
    fs::create_directories(workspace, error);
    const fs::path azri = "C:\\tools\\azri.exe";
    const std::optional<std::string> failure =
        azri::ai::prepare_opencode_workspace(workspace, Arm::azri_mcp, azri);
    CHECK_MESSAGE(!failure.has_value(), failure.value_or(""));
    CHECK(fs::is_directory(workspace / ".git", error));
    const std::optional<std::string> written = azri::ai::read_file(workspace / "opencode.json");
    REQUIRE(written.has_value());
    CHECK(*written == azri::ai::opencode_json(Arm::azri_mcp, azri));
}

TEST_CASE("XDG_CONFIG_HOME is an empty opencode-config directory under --work") {
    const Scratch scratch;
    const fs::path work = Scratch::directory() / "work";
    const fs::path config = work / "opencode-config";
    std::error_code error;
    fs::create_directories(config, error);
    CHECK(azri::ai::write_file(config / "stale.json", "{}"));  // a leftover is removed
    const std::optional<std::string> failure = azri::ai::isolate_opencode_config(work);
    CHECK_MESSAGE(!failure.has_value(), failure.value_or(""));
    CHECK(fs::is_directory(config, error));
    const bool empty = fs::directory_iterator(config, error) == fs::directory_iterator();
    CHECK(empty);
    const char* const xdg = std::getenv("XDG_CONFIG_HOME");
    REQUIRE(xdg != nullptr);
    CHECK(std::string(xdg) == azri::ai::path_utf8(config));
}
