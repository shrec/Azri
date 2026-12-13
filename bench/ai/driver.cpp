// The `run` driver of the AI benchmark (driver.hpp).

#include "driver.hpp"

#include <algorithm>
#include <cstdio>
#include <exception>
#include <fstream>
#include <memory>
#include <random>
#include <system_error>
#include <tuple>
#include <utility>

#include "azri/json.hpp"
#include "commands.hpp"
#include "files.hpp"
#include "final_program.hpp"
#include "opencode.hpp"
#include "process.hpp"
#include "report.hpp"
#include "sanitize.hpp"

namespace azri::ai {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace {

constexpr std::size_t stderr_limit = 500;

constexpr std::string_view text_tools = "Read,Edit,Write,Bash";
constexpr std::string_view text_allowed = "Read,Edit,Write,Bash(bash test.sh)";
constexpr std::string_view mcp_tools = "Bash";
constexpr std::string_view mcp_allowed =
    "Bash(bash test.sh),mcp__azri__read,mcp__azri__edit,mcp__azri__transaction,"
    "mcp__azri__check,mcp__azri__test,mcp__azri__run,mcp__azri__explain";
constexpr std::string_view skel_allowed =
    "Bash(bash test.sh),mcp__azri__read,mcp__azri__edit,mcp__azri__transaction,"
    "mcp__azri__check,mcp__azri__test,mcp__azri__run,mcp__azri__explain,mcp__azri__skeleton";
// A suite step's workspace has run.sh and no test.sh: its rule replaces test.sh's in every arm.
constexpr std::string_view test_rule = "Bash(bash test.sh)";
constexpr std::string_view run_rule = "Bash(bash run.sh:*)";

// The texts of the first and repair messages are in messages.cpp.

double seconds_since(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}

// ---- workspace and hidden cases ----

// test.sh is test_script of commands.hpp (bench/ai/test_command.cpp), next to `test`.

// The workspace holds only the base program's files (brownfield), visible.json and
// test.sh. A step of a chain unit (`reuse`) finds the unit's workspace with the
// program of the step before it: only visible.json and test.sh are written again.
// test.sh carries `form`, so `test` judges the program evaluate grades.
std::optional<std::string> prepare_workspace(const Corpus& corpus, const Task& task, Lang lang,
                                             ProgramForm form, const fs::path& workspace,
                                             const RunSettings& settings, bool reuse) {
    std::error_code ignored;
    if (!reuse) {
        fs::remove_all(workspace, ignored);
    }
    std::error_code error;
    fs::create_directories(workspace, error);
    if (error) {
        return "cannot create the workspace " + path_utf8(workspace) + ": " + error.message();
    }
    if (const std::optional<Program> base = reuse ? std::nullopt : base_program(corpus, task, lang)) {
        if (write_program_files(base->files, workspace)) {
            return "cannot write the base file into the workspace";
        }
    }
    const std::optional<std::string> visible = read_corpus_text(task.dir / "visible.json");
    if (!visible || !write_file(workspace / "visible.json", *visible)) {
        return "cannot copy visible.json into the workspace";
    }
    if (!write_file(workspace / "test.sh",
                    test_script(settings.bench, lang, form, settings.tools))) {
        return "cannot write test.sh into the workspace";
    }
    return std::nullopt;
}

// The verdict fields of a round judged on the hidden cases; converse sets the rest.
RoundRecord case_fields(const Evaluation& evaluation, const std::vector<Case>& hidden) {
    RoundRecord record;
    record.build_ok = evaluation.build_ok;
    record.passed = evaluation.passed;
    record.total = hidden.size();
    if (!evaluation.build_ok) {
        for (const Case& item : hidden) {
            record.failed.push_back(item.name);
        }
    }
    for (const CaseResult& result : evaluation.results) {
        if (!result.passed) {
            record.failed.push_back(result.name);
        }
    }
    record.sanitizer_failed = sanitizer_failed_names(evaluation.results);
    return record;
}

bool round_passed(const RoundRecord& round) {
    return round.build_ok && round.passed == round.total;
}

// ---- one conversation ----

// Writes one stdout line of claude to the transcript and counts its AZ-codes.
StreamLine take_line(std::string line, std::ostream& transcript, DiagnosticCounts& diagnostics) {
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }
    transcript << line << '\n';
    transcript.flush();
    StreamLine parsed = read_stream_line(line);
    for (const std::string& text : parsed.tool_texts) {
        count_diagnostics(text, diagnostics);
    }
    return parsed;
}

// Reads stdout lines up to the round's result event, the end of stdout or the deadline.
RoundRead read_round(Child& child, std::ostream& transcript, DiagnosticCounts& diagnostics,
                     Clock::time_point deadline) {
    RoundRead read;
    while (true) {
        const Clock::time_point now = Clock::now();
        if (now >= deadline) {
            read.end = RoundEnd::timed_out;
            return read;
        }
        std::optional<std::string> line =
            child.read_line(std::chrono::ceil<std::chrono::milliseconds>(deadline - now));
        if (!line) {
            if (child.eof()) {
                read.end = RoundEnd::exited;
                return read;
            }
            continue;
        }
        const StreamLine parsed = take_line(std::move(*line), transcript, diagnostics);
        read.counts.self_tests += parsed.self_tests;
        read.counts.denials += parsed.denials;
        if (parsed.result) {
            read.end = RoundEnd::result;
            read.usage = parsed.result->usage;
            return read;
        }
    }
}

struct RunPaths {
    fs::path workspace;
    fs::path eval_dir;
    fs::path transcript;
};

// The run's own workspace, or `unit_workspace` when given; its evaluation directory and its
// transcript.
RunPaths run_paths(const Planned& planned, const RunSettings& settings,
                   const fs::path* unit_workspace) {
    const std::string dir = key_dir(planned.key);
    return RunPaths{unit_workspace != nullptr ? *unit_workspace : settings.work / utf8_path(dir),
                    settings.work / utf8_path(dir + ".eval"),
                    settings.transcripts / utf8_path(dir + ".jsonl")};
}

void fail_run(RunRecord& record, std::string reason) {
    record.status = "error";
    record.error = std::move(reason);
}

// One long-lived claude process; each round is one stream-json user line.
class ClaudeConversation final : public Conversation {
public:
    ClaudeConversation(Child child, std::ostream& transcript, DiagnosticCounts& diagnostics)
        : child_(std::move(child)), transcript_(transcript), diagnostics_(diagnostics) {}

