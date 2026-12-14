#pragma once

// `run --suites` (Docs/measurements/2026-12-07-p3.md, section Protocol, "Suite units";
// card SCB-2). A suite unit is one (model, arm, suite) of the external pytest-judged suites
// (suites.hpp): one workspace for all the suite's steps, one fresh model process per step
// (run_judged of driver.hpp), and the one step loop of the chains (run_unit_steps of
// chain_run.hpp) without a reset: every step continues from the program the step before it
// left. Step k's first message is checkpoint_k.md and the fixed suite part; each round is
// judged by judge_suite on the tests of checkpoints 1..k.
//
// The units come from `schedule` over the suite ids: a unit's key is `<model>/<arm>/<suite>`,
// a step's `<model>/<arm>/<suite>-<k>` and its order the unit's.

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "chain_run.hpp"
#include "driver.hpp"
#include "suites.hpp"

namespace azri::ai {

// The limits of a suite step, for every arm: a round may take an hour and claude 200 turns
// (tasks and chains keep round_limit and default_max_turns). The judgement of a round is not
// part of the round's seconds.
inline constexpr std::chrono::seconds suite_round_limit{3600};
inline constexpr std::size_t suite_max_turns = 200;
// The repair message lists at most this many failing tests, each with at most this many
// bytes of its failure text and of its sanitizer report.
inline constexpr std::size_t suite_shown_failures = 3;
inline constexpr std::size_t suite_failure_text_limit = 1500;
// The `category` of a suite step's record; the report tells suite steps apart by it.
inline constexpr std::string_view suite_category = "suite";

// `settings` with the suite limits (suite_round_limit, suite_max_turns) and run_script set:
// every step's workspace gets run.sh (run_script of commands.hpp) and claude may run it.
RunSettings suite_settings(const RunSettings& settings);

// A suite unit with steps still to run.
struct PendingSuite {
    Planned unit;
    const Suite* suite = nullptr;
    // 1-based: the first step without a record; for a start suite never before its start step.
    std::size_t first_step = 1;
    bool after_reset = false;  // an earlier step of the unit ended without green
};

// The step k of a suite unit: task `<suite>-<k>`, key `<model>/<arm>/<suite>-<k>`.
Planned suite_step_planned(const Planned& unit, const Suite& suite, std::size_t k);

// The units that still have a step without a record, in schedule order (recorded_prefix of
// chain_run.hpp, from the suite's first_suite_step); a unit whose suite is not in `suites` is
// left out.
std::vector<PendingSuite> pending_suites(const std::vector<Planned>& units,
                                         const std::vector<Suite>& suites,
                                         const RecordedRuns& recorded);

// The refusal of `run --suites` before any run (card OWN-5): the read_start_program error of
// the first pending unit that begins at its suite's start step and whose start program of the
// arm's language cannot be read; nullopt when there is none.
std::optional<std::string> start_program_refusal(const std::vector<PendingSuite>& pending,
                                                 const std::filesystem::path& data);

// The first message of step k: for an AZRI arm the reference part of every first message,
// then `checkpoint` (the text of checkpoint_k.md), the fixed suite part and the arm's tool
// line (azri-skel: and the templates paragraph), as parts separated by one empty line.
std::string suite_first_message(Arm arm, const Suite& suite, std::size_t k,
                                std::string_view checkpoint, std::string_view reference);

// The repair message after a round that did not pass: the build output, or at most
// suite_shown_failures failing tests in pytest order (name, core or markers, reason, failure
// text, sanitizer report) and the count of the rest.
std::string suite_repair_message(const SuiteJudgement& judgement);

// The verdict fields of a round judged on step k: the tests as cases (failed in pytest order;
// a build failure collects no test, so total is 0) and suite_counts.
RoundRecord suite_round_fields(const SuiteJudgement& judgement, std::size_t k);

// Runs the steps of `pending` from its first step on (run_unit_steps): the workspace starts
// empty at step 1, with the start program of the arm's language at the start step of a start
// suite (suite_start.hpp), and with the saved program of step first_step - 1 after a resume.
// The program is the directory form; every step saves it, also when it is empty, and nothing
// is reset. Returns the reason the unit stopped early (a checkpoint text, a start program or a
// saved program that cannot be read, or the reasons of run_unit_steps), or nullopt.
std::optional<std::string> run_suite_unit(const PendingSuite& pending, const RunSettings& settings,
                                          const std::filesystem::path& data, const StepSink& sink);

}  // namespace azri::ai
