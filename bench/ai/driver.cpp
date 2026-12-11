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
#include "files.hpp"
#include "final_program.hpp"
#include "opencode.hpp"
#include "process.hpp"
#include "report.hpp"

namespace azri::ai {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace {

constexpr std::size_t build_output_limit = 8000;
constexpr std::size_t stdout_limit = 2000;
constexpr std::size_t shown_failures = 3;
constexpr std::size_t stderr_limit = 500;
constexpr std::string_view max_turns = "40";

constexpr std::string_view text_tools = "Read,Edit,Write,Bash";
constexpr std::string_view text_allowed = "Read,Edit,Write,Bash(bash test.sh)";
constexpr std::string_view mcp_tools = "Bash";
constexpr std::string_view mcp_allowed =
    "Bash(bash test.sh),mcp__azri__read,mcp__azri__edit,mcp__azri__transaction,"
    "mcp__azri__check,mcp__azri__test,mcp__azri__run,mcp__azri__explain";
constexpr std::string_view skel_allowed =
    "Bash(bash test.sh),mcp__azri__read,mcp__azri__edit,mcp__azri__transaction,"
    "mcp__azri__check,mcp__azri__test,mcp__azri__run,mcp__azri__explain,mcp__azri__skeleton";

constexpr std::string_view reference_intro =
    "The program is written in AZRI, a new language. Its reference follows between the lines "
    "BEGIN REFERENCE and END REFERENCE.\n";
constexpr std::string_view run_line =
    "The program is run with command-line arguments from a directory holding its input files; "
    "it writes its answer to stdout, and its exit code is checked.\n";
constexpr std::string_view text_tool_line = "Use the Read, Edit and Write tools for the source.\n";
constexpr std::string_view mcp_tool_line =
    "Read and change the program only through the azri tools (read, edit, transaction, check, "
    "test, run, explain); you have no file tools.\n";
// The azri-skel arm (Docs/measurements/2026-12-07-p3.md): azri-mcp plus the
// skeleton tool, its name in the tool line, and the templates paragraph.
constexpr std::string_view skel_tool_line =
    "Read and change the program only through the azri tools (read, edit, transaction, check, "
    "test, run, explain, skeleton); you have no file tools.\n";
constexpr std::string_view templates_paragraph =
    "Templates: for a function whose structure is routine, first write only its signature with "
    "the body `hole` and call the check tool. If that function's AZ-H0001 task lists "
    "`templates:`, call the skeleton tool with the file and the function name: it inserts "
    "tested structure and new part functions whose bodies are `hole`. Then write only those "
    "bodies. `run` and `test` refuse a program that still has a hole.\n";
constexpr std::string_view last_line =
    "Run `bash test.sh` to build the program and run the visible tests; it is the only shell "
    "command allowed, and other shell commands are refused. Stop when you are done.\n";

std::string_view language_title(Lang lang) {
    return lang == Lang::azri ? "AZRI" : lang == Lang::python ? "Python 3" : "C++23";
}

double seconds_since(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}

// Appends `text`, plus a LF when it does not end in one.
void append_block(std::string& out, std::string_view text) {
    out += text;
    if (!text.empty() && text.back() != '\n') {
        out += '\n';
    }
}

// Parts that each end in LF, separated by one empty line; empty parts are left out.
std::string join_parts(const std::vector<std::string>& parts) {
    std::string out;
    for (const std::string& part : parts) {
        if (part.empty()) {
            continue;
        }
        if (!out.empty()) {
            out += '\n';
        }
        out += part;
    }
    return out;
}

std::string args_json(const std::vector<std::string>& args) {
    Json array = Json::make_array();
    for (const std::string& arg : args) {
        array.push_back(Json::make_string(arg));
    }
    return to_json(array);
}

std::string visible_part(const std::vector<Case>& cases) {
    std::string part = "Visible tests (hidden tests check more cases):\n";
    for (const Case& item : cases) {
        part += "- " + item.name + ": args " + args_json(item.args) + "; exit " +
                std::to_string(item.exit_code) + "\n";
        for (const auto& [name, text] : item.files) {
            part += "  file " + name + ":\n";
            append_block(part, text);
        }
        part += "  stdout:\n";
        append_block(part, item.stdout_text);
    }
    return part;
}

std::string failure_block(const Case& expected, const CaseResult& actual) {
    const std::string got = actual.timed_out
                                ? "a timeout after " + std::to_string(case_timeout.count()) + " s"
                                : std::to_string(actual.exit_code);
    std::string block = "- " + actual.name + ": args " + args_json(expected.args) +
                        "; expected exit " + std::to_string(expected.exit_code) + ", got " + got +
                        "\n";
    block += "  expected stdout:\n";
    append_block(block, cut(expected.stdout_text, stdout_limit));
    block += "  actual stdout:\n";
    append_block(block, cut(actual.stdout_text, stdout_limit));
    return block;
}

// ---- workspace and hidden cases ----

// One word for /bin/sh: single-quoted, with `'` written as '\''.
std::string shell_word(const fs::path& path) {
    std::string text = path_utf8(path);
    std::replace(text.begin(), text.end(), '\\', '/');
    std::string word = "'";
    for (const char c : text) {
        word += c == '\'' ? std::string("'\\''") : std::string(1, c);
    }
    return word + "'";
}

// `--form directory` only for a directory-form program, so a one-file test.sh is unchanged.
std::string test_script(const fs::path& bench, Lang lang, ProgramForm form,
                        const Toolchain& tools) {
    std::string line = "exec " + shell_word(bench) + " test --lang " + std::string(lang_name(lang)) +
                       " --cases visible.json" +
                       (form == ProgramForm::directory ? " --form directory" : "");
    const std::array<std::pair<std::string_view, const fs::path*>, 3> overrides{
        {{"--azri", &tools.azri}, {"--cxx", &tools.cxx}, {"--python", &tools.python}}};
    for (const auto& [name, path] : overrides) {
        if (!path->empty()) {
            line += " " + std::string(name) + " " + shell_word(*path);
        }
    }
    return "#!/bin/sh\n" + line + "\n";
}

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

RoundRecord round_record(std::size_t round, const Usage& usage, const RoundCounts& counts,
                         double seconds, const Evaluation& evaluation,
                         const std::vector<Case>& hidden) {
    RoundRecord record;
    record.round = round;
    record.usage = usage;
    record.self_tests = counts.self_tests;
    record.denials = counts.denials;
    record.seconds = seconds;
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

// The CLI of the run; nullptr with `reason` when claude does not start. The model's process
// carries the arm's variables, so the azri tools it calls (`azri mcp`, `bash test.sh`) see them.
std::unique_ptr<Conversation> open_conversation(const RunSettings& settings, const Planned& planned,
                                                const fs::path& workspace, std::ostream& transcript,
                                                DiagnosticCounts& diagnostics,
                                                std::string& reason) {
    if (!settings.opencode.empty()) {
        return opencode_conversation(settings.opencode, planned.model, workspace, transcript,
                                     diagnostics, arm_environment(planned.arm));
    }
    std::optional<Child> child = Child::start(
        claude_argv(settings.claude, planned.model, planned.arm, settings.tools.azri), workspace,
        &reason, arm_environment(planned.arm));
    if (!child) {
        reason = "claude did not start: " + reason;
        return nullptr;
    }
    return std::make_unique<ClaudeConversation>(std::move(*child), transcript, diagnostics);
}

// Round 1 starts with `message`; each later round with a repair message.
void converse(const Task& task, const Planned& planned, const RunSettings& settings,
              const RunPaths& paths, ProgramForm form, std::string message, RunRecord& record) {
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
    const Lang lang = arm_lang(planned.arm);
    const Toolchain tools = graded_toolchain(settings.tools, planned.arm);  // build and grading
    std::optional<std::string> failure;
    for (std::size_t round = 1; round <= max_rounds; ++round) {
        const RoundRead read =
            conversation->round(round, message, Clock::now() + settings.round_timeout);
        if (read.end == RoundEnd::exited && round == 1) {
            failure = read.failure;
            break;
        }
        std::string harness_error;
        const Evaluation evaluation = evaluate(lang, form, paths.workspace, paths.eval_dir,
                                               task.hidden, tools, harness_error);
        if (!harness_error.empty()) {
            failure = harness_error;
            break;
        }
        record.rounds.push_back(
            round_record(round, read.usage, read.counts, read.seconds, evaluation, task.hidden));
        record.program_lines = evaluation.program_lines;  // the last evaluated program's
        if (read.end == RoundEnd::timed_out) {
            record.status = "timeout";
            break;
        }
        if (read.end == RoundEnd::exited) {
            failure = read.failure;
            break;
        }
        if (all_passed(evaluation) || round == max_rounds) {
            break;
        }
        message = repair_message(evaluation, task.hidden);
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
                                     const fs::path& azri) {
    const bool mcp = is_mcp_arm(arm);
    const std::string_view allowed =
        arm == Arm::azri_skel ? skel_allowed : (mcp ? mcp_allowed : text_allowed);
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
                                  std::string(max_turns),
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

std::string first_message(Arm arm, const Task& task, std::string_view description,
                          std::string_view reference, const std::vector<std::string>* files) {
    const Lang lang = arm_lang(arm);
    const std::string file(source_name(lang));
    const std::string language(language_title(lang));
    std::vector<std::string> parts;
    if (is_azri_arm(arm)) {
        std::string part = std::string(reference_intro) + "BEGIN REFERENCE\n";
        append_block(part, reference);
        part += "END REFERENCE\n";
        parts.push_back(std::move(part));
    }
    if (task.kind == "brownfield" && files != nullptr && !files->empty()) {
        // A directory-form program: the files and the entry, and which files count.
        std::string list;
        for (const std::string& name : *files) {
            list += (list.empty() ? "" : ", ") + name;
        }
        const std::string_view kinds = lang == Lang::azri     ? ".azr file"
                                       : lang == Lang::python ? ".py file"
                                                              : ".cpp and .hpp file";
        std::string part = "The current directory holds a program in " + language + ": the files " +
                           list + ", with " + file + " as the entry. Every " + std::string(kinds) +
                           " in the directory is part of the program.\n";
        append_block(part, description);
        parts.push_back(std::move(part));
    } else if (task.kind == "brownfield") {
        std::string part = "The current directory holds a program in " + language + ": " + file + ".\n";
        append_block(part, description);
        parts.push_back(std::move(part));
    } else {
        parts.push_back("Write a program in " + language + " as the single file " + file +
                        " in the current directory.\n");
    }
    parts.emplace_back(run_line);
    std::string task_part = "Task: ";
    append_block(task_part, task.prompt);
    parts.push_back(std::move(task_part));
    parts.push_back(visible_part(task.visible));
    if (arm == Arm::azri_skel) {
        parts.emplace_back(skel_tool_line);
        parts.emplace_back(templates_paragraph);
    } else {
        parts.emplace_back(arm == Arm::azri_mcp ? mcp_tool_line : text_tool_line);
    }
    parts.emplace_back(last_line);
    return join_parts(parts);
}

bool all_passed(const Evaluation& evaluation) {
    return evaluation.build_ok && evaluation.passed == evaluation.results.size();
}

std::string repair_message(const Evaluation& evaluation, const std::vector<Case>& hidden) {
    std::vector<std::string> parts{"Hidden tests failed on your program:\n"};
    if (!evaluation.build_ok) {
        std::string part = "The program does not build:\n";
        append_block(part, cut(evaluation.build_output, build_output_limit));
        parts.push_back(std::move(part));
    } else {
        std::string shown;
        std::size_t failing = 0;
        std::size_t listed = 0;
        for (std::size_t index = 0; index < evaluation.results.size() && index < hidden.size();
             ++index) {
            if (evaluation.results[index].passed) {
                continue;
            }
            ++failing;
            if (listed < shown_failures) {
                ++listed;
                shown += failure_block(hidden[index], evaluation.results[index]);
            }
        }
        parts.push_back(std::move(shown));
        if (failing > listed) {
            parts.push_back("(" + std::to_string(failing - listed) +
                            " more failing cases not shown)\n");
        }
    }
    parts.emplace_back("Fix the program. Run `bash test.sh` to check the visible tests.\n");
    return join_parts(parts);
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

RunRecord run_one(const Corpus& corpus, const Task& task, const Planned& planned,
                  const RunSettings& settings, const fs::path* unit_workspace) {
    const Clock::time_point start = Clock::now();
    RunRecord record = new_record(task, planned, settings);
    const std::string dir = key_dir(planned.key);
    const RunPaths paths{unit_workspace != nullptr ? *unit_workspace : settings.work / utf8_path(dir),
                         settings.work / utf8_path(dir + ".eval"),
                         settings.transcripts / utf8_path(dir + ".jsonl")};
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
            converse(task, planned, settings, paths, form,
                     first_message(planned.arm, task, description_of(corpus, task),
                                   reference_text(planned.arm, settings), &files),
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

}  // namespace azri::ai
