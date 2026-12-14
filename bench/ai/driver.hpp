#pragma once

// The `run` driver of the AI benchmark (Docs/plans/2026-12-07-azri-p3.md, card
// P3-02; protocol: Docs/measurements/2026-12-07-p3.md, section Protocol): the
// arms (four by default, plus the opt-in azri-skel), the Claude argv, the first
// and repair messages, the seeded schedule with resume, one run of up to 4
// rounds, and its run record.

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <ostream>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "cases.hpp"
#include "lang.hpp"
#include "program.hpp"
#include "stream.hpp"
#include "tasks.hpp"

namespace azri::ai {

// The last three arms are retired (retired_arms): the arms of inferred-1 and regular-1
// (Docs/measurements/2026-12-07-p3.md), kept only so that the report reads their historical
// records. Nothing schedules or runs them. New arms go before them; a retired arm goes last.
enum class Arm {
    python,
    cpp,
    azri_text,
    azri_mcp,
    azri_skel,
    azri_compact,
    c,
    azri_inferred,
    azri_named_all,
    azri_optional_names
};

// The one list of retired arms: parse_arm reads them, parse_run_arm and `--arms` refuse them,
// and every one is an AZRI arm. The next retired arm is one more entry here and in the enum.
inline constexpr std::array<Arm, 3> retired_arms{Arm::azri_inferred, Arm::azri_named_all,
                                                 Arm::azri_optional_names};

// The default arm list of `run`: the four arms of the first measurement. azri-skel,
// azri-compact and c are opt-in (`--arms <arm>`), so they are not here.
inline constexpr std::array<Arm, 4> all_arms{Arm::python, Arm::cpp, Arm::azri_text, Arm::azri_mcp};
// Every arm that `--arms` accepts.
inline constexpr std::array<Arm, 7> known_arms{Arm::python,   Arm::cpp,      Arm::azri_text,
                                               Arm::azri_mcp, Arm::azri_skel, Arm::azri_compact,
                                               Arm::c};
inline constexpr std::array<std::string_view, 2> default_models{"claude-opus-5-5",
                                                                "claude-sonnet-5-5"};
inline constexpr std::size_t max_rounds = 4;
inline constexpr std::chrono::seconds round_limit{900};
inline constexpr std::chrono::seconds exit_limit{30};
// claude's --max-turns of a task run and a chain step (a suite step: suite_max_turns).
inline constexpr std::size_t default_max_turns = 40;

// python | cpp | azri-text | azri-mcp | azri-skel | azri-compact | c (| azri-inferred, retired)
// (bench/ai/arm.cpp)
std::string_view arm_name(Arm arm);
// Over known_arms and the retired azri-inferred: the arm named by a record of a past run.
std::optional<Arm> parse_arm(std::string_view name);
// Over known_arms only: what `run --arms` accepts. A retired arm is an unknown name.
std::optional<Arm> parse_run_arm(std::string_view name);
Lang arm_lang(Arm arm);
// Why `run` refuses `arms` without `--suites`: the c arm (Lang::c) runs suites only, since
// tasks and chains have no C programs. nullopt when `suites` is set or no arm is c.
std::optional<std::string> suite_only_arm_error(const std::vector<Arm>& arms, bool suites);
// Loads an AZRI reference: azri-text, azri-mcp, azri-skel, azri-compact.
bool is_azri_arm(Arm arm);
bool is_mcp_arm(Arm arm);  // runs through `azri mcp`: azri-mcp, azri-skel
// The variables set in the child processes of `arm` only: the model, the azri tools it calls
// and the grading of its programs. No arm sets one today (the retired azri-inferred was the
// only one); the hook stays for the next variant arm. The environment of the bench itself is
// never changed.
Environment arm_environment(Arm arm);
// `base` with the variables of `arm` (arm_environment) added to every build and case process:
// the toolchain that grades the programs of `arm`.
Toolchain graded_toolchain(const Toolchain& base, Arm arm);

// <claude> -p --input-format stream-json --output-format stream-json --verbose
//   --model <m> --restricted --strict-mcp-config --permission-prompts none
//   --no-session-persistence --max-turns <max_turns> --tools <T> --allowedTools <A>
//   [--mcp-config <J>]   (azri-mcp and azri-skel; J names `azri` as the server command;
//                         azri-skel's A is azri-mcp's plus mcp__azri__skeleton)
// <max_turns> is 40 for tasks and chains and 200 for a suite step (RunSettings::max_turns).
// `run_script` (a suite step, RunSettings::run_script): A allows `Bash(bash run.sh:*)` in place
// of `Bash(bash test.sh)`, so text arms get `Read,Edit,Write,Bash(bash run.sh:*)` and the mcp
// arms keep their azri tools; without it the argv is what it always was.
std::vector<std::string> claude_argv(const std::filesystem::path& claude, std::string_view model,
                                     Arm arm, const std::filesystem::path& azri,
                                     std::size_t max_turns = default_max_turns,
                                     bool run_script = false);

// The first message: the parts of the plan in order, each ending in LF and
// separated by one empty line. `description` is used for a brownfield task and
// `reference` (the text of the reference the arm loads: Docs/reference/azri-compact.md
// unless `run --reference` names another) for the AZRI arms. `files`, when not null
// and not empty, are the files of a directory-form program (brownfield): part 2 names
// them and main.<ext> as the entry instead of the one file.
std::string first_message(Arm arm, const Task& task, std::string_view description,
                          std::string_view reference,
                          const std::vector<std::string>* files = nullptr);

// The hidden-case verdict on the workspace program after one round.
struct Evaluation {
    bool build_ok = false;
    std::string build_output;
    std::vector<CaseResult> results;  // one per hidden case, in order; empty when not built
    std::size_t passed = 0;
    // Over every file evaluated (read_session_program); none without a program file.
    std::optional<std::size_t> program_lines{};
};
bool all_passed(const Evaluation& evaluation);

// Builds a copy of the workspace program in `eval_dir` (never inside the workspace, so
// the model never sees a hidden input) and runs the hidden cases. The program is
// read_session_program of `form` (program.hpp): main.<ext> alone in the one-file form,
// every program file in the directory form, so a run grades exactly what a chain step
// saves and carries. It needs main.<ext>: without it (or with a file that cannot be
// read) the build fails with "no main.<ext> in the workspace". A harness failure (not
// the program's) is set in `harness_error` instead.
Evaluation evaluate(Lang lang, ProgramForm form, const std::filesystem::path& workspace,
                    const std::filesystem::path& eval_dir, const std::vector<Case>& hidden,
                    const Toolchain& tools, std::string& harness_error);

// The repair message after a round that did not pass: the build output, or at
// most 3 failing cases (in hidden order) and the count of the rest.
std::string repair_message(const Evaluation& evaluation, const std::vector<Case>& hidden);

// One stdin line: {"type":"user","message":{"role":"user","content":<text>}} and LF.
std::string user_line(std::string_view text);

// One scheduled run; `order` is its 1-based position in the shuffled schedule.
struct Planned {
    std::string model;
    Arm arm = Arm::python;
    std::string task;
    std::string key;  // <model>/<arm>/<task>
    std::size_t order = 0;
};

// models x arms x tasks (duplicates dropped), sorted by (model, arm name, task),
// then shuffled by Fisher-Yates over std::mt19937_64(seed): for i from n-1 down
// to 1, j = rng() % (i+1), swap. Independent of the order of the inputs.
std::vector<Planned> schedule(const std::vector<std::string>& models, const std::vector<Arm>& arms,
                              const std::vector<std::string>& tasks, std::uint64_t seed);

// A recorded chain step: what resume needs of it. `green` is status `ok` and
// `green` true, the same test that decides carry and reset.
struct RecordedStep {
    std::size_t step = 0;  // 1-based
    bool green = false;
    bool after_reset = false;
};

// The keys a runs.jsonl text already records (parse_records of report.hpp). A
// last line without a final LF is torn: ignored, and `keep_bytes` (the bytes up
// to the last LF) is what stays before the next append.
struct RecordedRuns {
    std::set<std::string, std::less<>> keys;
    std::vector<std::string> errors;  // `line <n>: <reason>` of every unusable line
    std::optional<std::size_t> torn_line;
    std::size_t keep_bytes = 0;
    // The chain steps recorded, by unit `<model>/<arm>/<chain>`, in step order.
    std::map<std::string, std::vector<RecordedStep>, std::less<>> chain_steps;
};
RecordedRuns read_recorded(std::string_view text);

// The planned runs whose key is not recorded, in schedule order.
std::vector<Planned> pending_runs(const std::vector<Planned>& planned, const RecordedRuns& recorded);

// How one round of a conversation ended.
enum class RoundEnd { result, exited, timed_out };

struct RoundRead {
    RoundEnd end = RoundEnd::exited;
    Usage usage;          // zero unless the round ended with its result
    RoundCounts counts;   // self-tests and denials seen in this round
    std::string failure;  // end `exited`: why the run stops (the run's `error`)
    double seconds = 0;   // the round's own time: no export, kill or evaluation
};

// The model CLI of one run, claude or opencode: the rounds see only this. The
// stdout lines it reads go to the run's transcript and its AZ-codes to the run's
// diagnostics.
class Conversation {
public:
    virtual ~Conversation() = default;
    // Delivers `message` as round `number` (1-based) and reads until the round
    // ends or `deadline` passes; a timed-out round has killed the process tree.
    virtual RoundRead round(std::size_t number, std::string_view message,
                            std::chrono::steady_clock::time_point deadline) = 0;
    // After the last round: ends the CLI and takes the lines it still wrote.
    virtual void finish() = 0;
    // The last `max_bytes` of the CLI's stderr.
    virtual std::string stderr_tail(std::size_t max_bytes) const = 0;
};

// The counts of one judgement of a suite step (count_suite of suites.hpp) and of a round of
// `run --suites` (RoundRecord::suite_counts).
struct SuiteCounts {
    std::size_t passed = 0, total = 0;
    std::size_t core_passed = 0, core_total = 0;
    std::size_t carried_passed = 0, carried_total = 0;
    std::size_t skipped = 0;    // pytest skipped them; they count as passed
    std::size_t sanitizer = 0;  // failed by a sanitizer report
};

struct RoundRecord {
    std::size_t round = 0;
    Usage usage;  // zero when the round ended without a result event
    double seconds = 0;
    bool build_ok = false;
    std::size_t passed = 0;
    std::size_t total = 0;
    std::vector<std::string> failed;  // every hidden case name when the build failed
    std::int64_t self_tests = 0;      // tool_use blocks that ran the visible tests
    std::int64_t denials = 0;         // permission_denied system events
    // With sanitizers: the hidden cases that failed by a sanitizer report (reason
    // `sanitizer: ...`, sanitize.hpp), in hidden order; written only for a sanitized run.
    std::vector<std::string> sanitizer_failed{};
    // A round of a suite step only (`run --suites`): written as `suite_counts` after `denials`.
    std::optional<SuiteCounts> suite_counts{};
};

// The fields a chain step adds to its record (Docs/measurements/2026-12-07-p3.md,
// section Protocol, "Chains"): the chain id, the 1-based step, whether an earlier
// step of the unit ended without green, and the names (in hidden order) of the
// failing hidden cases of the last round that are cases of carried_k.
struct ChainFields {
    std::string chain;
    std::size_t step = 0;
    bool after_reset = false;
    std::vector<std::string> carried_failed;
};

struct RunRecord {
    std::string key, label, task, kind, category;
    std::optional<std::string> project;
    Arm arm = Arm::python;
    std::string model;
    std::uint64_t seed = 0;
    std::size_t order = 0;
    std::string started;  // UTC ISO 8601, seconds, Z
    std::string status = "ok";  // ok | timeout | error
    std::string error;
    std::optional<std::size_t> reference_bytes;  // AZRI arms only
    std::vector<RoundRecord> rounds;
    DiagnosticCounts diagnostics;
    double seconds = 0;
    std::optional<ChainFields> chain;  // a chain step only; written after `diagnostics`
    // The lines over every file the last round evaluated (`program_lines`, the last
    // field record_json writes; absent when no round found a program file): main.<ext> in
    // the one-file form, every program file in the directory form (Evaluation::program_lines).
    std::optional<std::size_t> program_lines{};
    // The run's `--sanitize` list (sanitize_list_text); empty without sanitizers. Not empty:
    // sanitized_record_json writes `sanitize` after every other field.
    std::string sanitize{};
};

// The derived fields of a run record.
struct RunTotals {
    bool first_pass = false;      // round 1 built and passed every hidden case
    bool first_build_ok = false;  // round 1 built
    bool green = false;           // some round passed every hidden case
    std::size_t repair_rounds = max_rounds;  // green round - 1, or 4 when never green
    std::int64_t tokens_input = 0;  // sum of input + cache_creation + cache_read
    std::int64_t tokens_output = 0;
    std::int64_t tokens_total = 0;
};
RunTotals run_totals(const RunRecord& record);

// The compact one-line JSON of a record (no LF), fields in the plan's order. It never
// writes the sanitizer fields; `run` writes sanitized_record_json (sanitize.hpp).
std::string record_json(const RunRecord& record);

// The progress line `run` prints for a finished record:
// `<order> <key> <status> first_pass=<b> green=<b> rounds=<r> tokens=<n> <seconds>s` and LF.
std::string progress_line(const RunRecord& record);

struct RunSettings {
    std::filesystem::path claude;  // an executable path, never a shell shim
    // Not empty: drive opencode (bench/ai/opencode.hpp) instead of claude.
    std::filesystem::path opencode;
    std::filesystem::path bench;   // absolute azri_ai_bench, for test.sh
    Toolchain tools;
    std::filesystem::path work;         // workspaces: <work>/<key with / -> _>/
    std::filesystem::path transcripts;  // <transcripts>/<key with / -> _>.jsonl
    std::string label;
    std::uint64_t seed = 1;
    // The reference of azri-text, azri-mcp and azri-skel: `run --reference <file>`, by default
    // Docs/reference/azri-compact.md (the default of the AZRI arms since compact-1).
    std::string reference;
    // Docs/reference/azri-compact.md: the reference of azri-compact, whatever `reference` is.
    std::string compact_reference;
    bool keep = false;      // keep the workspace after the run
    std::chrono::milliseconds round_timeout = round_limit;
    // claude's --max-turns: 40, and suite_max_turns for a step of `run --suites` (suite_run.hpp).
    std::size_t max_turns = default_max_turns;
    // A step of `run --suites` (suite_settings of suite_run.hpp): its workspace has run.sh and
    // claude may run it (claude_argv). Tasks and chains leave it false.
    bool run_script = false;
};

// The reference an AZRI arm reads: azri-compact its own (compact_reference), every other
// AZRI arm `reference`. The text first_message and the record's reference_bytes use.
const std::string& reference_text(Arm arm, const RunSettings& settings);

// One run: workspace, claude, up to 4 rounds judged on the hidden cases, then
// the record. Never throws for a run-level failure; that is status `error`.
// `unit_workspace` is the workspace of a chain unit (bench/ai/chain_run.hpp), one
// for all its steps: the run keeps its program, writes visible.json and test.sh
// into it, and leaves it in place. Without it the run makes and removes its own.
RunRecord run_one(const Corpus& corpus, const Task& task, const Planned& planned,
                  const RunSettings& settings, const std::filesystem::path* unit_workspace = nullptr);

// What a round is judged on. run_one judges the hidden cases of its task (evaluate,
// repair_message); a step of `run --suites` judges its suite's tests (suite_run.hpp).
struct JudgedRound {
    Evaluation evaluation;  // all_passed ends the run; program_lines goes to the record
    // The verdict fields of the round (build_ok, passed, total, failed, sanitizer_failed,
    // suite_counts); the run sets round, usage, seconds, self_tests and denials.
    RoundRecord round;
    std::string repair;  // the next round's message when the round did not pass
};
// Judges the workspace program after a round, using `eval_dir` (outside the workspace) as
// scratch; a failure that is not the program's goes to `harness_error` and ends the run.
using RoundJudge = std::function<JudgedRound(const std::filesystem::path& workspace,
                                             const std::filesystem::path& eval_dir,
                                             std::string& harness_error)>;

// One run in the existing `workspace` of a unit, judged by `judge`, starting with `message`:
// run_one without its workspace files (no base program, visible.json or test.sh) and
// without hidden cases. `workspace_files` (a suite step: run.sh) are written into the
// workspace before the conversation; one that cannot be written is the run's `error`. The
// workspace stays in place; the evaluation directory is removed.
RunRecord run_judged(const Task& task, const Planned& planned, const RunSettings& settings,
                     const std::filesystem::path& workspace, const std::string& message,
                     const RoundJudge& judge, const ProgramFiles& workspace_files = {});

// <key with every / replaced by _>: the name of a workspace, a transcript or a saved program.
std::string key_dir(std::string_view key);

}  // namespace azri::ai