    RoundRead round(std::size_t number, std::string_view message,
                    Clock::time_point deadline) override {
        const Clock::time_point start = Clock::now();
        (void)child_.write(user_line(message));  // a closed stdin shows as an exit below
        RoundRead read = read_round(child_, transcript_, diagnostics_, deadline);
        read.seconds = seconds_since(start);  // before any kill
        if (read.end == RoundEnd::timed_out) {
            child_.kill();
        }
        if (read.end == RoundEnd::exited) {
            read.failure = number == 1 ? std::string("claude exited before its first result")
                                       : "claude exited before the result of round " +
                                             std::to_string(number);
        }
        return read;
    }

    void finish() override {
        child_.close_stdin();
        child_.wait(exit_limit);  // kills the tree when claude has not exited by then
        // The lines claude wrote after the last round.
        while (std::optional<std::string> line = child_.read_line(std::chrono::milliseconds(0))) {
            take_line(std::move(*line), transcript_, diagnostics_);
        }
    }

    std::string stderr_tail(std::size_t max_bytes) const override {
        return child_.stderr_tail(max_bytes);
    }

private:
    Child child_;
    std::ostream& transcript_;
    DiagnosticCounts& diagnostics_;
};

// Makes `workspace` its own empty git repository (HARN-2), so the nearest repository the
// model's tools find is the workspace and not the AZRI repository around it: Claude Code puts
// the git status and recent commit subjects of that repository into the system prompt. An
// existing <workspace>/.git is kept. The repository is the minimal one git recognizes (HEAD,
// objects/, refs/), written without a git executable. It is never a program file
// (program.hpp lists regular files of the language only), so no step program, judge copy or
// program_lines sees it. The reason on failure.
std::optional<std::string> own_repository(const fs::path& workspace) {
    const fs::path git = workspace / ".git";
    std::error_code error;
    if (fs::exists(git, error)) {
        return std::nullopt;
    }
    for (const fs::path& directory :
         {git / "objects", git / "refs" / "heads", git / "refs" / "tags"}) {
        fs::create_directories(directory, error);
        if (error) {
            return "cannot create " + path_utf8(directory) + ": " + error.message();
        }
    }
    if (!write_file(git / "HEAD", "ref: refs/heads/main\n") ||
        !write_file(git / "config",
                    "[core]\n\trepositoryformatversion = 0\n\tbare = false\n")) {
        return "cannot write " + path_utf8(git / "HEAD") + " or config";
    }
    return std::nullopt;
}

// The CLI of the run; nullptr with `reason` when claude does not start. The model's process
// carries the arm's variables, so the azri tools it calls (`azri mcp`, `bash test.sh`) see them.
// Every conversation, of every arm and CLI, opens in a workspace that is its own repository.
std::unique_ptr<Conversation> open_conversation(const RunSettings& settings, const Planned& planned,
                                                const fs::path& workspace, std::ostream& transcript,
                                                DiagnosticCounts& diagnostics,
                                                std::string& reason) {
    if (const std::optional<std::string> failure = own_repository(workspace)) {
        reason = "the workspace is not its own git repository: " + *failure;
        return nullptr;
    }
    if (!settings.opencode.empty()) {
        return opencode_conversation(settings.opencode, planned.model, workspace, transcript,
                                     diagnostics, arm_environment(planned.arm));
    }
    std::optional<Child> child = Child::start(
        claude_argv(settings.claude, planned.model, planned.arm, settings.tools.azri,
                    settings.max_turns, settings.run_script),
        workspace, &reason, arm_environment(planned.arm));
    if (!child) {
        reason = "claude did not start: " + reason;
        return nullptr;
    }
    return std::make_unique<ClaudeConversation>(std::move(*child), transcript, diagnostics);
}

// The judge of a task run and a chain step: the task's hidden cases.
RoundJudge hidden_case_judge(Lang lang, ProgramForm form, const std::vector<Case>& hidden,
                             Toolchain graded) {
    return [lang, form, &hidden, tools = std::move(graded)](
               const fs::path& workspace, const fs::path& eval_dir, std::string& harness_error) {
        JudgedRound judged;
        judged.evaluation = evaluate(lang, form, workspace, eval_dir, hidden, tools, harness_error);
        judged.round = case_fields(judged.evaluation, hidden);
        if (!all_passed(judged.evaluation)) {
            judged.repair = repair_message(judged.evaluation, hidden);
        }
        return judged;
    };
}

// Round 1 starts with `message`; each later round with the repair message of `judge`.
void converse(const Planned& planned, const RunSettings& settings, const RunPaths& paths,
              std::string message, const RoundJudge& judge, RunRecord& record) {
    std::error_code ignored;
    fs::create_directories(paths.transcript.parent_path(), ignored);
    std::ofstream transcript(paths.transcript, std::ios::binary | std::ios::trunc);
    if (!transcript) {
        fail_run(record, "cannot write the transcript " + path_utf8(paths.transcript));
        return;
    }
    std::string reason;
    const std::unique_ptr<Conversation> conversation = open_conversation(
        settings, planned, paths.workspace, transcript, record.diagnostics, reason);
    if (!conversation) {
        fail_run(record, reason);
        return;
    }
    std::optional<std::string> failure;
    for (std::size_t round = 1; round <= max_rounds; ++round) {
        const RoundRead read =
            conversation->round(round, message, Clock::now() + settings.round_timeout);
        if (read.end == RoundEnd::exited && round == 1) {
            failure = read.failure;
            break;
        }
        std::string harness_error;
        JudgedRound judged = judge(paths.workspace, paths.eval_dir, harness_error);
        if (!harness_error.empty()) {
            failure = harness_error;
            break;
        }
        RoundRecord& added = record.rounds.emplace_back(std::move(judged.round));
        added.round = round;
        added.usage = read.usage;
        added.seconds = read.seconds;
        added.self_tests = read.counts.self_tests;
        added.denials = read.counts.denials;
        record.program_lines = judged.evaluation.program_lines;  // the last evaluated program's
        if (read.end == RoundEnd::timed_out) {
            record.status = "timeout";
            break;
        }
        if (read.end == RoundEnd::exited) {
            failure = read.failure;
            break;
        }
        if (all_passed(judged.evaluation) || round == max_rounds) {
            break;
        }
        message = std::move(judged.repair);
    }
    conversation->finish();
    if (failure) {
        const std::string tail = conversation->stderr_tail(stderr_limit);
        fail_run(record, tail.empty() ? *failure : *failure + "; stderr: " + tail);
    }
}

std::string description_of(const Corpus& corpus, const Task& task) {
    for (const Project& project : corpus.projects) {
        if (task.project && project.name == *task.project) {
            return project.description;
        }
    }
    return {};
}

std::string utc_now() {
    using namespace std::chrono;
    const sys_seconds now = floor<seconds>(system_clock::now());
    const sys_days day = floor<days>(now);
    const year_month_day date{day};
    const hh_mm_ss<seconds> time{now - day};
    std::array<char, 96> buffer{};
    const int length = std::snprintf(
        buffer.data(), buffer.size(), "%04d-%02u-%02uT%02d:%02d:%02dZ", static_cast<int>(date.year()),
        static_cast<unsigned>(date.month()), static_cast<unsigned>(date.day()),
        static_cast<int>(time.hours().count()), static_cast<int>(time.minutes().count()),
        static_cast<int>(time.seconds().count()));
    return std::string(buffer.data(), length > 0 ? static_cast<std::size_t>(length) : 0U);
}

RunRecord new_record(const Task& task, const Planned& planned, const RunSettings& settings) {
    RunRecord record;
    record.key = planned.key;
    record.label = settings.label;
    record.task = task.id;
    record.kind = task.kind;
    record.category = task.category;
    record.project = task.project;
    record.arm = planned.arm;
    record.model = planned.model;
    record.seed = settings.seed;
    record.order = planned.order;
    record.started = utc_now();
    if (is_azri_arm(planned.arm)) {
        record.reference_bytes = reference_text(planned.arm, settings).size();
    }
    record.sanitize = sanitize_list_text(settings.tools.sanitizers);  // "" without --sanitize
    return record;
}

}  // namespace

