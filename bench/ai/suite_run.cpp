// `run --suites`: suite units, their messages, their round judge and resume (suite_run.hpp).

#include "suite_run.hpp"

#include <algorithm>
#include <system_error>
#include <utility>

#include "commands.hpp"
#include "files.hpp"
#include "messages.hpp"
#include "process.hpp"
#include "program.hpp"
#include "sanitize.hpp"
#include "suite_start.hpp"
#include "tasks.hpp"

namespace azri::ai {

namespace fs = std::filesystem;

namespace {

using message_parts::append_block;
using message_parts::join_parts;

// How the fixed suite part says the program is run.
std::string_view run_text(Lang lang) {
    switch (lang) {
    case Lang::python:
        return "python main.py";
    case Lang::cpp:
        return "./main.exe, built from every .cpp file here with the benchmark's C++ flags";
    case Lang::c:
        return "./main.exe, built from every .c file here as C11 with the benchmark's C flags";
    case Lang::azri:
        break;
    }
    return "azri run main.azr";
}

// The fixed suite part of the first message of step k: one line, with the stdin sentence only
// when the suite's program reads standard input (Suite::reads_stdin). It states the exact shell
// rule of the session (HARN-1): a denied command made models stop building at all.
std::string suite_part(Lang lang, const Suite& suite, std::size_t k) {
    std::string part =
        "This is part " + std::to_string(k) + " of " + std::to_string(suite.steps) +
        " of one program. The spec calls the program `" + suite.command +
        "`: your program is " + std::string(source_name(lang)) +
        " in the current directory, run as " + std::string(run_text(lang)) +
        ". Keep every file of the program directly in this directory (no subdirectories). "
        "Earlier parts are already in this directory. Keep them working: the tests of every "
        "earlier part are run again. Hidden tests judge the program; there are none to run "
        "here. Run the program only with `bash run.sh <args>` as a whole command on its own: it "
        "builds the program first and prints the build errors when the build fails. A command "
        "that joins commands (`;`, `&&`, `|`), changes directory, uses a variable or `$?`, or "
        "starts another program (the compiler, an interpreter, sed) is denied, and a denial "
        "never takes `bash run.sh` away: build and run the program with it after each change "
        "and before you finish. Create input files with a file tool, not the shell.";
    if (suite.reads_stdin) {
        part += " The program reads standard input: feed it with `bash run.sh <args> < <file>`.";
    }
    return part + "\n";
}

// One failing test of the repair message.
std::string failure_block(const CaseResult& result, const SuiteTest& test) {
    std::string block = "- " + result.name + " [" + marker_label(test) + "]: " + result.reason + "\n";
    if (!test.longrepr.empty()) {
        block += "  failure:\n";
        append_block(block, cut(test.longrepr, suite_failure_text_limit));
    }
    if (!result.sanitizer.empty()) {
        block += "  sanitizer report:\n";
        append_block(block, cut(result.sanitizer, suite_failure_text_limit));
    }
    return block;
}

// The record fields of step k that a task run takes from its task.json.
Task suite_task(const Suite& suite, std::size_t k) {
    Task task;
    task.id = suite.id + "-" + std::to_string(k);
    task.kind = k == 1 ? "greenfield" : "brownfield";  // step 1 starts without a program
    task.category = std::string(suite_category);
    return task;
}

// What the judge of one step needs besides the workspace.
struct StepJudge {
    const Suite* suite = nullptr;
    std::size_t step = 1;
    Lang lang = Lang::python;
    fs::path data;
    Toolchain tools;
};

// Judges the workspace program of a step: its session program in the directory form (what
// the step saves and the next step starts from) is copied to <eval>/src and judged by
// judge_suite in <eval>/judge; <eval> is removed afterwards. `carried` gets the carried
// failures of a judgement that has no harness error, that is of a round that is recorded.
JudgedRound judge_step_round(const StepJudge& judge, const fs::path& workspace,
                             const fs::path& eval_dir, std::string& harness_error,
                             std::vector<std::string>& carried) {
    const std::string entry(source_name(judge.lang));
    const std::optional<ProgramFiles> files =
        read_session_program(workspace, judge.lang, ProgramForm::directory);
    SuiteJudgement judgement;
    std::error_code ignored;
    fs::remove_all(eval_dir, ignored);
    const fs::path source = eval_dir / "src";
    std::error_code error;
    fs::create_directories(source, error);
    if (error) {
        harness_error = "cannot create " + display_path(source) + ": " + error.message();
    } else if (!files || !files->contains(entry)) {
        judgement.evaluation.build_output = "no " + entry + " in the workspace\n";
    } else if (write_program_files(*files, source)) {
        harness_error = "cannot copy the program for the suite's tests";
    } else {
        JudgeRequest request;
        request.suite = *judge.suite;
        request.step = judge.step;
        request.lang = judge.lang;
        request.program = source;
        request.data = judge.data;
        request.eval_dir = eval_dir / "judge";
        request.tools = judge.tools;
        judgement = judge_suite(request);
        if (judgement.failure != JudgeFailure::none) {
            harness_error =
                (judgement.failure == JudgeFailure::harness ? "harness error: " : "") + judgement.error;
        }
    }
    fs::remove_all(eval_dir, ignored);
    JudgedRound judged;
    judged.evaluation = judgement.evaluation;
    if (files && !files->empty()) {
        judged.evaluation.program_lines = program_lines(*files);
    }
    judged.round = suite_round_fields(judgement, judge.step);
    if (harness_error.empty()) {
        carried = carried_failed(judgement, judge.step);
    }
    if (!all_passed(judged.evaluation)) {
        judged.repair = suite_repair_message(judgement);
    }
    return judged;
}

// The workspace program before the first pending step: none at step 1, the start program of
// the arm's language at the start step of a start suite (read_start_program, card OWN-5), else
// the saved program of the step before it, which must exist (a step that left no program saved
// an empty directory); `error` says why not.
std::optional<ProgramFiles> suite_start(const PendingSuite& pending, const RunSettings& settings,
                                        const fs::path& data, std::string& error) {
    if (pending.first_step <= 1) {
        return ProgramFiles{};
    }
    const Suite& suite = *pending.suite;
    if (suite.start && pending.first_step == suite.start->step) {
        return read_start_program(suite, data, arm_lang(pending.unit.arm), error);
    }
    const Planned previous =
        suite_step_planned(pending.unit, *pending.suite, pending.first_step - 1);
    const fs::path saved = saved_program_dir(settings, previous);
    std::error_code code;
    std::optional<ProgramFiles> program;
    if (fs::is_directory(saved, code)) {
        program = read_program_files(saved, arm_lang(pending.unit.arm));
    }
    if (!program) {
        error = "cannot read the saved program " + display_path(saved) + " of " + previous.key;
    }
    return program;
}

}  // namespace

RunSettings suite_settings(const RunSettings& settings) {
    RunSettings limited = settings;
    limited.round_timeout = suite_round_limit;
    limited.max_turns = suite_max_turns;
    limited.run_script = true;
    return limited;
}

Planned suite_step_planned(const Planned& unit, const Suite& suite, std::size_t k) {
    const std::string task = suite.id + "-" + std::to_string(k);
    return Planned{unit.model, unit.arm, task,
                   unit.model + "/" + std::string(arm_name(unit.arm)) + "/" + task, unit.order};
}

std::vector<PendingSuite> pending_suites(const std::vector<Planned>& units,
                                         const std::vector<Suite>& suites,
                                         const RecordedRuns& recorded) {
    std::vector<PendingSuite> pending;
    for (const Planned& unit : units) {
        const auto suite = std::find_if(suites.begin(), suites.end(),
                                        [&unit](const Suite& item) { return item.id == unit.task; });
        if (suite == suites.end()) {
            continue;
        }
        // A start suite (OWN-5) never runs a step before its start: the first pending step is
        // the larger of the start step and the step after the last recorded one.
        const RecordedPrefix prefix =
            recorded_prefix(recorded, unit.key, first_suite_step(*suite));
        if (prefix.steps < suite->steps) {
            pending.push_back(PendingSuite{unit, &*suite, prefix.steps + 1, prefix.after_reset});
        }
    }
    return pending;
}

std::optional<std::string> start_program_refusal(const std::vector<PendingSuite>& pending,
                                                 const fs::path& data) {
    for (const PendingSuite& unit : pending) {
        const Suite& suite = *unit.suite;
        std::string error;
        if (suite.start && unit.first_step == suite.start->step &&
            !read_start_program(suite, data, arm_lang(unit.unit.arm), error)) {
            return error;
        }
    }
    return std::nullopt;
}

std::string suite_first_message(Arm arm, const Suite& suite, std::size_t k,
                                std::string_view checkpoint, std::string_view reference) {
    std::vector<std::string> parts;
    if (is_azri_arm(arm)) {
        parts.push_back(message_parts::reference_part(reference));
    }
    std::string spec;
    append_block(spec, checkpoint);
    parts.push_back(std::move(spec));
    parts.push_back(suite_part(arm_lang(arm), suite, k));
    for (std::string& part : message_parts::tool_parts(arm)) {
        parts.push_back(std::move(part));
    }
    return join_parts(parts);
}

std::string suite_repair_message(const SuiteJudgement& judgement) {
    const Evaluation& evaluation = judgement.evaluation;
    std::vector<std::string> parts{"Hidden tests failed on your program:\n"};
    if (!evaluation.build_ok) {
        parts.push_back(message_parts::build_failure_part(evaluation.build_output));
    } else {
        std::string shown;
        std::size_t failing = 0;
        std::size_t listed = 0;
        for (std::size_t index = 0;
             index < evaluation.results.size() && index < judgement.tests.size(); ++index) {
            if (evaluation.results[index].passed) {
                continue;
            }
            ++failing;
            if (listed < suite_shown_failures) {
                ++listed;
                shown += failure_block(evaluation.results[index], judgement.tests[index]);
            }
        }
        parts.push_back(std::move(shown));
        if (failing > listed) {
            parts.push_back("(" + std::to_string(failing - listed) +
                            " more failing tests not shown)\n");
        }
    }
    // HARN-1: the run.sh rule again, since a model that had a command denied stopped building.
    parts.emplace_back(
        "Build and run it with `bash run.sh <args>` (a command on its own; an earlier denied "
        "command never blocks it) before you finish.\n"
        "Fix the program. The tests of every part so far are run again after this round.\n");
    return join_parts(parts);
}

RoundRecord suite_round_fields(const SuiteJudgement& judgement, std::size_t k) {
    const Evaluation& evaluation = judgement.evaluation;
    RoundRecord round;
    round.build_ok = evaluation.build_ok;
    round.passed = evaluation.passed;
    round.total = evaluation.results.size();
    for (const CaseResult& result : evaluation.results) {
        if (!result.passed) {
            round.failed.push_back(result.name);
        }
    }
    round.sanitizer_failed = sanitizer_failed_names(evaluation.results);
    round.suite_counts = count_suite(judgement, k);
    return round;
}

std::optional<std::string> run_suite_unit(const PendingSuite& pending, const RunSettings& base,
                                          const fs::path& data, const StepSink& sink) {
    const Suite& suite = *pending.suite;
    const RunSettings settings = suite_settings(base);
    std::vector<std::string> checkpoints;  // the text of checkpoint_k.md, verbatim
    for (std::size_t k = 1; k <= suite.steps; ++k) {
        const fs::path path = suite_problem_dir(suite, data) /
                              utf8_path("checkpoint_" + std::to_string(k) + ".md");
        std::optional<std::string> text = read_file(path);
        if (!text) {
            return "cannot read " + display_path(path);
        }
        checkpoints.push_back(std::move(*text));
    }
    std::string error;
    const std::optional<ProgramFiles> start = suite_start(pending, settings, data, error);
    if (!start) {
        return error;
    }
    const Arm arm = pending.unit.arm;
    const StepJudge unit_judge{&suite, 1, arm_lang(arm), data, graded_toolchain(settings.tools, arm)};
    // run.sh (commands.hpp), written before every step, so a step that removed it gets it back.
    const ProgramFiles run_sh{{"run.sh", run_script(settings.bench, arm_lang(arm), settings.tools)}};
    std::vector<std::string> carried;  // the carried failures of the step's last recorded round
    UnitSteps steps;
    steps.id = suite.id;
    steps.count = suite.steps;
    steps.form = ProgramForm::directory;
    steps.keep_empty_saved = true;  // no reset: the next step starts from what this one left
    steps.planned = [&](std::size_t k) { return suite_step_planned(pending.unit, suite, k); };
    steps.run = [&](std::size_t k, const Planned& step, const fs::path& workspace) {
        carried.clear();
        StepJudge step_judge = unit_judge;
        step_judge.step = k;
        const RoundJudge judge = [step_judge, &carried](const fs::path& program_dir,
                                                        const fs::path& eval_dir,
                                                        std::string& harness_error) {
            return judge_step_round(step_judge, program_dir, eval_dir, harness_error, carried);
        };
        return run_judged(suite_task(suite, k), step, settings, workspace,
                          suite_first_message(arm, suite, k, checkpoints[k - 1],
                                              reference_text(arm, settings)),
                          judge, run_sh);
    };
    steps.carried_failed = [&carried](std::size_t, const RunRecord&) { return carried; };
    return run_unit_steps(pending.unit, pending.first_step, pending.after_reset, *start, steps,
                          settings, sink);
}

}  // namespace azri::ai
