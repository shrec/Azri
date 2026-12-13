// Tests of the claude argv of a suite step (card SCB-2): the suite limits and the run.sh rule
// that replaces test.sh's in every arm, while a task's and a chain step's argv stay as they
// were. Moved out of tests/ai_suite_run_test.cpp (HARN-2) to keep that file under 800 lines;
// it needs no fixture, so it runs in azri_tests.

#include <doctest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "ai/driver.hpp"
#include "ai/lang.hpp"
#include "ai/suite_run.hpp"

using azri::ai::Arm;

TEST_CASE("suite limits and run.sh rule for every arm; tasks and chains keep their argv") {
    const azri::ai::RunSettings settings{};
    CHECK(settings.round_timeout == std::chrono::seconds(900));
    CHECK(settings.max_turns == 40);
    CHECK_FALSE(settings.run_script);
    const azri::ai::RunSettings limited = azri::ai::suite_settings(settings);
    CHECK(limited.round_timeout == std::chrono::seconds(3600));
    CHECK(limited.max_turns == 200);
    CHECK(limited.run_script);
    const auto position = [](const std::vector<std::string>& argv, std::string_view name) {
        const auto found = std::find(argv.begin(), argv.end(), name);
        REQUIRE(found != argv.end());
        return static_cast<std::size_t>(found - argv.begin()) + 1;  // the option's value
    };
    for (const Arm arm : azri::ai::known_arms) {
        INFO(azri::ai::arm_name(arm));
        const std::vector<std::string> argv = azri::ai::claude_argv("claude", "m", arm, "azri");
        const std::vector<std::string> suite_argv = azri::ai::claude_argv(
            "claude", "m", arm, "azri", limited.max_turns, limited.run_script);
        REQUIRE(argv.size() == suite_argv.size());
        const std::size_t value = position(argv, "--max-turns");
        const std::size_t allowed = position(argv, "--allowedTools");
        CHECK(argv[value] == "40");
        CHECK(suite_argv[value] == "200");
        // A suite step's rule replaces test.sh's; every other allowed tool stays.
        std::string expected = argv[allowed];
        const std::size_t rule = expected.find("Bash(bash test.sh)");
        REQUIRE(rule != std::string::npos);
        CHECK(suite_argv[allowed] ==
              expected.replace(rule, std::string_view("Bash(bash test.sh)").size(),
                               "Bash(bash run.sh:*)"));
        for (std::size_t index = 0; index < argv.size(); ++index) {
            if (index != value && index != allowed) {
                CHECK(argv[index] == suite_argv[index]);
            }
        }
    }
    const auto suite_allowed = [&](Arm arm) {
        const std::vector<std::string> argv = azri::ai::claude_argv(
            "claude", "m", arm, "azri", limited.max_turns, limited.run_script);
        return argv[position(argv, "--allowedTools")];
    };
    CHECK(suite_allowed(Arm::python) == "Read,Edit,Write,Bash(bash run.sh:*)");
    CHECK(suite_allowed(Arm::azri_mcp) ==
          "Bash(bash run.sh:*),mcp__azri__read,mcp__azri__edit,mcp__azri__transaction,"
          "mcp__azri__check,mcp__azri__test,mcp__azri__run,mcp__azri__explain");
    // A task's and a chain step's argv: test.sh's rule, as always.
    const std::vector<std::string> chain_argv =
        azri::ai::claude_argv("claude", "m", Arm::python, "azri");
    CHECK(chain_argv[position(chain_argv, "--allowedTools")] == "Read,Edit,Write,Bash(bash test.sh)");
}