Evaluation evaluate(Lang lang, ProgramForm form, const fs::path& workspace,
                    const fs::path& eval_dir, const std::vector<Case>& hidden,
                    const Toolchain& tools, std::string& harness_error) {
    Evaluation result;
    std::error_code ignored;
    fs::remove_all(eval_dir, ignored);
    std::error_code error;
    fs::create_directories(eval_dir, error);
    const std::string name(source_name(lang));
    // Exactly what a chain step saves and carries: one file in the one-file form.
    const std::optional<ProgramFiles> files = read_session_program(workspace, lang, form);
    if (files && !files->empty()) {
        result.program_lines = program_lines(*files);
    }
    if (error) {
        harness_error = "cannot create " + path_utf8(eval_dir) + ": " + error.message();
    } else if (!files || !files->contains(name)) {
        result.build_output = "no " + name + " in the workspace\n";
    } else if (write_program_files(*files, eval_dir)) {
        harness_error = "cannot copy " + name + " for the hidden cases";
    } else {
        const BuildResult built = build(lang, eval_dir, tools);
        result.build_ok = built.ok;
        result.build_output = built.output;
        if (built.ok) {
            result.results = run_cases(lang, eval_dir, hidden, tools, eval_dir / "cases");
            result.passed = static_cast<std::size_t>(
                std::count_if(result.results.begin(), result.results.end(),
                              [](const CaseResult& item) { return item.passed; }));
        }
    }
    fs::remove_all(eval_dir, ignored);
    return result;
}

