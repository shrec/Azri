#pragma once

// External pytest-judged suites of the AI benchmark (bench/ai/README.md, section "Suites";
// card SCB-1). A suite is bench/ai/suites/<id>/suite.json naming one pinned problem of an
// external multi-step benchmark (SlopCodeBench) whose tests are pytest files that call the
// program through `--entrypoint "<cmd>"`. The judge runs those files unchanged: step k runs
// tests/test_checkpoint_1..k.py, so the tests of every earlier step are the regression
// ("carried") tests of step k, as the published method does.
//
// suite.json has one of two forms, and either may hold "stdin":
// - fetched: exactly {"id", "source", "commit", "problem", "command", "steps"}; source is an
//   https URL, commit 40 lowercase hex digits, problem a plain name;
// - local (card OWN-1): exactly {"id", "local", "command", "steps"}; local is a directory of
//   the source tree, given relative to it as plain names joined by `/`, that must exist. It
//   may also hold "start" (card OWN-5, suite_start.hpp): the suite then begins at step s from
//   a given program per language, and judge_suite refuses a step before s by name.
// In both, id is the name of its directory, command a plain name (plain_file_name of
// cases.hpp), steps an integer 1..max_suite_steps, and stdin a boolean (default false; true:
// the program reads standard input, and the first message of a step says how to feed it
// through run.sh). Every refusal is "<path>: <reason>".
//
// The data of a fetched suite is <data>/<commit>/<problem>/ (bench/ai/fetch_suite.py fetches
// it). It is fetched when tests/conftest.py exists and, for every k in 1..steps,
// checkpoint_k.md, tests/test_checkpoint_k.py and solutions/checkpoint_k/<command>.py exist.
// A local suite is judged from <source tree>/<local> and never fetched; judge_suite refuses a
// step of it whose tests (or, for the reference, solution) are not there yet, by name.
//
// The probe (card OWN-3; bench/ai/README.md, section "Probe"): with JudgeRequest::probe n the
// judge runs <problem>/probe/test_probe.py instead of the tests, with --probe-seeds n: n
// seeded random scripts on which the program must match the reference of the step. It never
// runs during `run`. A suite without probe/ and a step without its reference are refused.

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "driver.hpp"
#include "lang.hpp"
#include "process.hpp"