std::vector<std::string> claude_argv(const fs::path& claude, std::string_view model, Arm arm,
                                     const fs::path& azri, std::size_t max_turns,
                                     bool run_script) {
    const bool mcp = is_mcp_arm(arm);
    std::string allowed(arm == Arm::azri_skel ? skel_allowed : (mcp ? mcp_allowed : text_allowed));
    if (run_script) {  // a suite step: run.sh instead of test.sh, every other tool as it is
        allowed.replace(allowed.find(test_rule), test_rule.size(), run_rule);
    }
    std::vector<std::string> argv{path_utf8(claude),
                                  "-p",
                                  "--input-format",
                                  "stream-json",
                                  "--output-format",
                                  "stream-json",
                                  "--verbose",
                                  "--model",
                                  std::string(model),
                                  "--restricted",
                                  "--strict-mcp-config",
                                  "--permission-prompts",
                                  "none",
                                  "--no-session-persistence",
                                  "--max-turns",
                                  std::to_string(max_turns),
                                  "--tools",
                                  std::string(mcp ? mcp_tools : text_tools),
                                  "--allowedTools",
                                  std::string(allowed)};
    if (mcp) {
        Json args = Json::make_array();
        args.push_back(Json::make_string("mcp"));
        args.push_back(Json::make_string("."));
        Json server = Json::make_object();
        server.set("command", Json::make_string(path_utf8(azri)));
        server.set("args", std::move(args));
        Json servers = Json::make_object();
        servers.set("azri", std::move(server));
        Json config = Json::make_object();
        config.set("mcpServers", std::move(servers));
        argv.emplace_back("--mcp-config");
        argv.push_back(to_json(config));
    }
    return argv;
}

// first_message and repair_message live in messages.cpp.

bool all_passed(const Evaluation& evaluation) {
    return evaluation.build_ok && evaluation.passed == evaluation.results.size();
}

std::string user_line(std::string_view text) {
    Json message = Json::make_object();
    message.set("role", Json::make_string("user"));
    message.set("content", Json::make_string(std::string(text)));
    Json line = Json::make_object();
    line.set("type", Json::make_string("user"));
    line.set("message", std::move(message));
    return to_json(line) + "\n";
}

std::vector<Planned> schedule(const std::vector<std::string>& models, const std::vector<Arm>& arms,
                              const std::vector<std::string>& tasks, std::uint64_t seed) {
    std::vector<Planned> runs;
    for (const std::string& model : models) {
        for (const Arm arm : arms) {
            for (const std::string& task : tasks) {
                runs.push_back(
                    Planned{model, arm, task, model + "/" + std::string(arm_name(arm)) + "/" + task, 0});
            }
        }
    }
    const auto rank = [](const Planned& run) {
        return std::make_tuple(std::string_view(run.model), arm_name(run.arm),
                               std::string_view(run.task));
    };
    std::sort(runs.begin(), runs.end(),
              [&rank](const Planned& a, const Planned& b) { return rank(a) < rank(b); });
    runs.erase(std::unique(runs.begin(), runs.end(),
                           [](const Planned& a, const Planned& b) { return a.key == b.key; }),
               runs.end());
    // Fisher-Yates, spelled out: std::shuffle differs between standard libraries.
    std::mt19937_64 rng(seed);
    for (std::size_t count = runs.size(); count > 1; --count) {
        const std::size_t i = count - 1;
        const std::uint64_t j = rng() % (static_cast<std::uint64_t>(i) + 1);
        std::swap(runs[i], runs[static_cast<std::size_t>(j)]);
    }
    for (std::size_t index = 0; index < runs.size(); ++index) {
        runs[index].order = index + 1;
    }
    return runs;
}