namespace azri::ai {

inline constexpr std::size_t max_suite_steps = 16;
// The wall limit of the one pytest process that judges a step (suites.cpp has the measurement).
inline constexpr std::chrono::seconds judge_limit{3600};
// The most bytes of a test's longrepr and of its sanitizer text (the plugin cuts them too).
inline constexpr std::size_t judge_text_limit = 2000;
// The most bytes of pytest's output a harness error carries.
inline constexpr std::size_t judge_tail_limit = 4000;
// The most directory entries the copy of a program may have.
inline constexpr std::size_t max_program_entries = 10000;
// The probe's test file in <problem>/probe; its node ids are `test_probe.py::test_probe[<seed>]`.
inline constexpr std::string_view probe_test_file = "test_probe.py";

// suite.json's optional "start" of a local suite (suite_start.hpp, card OWN-5).
struct SuiteStart {
    std::size_t step = 0;  // s, 2..steps: the first step that runs and is judged
    std::string dir;       // relative to the problem directory; holds <python|cpp|azri>/
};

struct Suite {
    std::filesystem::path dir;  // the directory holding suite.json
    std::string id, source, commit, problem, command;  // source, commit, problem: fetched form
    std::size_t steps = 0;
    bool reads_stdin = false;  // suite.json's optional "stdin": the program reads standard input
    std::string local;  // the local form's directory, relative to the source tree; empty: fetched
    std::optional<SuiteStart> start;  // absent: the suite starts at step 1 with no program
};

// The UTF-8 text of `path` with `/` separators on every platform.
std::string slash_path(const std::filesystem::path& path);

// Reads and checks <dir>/suite.json; nullopt with "<path>: <reason>" in `error` on a refusal.
std::optional<Suite> load_suite(const std::filesystem::path& dir, std::string& error);

// <data>/<commit>/<problem>; for a local suite <source tree>/<local>, and `data` is not used.
std::filesystem::path suite_problem_dir(const Suite& suite, const std::filesystem::path& data);

// The first file of the fetched-data rule (above) that is not a regular file; nullopt when the
// suite is fetched, and always for a local suite (it is never fetched).
std::optional<std::filesystem::path> missing_suite_file(const Suite& suite,
                                                        const std::filesystem::path& data);

// "<id>: not fetched: run python bench/ai/fetch_suite.py <suite dir> <data>"
std::string not_fetched_message(const Suite& suite, const std::filesystem::path& data);

// `text` in single quotes for POSIX shlex.split (the conftest's entrypoint_argv), each `'`
// written as '"'"'.
std::string shell_quote(std::string_view text);
// Every element of `argv` quoted by shell_quote, joined by one space: the --entrypoint value.
std::string entrypoint_text(const std::vector<std::string>& argv);

// bench/ai/pytest of the source tree: the directory of the plugin azri_judge.py.
std::filesystem::path default_judge_plugin_dir();

// One judgement of a program on step `step` of `suite`.
struct JudgeRequest {
    Suite suite;
    std::size_t step = 1;
    // The suite's own solution of the step (solutions/checkpoint_<step>, python, entry
    // <command>.py) instead of `program`; `lang` is then python.
    bool reference = false;
    Lang lang = Lang::python;
    std::filesystem::path program;  // the program directory, copied whole
    std::filesystem::path data;     // the parent of <commit>/
    // Removed and created again by judge_suite; nothing is written outside it. The caller
    // removes it afterwards.
    std::filesystem::path eval_dir;
    Toolchain tools;
    std::filesystem::path plugin_dir = default_judge_plugin_dir();
    // The probe: n > 0 runs probe/test_probe.py with --probe-seeds n instead of the tests
    // (every case counts as a test of the step); 0, the default, judges as before.
    std::size_t probe = 0;
};

// The per-test record next to Evaluation::results (same index, pytest order).
struct SuiteTest {
    std::size_t checkpoint = 0;        // j of test_checkpoint_<j>.py; carried when j < step
    std::vector<std::string> markers;  // sorted; empty: a core test
    std::string outcome;               // pytest's: passed | failed | skipped
    std::string longrepr;              // failure (or skip) text, at most judge_text_limit bytes
};
bool is_core(const SuiteTest& test);

// Why a judgement has no verdict: `refused` (a step outside the suite or a program that cannot
// be copied), `not_fetched` (missing_suite_file), `harness` (no python, pytest not importable,
// a collection error, no or a malformed results file, a timeout). None of them is the program's.
enum class JudgeFailure { none, refused, not_fetched, harness };

struct SuiteJudgement {
    JudgeFailure failure = JudgeFailure::none;
    std::string error;  // the reason of a failure; a harness error adds the output tail
    // build_ok false: the build failed and pytest did not run. Otherwise one CaseResult per
    // test, named by its node id `test_checkpoint_<j>.py::<test>`. It passes when pytest passed
    // or skipped it (reason "skipped") and no sanitizer report appeared while it ran. Else its
    // reason is `sanitizer: <SUMMARY line>` (the text after `ERROR: ` when the cut report lost
    // the SUMMARY line) with the report in CaseResult::sanitizer, or `failed: <the first
    // longrepr line starting with "E ", without the E and trimmed>` (`failed` without one).
    Evaluation evaluation;
    std::vector<SuiteTest> tests;  // parallel to evaluation.results
};

// cpp or c with Toolchain::sanitizers and not the reference: the judgement reads sanitizer
// reports.
bool judge_sanitized(const JudgeRequest& request);

// The program's argv inside <eval>/program, every path absolute with `/`:
//   python [tools.python, <eval>/program/main.py]   (the reference: <command>.py)
//   cpp, c [<eval>/program/main.exe]
//   azri   [tools.azri, run, <eval>/program/main.azr]
std::vector<std::string> judge_entry_argv(const JudgeRequest& request);

// [tools.python, -m, pytest, <tests/test_checkpoint_1.py> ... <_k.py>, --entrypoint,
//  entrypoint_text(judge_entry_argv), --checkpoint, checkpoint_<k>, -p, no:cacheprovider,
//  -p, azri_judge, --basetemp, <eval>/pytest-tmp, -q], run with cwd <eval>. With probe n the
//  test files are <probe/test_probe.py> alone and `--probe-seeds, n` follows checkpoint_<k>.
std::vector<std::string> judge_pytest_argv(const JudgeRequest& request);

// tools.environment plus PYTHONPATH=<plugin_dir>, PYTHONDONTWRITEBYTECODE=1 and
// AZRI_JUDGE_OUT=<eval>/results.jsonl; when judge_sanitized also
// AZRI_JUDGE_SANITIZER_DIR=<eval>/sanitizer and ASAN_OPTIONS and UBSAN_OPTIONS
// log_path='<eval>/sanitizer/report' (quoted: unquoted, the drive colon of a Windows path
// is an option separator).
Environment judge_environment(const JudgeRequest& request);

// Fills `judgement` from the text of results.jsonl (one line per test, written by the plugin
// bench/ai/pytest/azri_judge.py); the reason when a line is malformed or there is no test.
std::optional<std::string> read_judge_results(std::string_view text, const JudgeRequest& request,
                                              SuiteJudgement& judgement);

// Copies the program into a fresh <eval>/program (recursively, without __pycache__ and
// symbolic links), builds it there with build(), runs pytest (judge_pytest_argv) and reads
// results.jsonl. Pytest exit 0 or 1 with a well-formed results file is a verdict; anything
// else is a harness error. Nothing is written into the data directory.
SuiteJudgement judge_suite(const JudgeRequest& request);

// The names of the failing tests of earlier steps (checkpoint < step), in pytest order.
std::vector<std::string> carried_failed(const SuiteJudgement& judgement, std::size_t step);

// SuiteCounts is in driver.hpp: a round of `run --suites` records it (RoundRecord).
SuiteCounts count_suite(const SuiteJudgement& judgement, std::size_t step);

// `core`, or the markers of the test joined by `,`: the label `judge` prints and the repair
// message of `run --suites` shows.
std::string marker_label(const SuiteTest& test);

// The class of one probe case (bench/ai/README.md, section "Probe").
enum class ProbeClass { ok, mismatch, crash, sanitizer, panic, exception, timeout };

// A case with a sanitizer report is `sanitizer` whatever its message, and a passed (or
// skipped) case `ok`. A failed case has the class of the word its message starts with:
// MISMATCH, CRASH, PANIC, EXCEPTION or TIMEOUT, read from the reason after `failed: ` and at
// most one `<Name>: ` prefix (pytest writes `Failed: `). nullopt when the word is none of
// them: such a failure is not the program's (the reference failed, a fixture broke).
std::optional<ProbeClass> probe_class(const CaseResult& result);

struct ProbeCounts {
    std::size_t cases = 0, ok = 0, mismatch = 0, crash = 0, sanitizer = 0, panic = 0,
                exception = 0, timeout = 0;
};

// The counts of a probe judgement, one case per result; nullopt with `<name>: <reason>` of the
// first case that has no class in `unclassified`.
std::optional<ProbeCounts> count_probe(const SuiteJudgement& judgement, std::string& unclassified);

// `<id> step <k> <label> probe: cases <n>, ok <a>, mismatch <b>, crash <c>, sanitizer <d>,
// panic <e>, exception <f>, timeout <g>`, without a newline.
std::string probe_summary(std::string_view id, std::size_t step, std::string_view label,
                          const ProbeCounts& counts);

// `azri_ai_bench judge` (bench/ai/judge_command.cpp).
struct JudgeOptions {
    std::filesystem::path suite;  // the suite directory
    std::size_t step = 1;
    bool reference = false;
    Lang lang = Lang::python;
    std::filesystem::path program;
    std::filesystem::path data;     // default <source>/out/suites
    std::filesystem::path scratch;  // default <source>/.scratch/ai-bench-judge
    Toolchain tools;
    std::size_t probe = 0;  // --probe <n>: the number of probe seeds; 0 without --probe
};

// Judges in <scratch>/<id>-step-<k>-<lang|reference>, removed afterwards (and <scratch> when
// it is then empty). Prints `FAIL <name> [core|<markers joined by ,>] <reason>` per failing
// test in pytest order, then `<id> step <k> <lang|reference>: passed <p>/<t>, core <p>/<t>,
// carried <p>/<t>, skipped <n>, sanitizer <n>`; returns 0 when every test passed and 1
// otherwise. A failed build prints `build failed`, the build output and `<id> step <k>
// <label>: build failed` and returns 1. A load, refusal, not-fetched or harness error goes
// to `err` and returns 2. With --probe the FAIL lines are followed by probe_summary instead,
// and it returns 0 when every case is ok; a case without a class is a harness error.
int judge_command(const JudgeOptions& options, std::ostream& out, std::ostream& err);

// The command line of `judge` (everything after the word judge); a usage error prints the
// reason and the judge usage to `err` and returns 2.
int judge_main(std::span<const std::string_view> args, std::ostream& out, std::ostream& err);

}  // namespace azri::ai