namespace {

bool flag_of(const Json* value) {
    return value != nullptr && value->as_bool().value_or(false);
}

// A chain step's record: filed under its unit `<model>/<arm>/<chain>`. A record
// without the chain fields is left alone.
void note_chain_step(const Json& record, RecordedRuns& recorded) {
    const Json* chain = record.find("chain");
    const Json* step = record.find("step");
    const Json* model = record.find("model");
    const Json* arm = record.find("arm");
    const Json* status = record.find("status");
    const std::optional<std::int64_t> number =
        step == nullptr ? std::optional<std::int64_t>() : step->as_int64();
    if (chain == nullptr || !chain->is_string() || !number || *number < 1 || model == nullptr ||
        arm == nullptr) {
        return;
    }
    RecordedStep item;
    item.step = static_cast<std::size_t>(*number);
    item.green = flag_of(record.find("green")) &&
                 (status == nullptr || status->as_string().value_or("ok") == "ok");
    item.after_reset = flag_of(record.find("after_reset"));
    const std::string unit = std::string(model->as_string().value_or("")) + "/" +
                             std::string(arm->as_string().value_or("")) + "/" +
                             std::string(*chain->as_string());
    recorded.chain_steps[unit].push_back(item);
}

}  // namespace

RecordedRuns read_recorded(std::string_view text) {
    RecordedRuns recorded;
    const ParsedRecords parsed = parse_records(text);
    recorded.errors = parsed.errors;
    recorded.torn_line = parsed.torn_line;
    for (const Json& record : parsed.records) {
        const Json* key = record.find("key");
        if (key != nullptr && key->is_string()) {
            recorded.keys.emplace(*key->as_string());
        }
        note_chain_step(record, recorded);
    }
    for (auto& [unit, steps] : recorded.chain_steps) {
        std::sort(steps.begin(), steps.end(),
                  [](const RecordedStep& a, const RecordedStep& b) { return a.step < b.step; });
    }
    const std::size_t last_lf = text.rfind('\n');
    recorded.keep_bytes = last_lf == std::string_view::npos ? 0 : last_lf + 1;
    return recorded;
}

std::vector<Planned> pending_runs(const std::vector<Planned>& planned, const RecordedRuns& recorded) {
    std::vector<Planned> pending;
    for (const Planned& run : planned) {
        if (!recorded.keys.contains(run.key)) {
            pending.push_back(run);
        }
    }
    return pending;
}

RunTotals run_totals(const RunRecord& record) {
    RunTotals totals;
    if (!record.rounds.empty()) {
        totals.first_build_ok = record.rounds.front().build_ok;
        totals.first_pass = round_passed(record.rounds.front());
    }
    for (const RoundRecord& round : record.rounds) {
        totals.tokens_input += round.usage.input + round.usage.cache_creation + round.usage.cache_read;
        totals.tokens_output += round.usage.output;
        if (!totals.green && round_passed(round)) {
            totals.green = true;
            totals.repair_rounds = round.round - 1;
        }
    }
    totals.tokens_total = totals.tokens_input + totals.tokens_output;
    return totals;
}

std::string key_dir(std::string_view key) {
    std::string dir(key);
    std::replace(dir.begin(), dir.end(), '/', '_');
    return dir;
}

std::string progress_line(const RunRecord& record) {
    const RunTotals totals = run_totals(record);
    std::array<char, 64> seconds{};
    const int length = std::snprintf(seconds.data(), seconds.size(), "%.1f", record.seconds);
    const auto flag = [](bool value) { return std::string(value ? "true" : "false"); };
    return std::to_string(record.order) + " " + record.key + " " + record.status +
           " first_pass=" + flag(totals.first_pass) + " green=" + flag(totals.green) +
           " rounds=" + std::to_string(totals.repair_rounds) +
           " tokens=" + std::to_string(totals.tokens_total) + " " +
           std::string(seconds.data(), length > 0 ? static_cast<std::size_t>(length) : 0U) + "s\n";
}

RunRecord run_one(const Corpus& corpus, const Task& task, const Planned& planned,
                  const RunSettings& settings, const fs::path* unit_workspace) {
    const Clock::time_point start = Clock::now();
    RunRecord record = new_record(task, planned, settings);
    const RunPaths paths = run_paths(planned, settings, unit_workspace);
    try {
        // The project's form (one-file without a project: greenfield). test.sh and
        // evaluate both use it; a directory-form program: the first message names the
        // workspace's files.
        const Lang lang = arm_lang(planned.arm);
        const Project* project = task_project(corpus, task);
        const ProgramForm form = project != nullptr ? project->form(lang) : ProgramForm::one_file;
        std::optional<std::string> failure = prepare_workspace(
            corpus, task, lang, form, paths.workspace, settings, unit_workspace != nullptr);
        if (!failure && !settings.opencode.empty()) {
            failure = prepare_opencode_workspace(paths.workspace, planned.arm, settings.tools.azri,
                                                 arm_environment(planned.arm));
        }
        if (failure) {
            fail_run(record, std::move(*failure));
        } else {
            std::vector<std::string> files;
            if (form == ProgramForm::directory) {
                files = list_program_files(paths.workspace, lang);
            }
            converse(planned, settings, paths,
                     first_message(planned.arm, task, description_of(corpus, task),
                                   reference_text(planned.arm, settings), &files),
                     hidden_case_judge(lang, form, task.hidden,
                                       graded_toolchain(settings.tools, planned.arm)),
                     record);
            if (unit_workspace == nullptr) {  // a chain step saves its own program
                save_final_program(settings, planned, form, paths.workspace, record);
            }
        }
    } catch (const std::exception& exception) {
        // A failure inside one run becomes that run's `error` record.
        fail_run(record, std::string("harness failure: ") + exception.what());
    }
    std::error_code ignored;
    if (!settings.keep && unit_workspace == nullptr) {
        fs::remove_all(paths.workspace, ignored);
    }
    fs::remove_all(paths.eval_dir, ignored);
    record.seconds = seconds_since(start);
    return record;
}

RunRecord run_judged(const Task& task, const Planned& planned, const RunSettings& settings,
                     const fs::path& workspace, const std::string& message,
                     const RoundJudge& judge, const ProgramFiles& workspace_files) {
    const Clock::time_point start = Clock::now();
    RunRecord record = new_record(task, planned, settings);
    const RunPaths paths = run_paths(planned, settings, &workspace);
    try {
        std::optional<std::string> failure;
        for (const auto& [name, text] : workspace_files) {
            if (!failure && !write_file(workspace / utf8_path(name), text)) {
                failure = "cannot write " + name + " into the workspace";
            }
        }
        if (!failure && !settings.opencode.empty()) {
            failure = prepare_opencode_workspace(workspace, planned.arm, settings.tools.azri,
                                                 arm_environment(planned.arm));
        }
        if (failure) {
            fail_run(record, std::move(*failure));
        } else {
            converse(planned, settings, paths, message, judge, record);
        }
    } catch (const std::exception& exception) {
        fail_run(record, std::string("harness failure: ") + exception.what());
    }
    std::error_code ignored;
    fs::remove_all(paths.eval_dir, ignored);
    record.seconds = seconds_since(start);
    return record;
}

}  // namespace azri::ai
