// azri_ai_bench: the AI benchmark harness (Docs/plans/2026-12-07-azri-p3.md;
// method: Docs/measurements/2026-12-07-p3.md). This file parses the command
// line; validate and test live in the azri_ai library (commands.hpp), and `run`
// drives one run at a time through driver.hpp.

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

#include "chain_run.hpp"
#include "chains.hpp"
#include "commands.hpp"
#include "driver.hpp"
#include "gen_cases.hpp"
#include "lang.hpp"
#include "lang_plan.hpp"
#include "opencode.hpp"
#include "process.hpp"
#include "report.hpp"
#include "run_units.hpp"
#include "sanitize.hpp"
#include "suite_run.hpp"
#include "suites.hpp"
#include "tasks.hpp"

// bench/ai/CMakeLists.txt compiles in the source tree and this executable's own path.
#if !defined(AZRI_SOURCE_DIR) || !defined(AZRI_AI_BENCH_EXE)
#error "bench/ai/CMakeLists.txt must define AZRI_SOURCE_DIR and AZRI_AI_BENCH_EXE"
#endif

namespace {

using Options = std::map<std::string, std::string, std::less<>>;

constexpr std::string_view usage =
    "usage: azri_ai_bench validate [--root bench/ai] [--min-lines 500] [--min-tasks 0]\n"
    "                              [--part tasks|chains] [--shard K/N]\n"
    "                              (--shard 1 <= K <= N <= 8 needs --part tasks, not --min-tasks)\n"
    "       azri_ai_bench test --lang azri|python|cpp|c --cases <file> [--dir .]\n"
    "                          [--form one-file|directory]\n"
    "       azri_ai_bench run --label <l> (--claude <path> | --opencode <path>) [--models <m,...>]\n"
    "                         [--arms <a,...>] [--tasks <t,...> | --chains <c,...>|all |\n"
    "                         --suites <s,...> [--data out/suites]] [--seed 1]\n"
    "                         [--jobs 1] [--results <file>] [--transcripts <dir>] [--work <dir>]\n"
    "                         [--reference <file>] [--keep] [--root bench/ai]\n"
    "                         (--opencode needs --models <provider/model,...>)\n"
    "       azri_ai_bench report <runs.jsonl> [--transcripts <dir>]\n"
    "       azri_ai_bench gen-cases --chain <id> --count <n> --commands <m> --seed <s> [--root <dir>]\n"
    "       azri_ai_bench judge --suite <dir> --step <k> (--lang <l> --program <dir> | --reference) ...\n"
    "       azri_ai_bench exec --lang azri|python|cpp|c [--dir .] ... [-- <args>...]\n"
    "validate, test, run and gen-cases also take [--azri <path>] [--cxx <path>] [--python <path>]\n"
    "                                    [--sanitize address|undefined|address,undefined]\n";

constexpr std::array<std::string_view, 4> toolchain_options{"--azri", "--cxx", "--python",
                                                            "--sanitize"};

int usage_error(const std::string& reason) {
    std::cerr << "azri_ai_bench: " << reason << '\n' << usage;
    return 2;
}

bool contains(std::span<const std::string_view> names, std::string_view name) {
    return std::find(names.begin(), names.end(), name) != names.end();
}

// Reads `--name value` pairs; returns the reason of a usage error.
std::optional<std::string> parse_options(std::span<const std::string_view> args,
                                         std::span<const std::string_view> allowed,
                                         Options& options) {
    for (std::size_t index = 0; index < args.size(); index += 2) {
        const std::string name(args[index]);
        if (!contains(allowed, name) && !contains(toolchain_options, name)) {
            return "unknown option '" + name + "'";
        }
        if (index + 1 == args.size()) {
            return "option '" + name + "' needs a value";
        }
        if (!options.emplace(name, std::string(args[index + 1])).second) {
            return "option '" + name + "' is given twice";
        }
    }
    const auto sanitize = options.find("--sanitize");  // a bad list names its bad value
    return sanitize == options.end() ? std::nullopt : azri::ai::sanitize_list_error(sanitize->second);
}

std::optional<std::string> option(const Options& options, std::string_view name) {
    const auto found = options.find(name);
    if (found == options.end()) {
        return std::nullopt;
    }
    return found->second;
}

azri::ai::Toolchain toolchain(const Options& options) {
    return azri::ai::command_toolchain(options);  // shared with `judge` (commands.hpp)
}

std::optional<std::size_t> parse_count(std::string_view text) {
    std::size_t value = 0;
    const char* const last = text.data() + text.size();
    const auto [end, error] = std::from_chars(text.data(), last, value);
    if (text.empty() || error != std::errc() || end != last) {
        return std::nullopt;
    }
    return value;
}

int validate(std::span<const std::string_view> args) {
    constexpr std::array<std::string_view, 5> allowed{"--root", "--min-lines", "--min-tasks",
                                                       "--part", "--shard"};
    Options options;
    if (const std::optional<std::string> reason = parse_options(args, allowed, options)) {
        return usage_error(*reason);
    }
    azri::ai::ValidateOptions settings;
    std::optional<azri::ai::ValidatePart> part;
    if (const std::optional<std::string> text = option(options, "--part")) {
        part = azri::ai::parse_validate_part(*text);
        if (!part) {
            return usage_error("--part needs tasks or chains");
        }
        settings.part = *part;
    }
    if (const std::optional<std::string> text = option(options, "--shard")) {
        azri::ai::ValidateShard shard;
        if (const std::optional<std::string> reason = azri::ai::parse_shard_option(
                *text, part, options.contains("--min-tasks"), shard)) {
            return usage_error(*reason);
        }
        settings.shard = shard;
    }
    settings.tools = toolchain(options);
    settings.scratch = azri::ai::utf8_path(AZRI_SOURCE_DIR "/.scratch/ai-bench-validate");
    if (const std::optional<std::string> root = option(options, "--root")) {
        settings.root = azri::ai::utf8_path(*root);
    }
    if (const std::optional<std::string> text = option(options, "--min-lines")) {
        const std::optional<std::size_t> count = parse_count(*text);
        if (!count) {
            return usage_error("--min-lines needs a non-negative integer");
        }
        settings.min_lines = *count;
    }
    if (const std::optional<std::string> text = option(options, "--min-tasks")) {
        const std::optional<std::size_t> count = parse_count(*text);
        if (!count) {
            return usage_error("--min-tasks needs a non-negative integer");
        }
        settings.min_tasks = *count;
    }
    return azri::ai::validate_command(settings, std::cout);
}

int test(std::span<const std::string_view> args) {
    constexpr std::array<std::string_view, 4> allowed{"--lang", "--cases", "--dir", "--form"};
    Options options;
    if (const std::optional<std::string> reason = parse_options(args, allowed, options)) {
        return usage_error(*reason);
    }
    const std::optional<std::string> lang_text = option(options, "--lang");
    if (!lang_text) {
        return usage_error("missing --lang");
    }
    const std::optional<azri::ai::Lang> lang = azri::ai::parse_lang(*lang_text);
    if (!lang) {
        return usage_error("unknown language '" + *lang_text + "'");
    }
    const std::optional<std::string> cases = option(options, "--cases");
    if (!cases) {
        return usage_error("missing --cases");
    }
    // The task's program form; one-file when absent (greenfield and every older test.sh).
    const std::string form = option(options, "--form").value_or("one-file");
    if (form != "one-file" && form != "directory") {
        return usage_error("unknown form '" + form + "'");
    }
    azri::ai::TestOptions settings;
    settings.lang = *lang;
    settings.cases = azri::ai::utf8_path(*cases);
    settings.dir = azri::ai::utf8_path(option(options, "--dir").value_or("."));
    settings.form =
        form == "directory" ? azri::ai::ProgramForm::directory : azri::ai::ProgramForm::one_file;
    settings.tools = toolchain(options);
    return azri::ai::test_command(settings, std::cout);
}

// The whole file in binary, or nullopt when it cannot be read.
std::optional<std::string> read_file(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return std::nullopt;
    }
    std::ostringstream buffer;
    buffer << stream.rdbuf();
    if (stream.bad()) {
        return std::nullopt;
    }
    return buffer.str();
}

// `report <runs.jsonl> [--transcripts <dir>]`: exit 0 with the report on stdout; exit 1
// with one line per malformed record on stderr and no report; exit 2 for a usage error
// or an unreadable file. With --transcripts the report adds the section "## Stages"; a
// transcript file that cannot be read is counted there, never an error.
int report(std::span<const std::string_view> args) {
    const bool with_transcripts = args.size() == 3 && args[1] == "--transcripts";
    if (args.size() != 1 && !with_transcripts) {
        return usage_error("report needs <runs.jsonl> and optionally --transcripts <dir>");
    }
    const std::string name(args.front());
    if (name.starts_with("--")) {
        return usage_error("unknown option '" + name + "'");
    }
    const std::optional<std::string> text = read_file(azri::ai::utf8_path(name));
    if (!text) {
        std::cerr << "invalid " << name << ": cannot read the file\n";
        return 2;
    }
    const azri::ai::ParsedRecords parsed = azri::ai::parse_records(*text);
    if (parsed.torn_line) {
        std::cerr << "note " << name << ": line " << *parsed.torn_line
                  << " has no final LF (an interrupted append) and is ignored\n";
    }
    if (!parsed.errors.empty()) {
        for (const std::string& error : parsed.errors) {
            std::cerr << "invalid " << name << ": " << error << '\n';
        }
        return 1;
    }
    azri::ai::TranscriptReader transcripts;
    if (with_transcripts) {
        const std::filesystem::path dir = azri::ai::utf8_path(std::string(args[2]));
        transcripts = [dir](const std::string& file) {
            return read_file(dir / azri::ai::utf8_path(file));
        };
    }
    std::cout << azri::ai::render_report(parsed.records, transcripts);
    return 0;
}

// ---- run (Docs/plans/2026-12-07-azri-p3.md, Contract "`azri_ai_bench run`") ----

constexpr std::string_view source_dir = AZRI_SOURCE_DIR;

const azri::ai::Task* find_task(const azri::ai::Corpus& corpus, std::string_view id) {
    for (const azri::ai::Task& task : corpus.tasks) {
        if (task.id == id) {
            return &task;
        }
    }
    return nullptr;
}

// The elements of a comma list; nullopt when one is empty.
std::optional<std::vector<std::string>> split_list(std::string_view text) {
    std::vector<std::string> items;
    std::size_t begin = 0;
    while (true) {
        const std::size_t end = text.find(',', begin);
        const std::string_view item =
            text.substr(begin, end == std::string_view::npos ? std::string_view::npos : end - begin);
        if (item.empty()) {
            return std::nullopt;
        }
        items.emplace_back(item);
        if (end == std::string_view::npos) {
            return items;
        }
        begin = end + 1;
    }
}

// A label names directories: not empty, and no `/`, `\`, `:` or `..`.
bool plain_name(std::string_view name) {
    return !name.empty() && name.find_first_of("/\\:") == std::string_view::npos &&
           name.find("..") == std::string_view::npos;
}

std::optional<std::uint64_t> parse_seed(std::string_view text) {
    std::uint64_t value = 0;
    const char* const last = text.data() + text.size();
    const auto [end, error] = std::from_chars(text.data(), last, value);
    if (text.empty() || error != std::errc() || end != last) {
        return std::nullopt;
    }
    return value;
}

struct RunRequest {
    std::filesystem::path root;
    std::filesystem::path results;
    std::filesystem::path reference;          // azri-text, azri-mcp, azri-skel (--reference)
    std::filesystem::path compact_reference;  // azri-compact; only read when it is scheduled
    std::vector<std::string> models;  // empty: both models
    std::vector<azri::ai::Arm> arms;  // empty: all four arms
    std::vector<std::string> tasks;   // empty: every task
    std::vector<std::string> chains;  // --chains: chain ids or `all`; empty: run tasks
    std::vector<std::string> suites;  // --suites: suite ids; empty: no suite units
    std::filesystem::path data;       // --data: the fetched data of the suites
    std::size_t jobs = 1;
    azri::ai::RunSettings settings;
};

// `--keep` is a flag; every other option is a `--name value` pair.
std::optional<std::string> run_options(std::span<const std::string_view> args,
                                       RunRequest& request, Options& options) {
    constexpr std::array<std::string_view, 16> allowed{
        "--label",  "--claude", "--opencode", "--models",    "--arms",  "--tasks",
        "--seed",   "--jobs",   "--results",  "--transcripts", "--work", "--root",
        "--chains", "--suites", "--data",     "--reference"};
    std::vector<std::string_view> pairs;
    for (std::size_t index = 0; index < args.size(); ++index) {
        if (args[index] == "--keep") {
            if (request.settings.keep) {
                return "option '--keep' is given twice";
            }
            request.settings.keep = true;
            continue;
        }
        pairs.push_back(args[index]);
        if (index + 1 < args.size()) {
            pairs.push_back(args[++index]);
        }
    }
    return parse_options(pairs, allowed, options);
}

// --models, --arms, --tasks, --chains, --suites, --seed and --jobs.
std::optional<std::string> run_lists(const Options& options, RunRequest& request) {
    for (const auto& [name, list] : {std::pair{std::string_view("--models"), &request.models},
                                     std::pair{std::string_view("--tasks"), &request.tasks},
                                     std::pair{std::string_view("--chains"), &request.chains},
                                     std::pair{std::string_view("--suites"), &request.suites}}) {
        if (const std::optional<std::string> text = option(options, name)) {
            std::optional<std::vector<std::string>> items = split_list(*text);
            if (!items) {
                return std::string(name) + " needs a comma list without empty elements";
            }
            // With --opencode a model is `provider/model`; every element becomes part of a
            // directory name.
            const bool opencode_model = name == "--models" && options.contains("--opencode");
            for (const std::string& item : *items) {
                if (opencode_model ? !azri::ai::valid_opencode_model(item) : !plain_name(item)) {
                    return std::string(name) + " element '" + item +
                           (opencode_model ? "' is not an opencode id provider/model"
                                           : "' is not a plain name");
                }
            }
            *list = std::move(*items);
        }
    }
    if (const std::optional<std::string> text = option(options, "--arms")) {
        const std::optional<std::vector<std::string>> names = split_list(*text);
        if (!names) {
            return "--arms needs a comma list without empty elements";
        }
        for (const std::string& name : *names) {
            const std::optional<azri::ai::Arm> arm = azri::ai::parse_run_arm(name);
            if (!arm) {
                return "unknown arm '" + name + "'";
            }
            request.arms.push_back(*arm);
        }
    }
    if (const std::optional<std::string> text = option(options, "--seed")) {
        const std::optional<std::uint64_t> seed = parse_seed(*text);
        if (!seed) {
            return "--seed needs a non-negative integer";
        }
        request.settings.seed = *seed;
    }
    if (const std::optional<std::string> text = option(options, "--jobs")) {
        const std::optional<std::size_t> jobs = parse_count(*text);
        if (!jobs || *jobs == 0) {
            return "--jobs needs a positive integer";
        }
        request.jobs = *jobs;
    }
    return std::nullopt;
}

std::optional<std::string> parse_run(std::span<const std::string_view> args, RunRequest& request) {
    Options options;
    if (const std::optional<std::string> reason = run_options(args, request, options)) {
        return reason;
    }
    const std::optional<std::string> label = option(options, "--label");
    if (!label) {
        return "missing --label";
    }
    if (!plain_name(*label)) {
        return "--label must be a plain name (no /, \\, : or ..)";
    }
    const std::optional<std::string> claude = option(options, "--claude");
    const std::optional<std::string> opencode = option(options, "--opencode");
    if (const std::optional<std::string> reason =
            azri::ai::harness_choice_error(claude.has_value(), opencode.has_value())) {
        return reason;
    }
    if (const std::optional<std::string> reason = run_lists(options, request)) {
        return reason;
    }
    if (options.contains("--chains") && options.contains("--tasks")) {
        return "--chains and --tasks cannot be combined: chains run chain steps, not tasks";
    }
    if (options.contains("--suites") && (options.contains("--tasks") || options.contains("--chains"))) {
        return "--suites cannot be combined with --tasks or --chains: suites run suite steps";
    }
    if (options.contains("--data") && !options.contains("--suites")) {
        return "--data needs --suites: it is the data directory of the suites";
    }
    if (auto refused = azri::ai::suite_only_arm_error(request.arms, options.contains("--suites"))) {
        return refused;
    }
    if (opencode && request.models.empty()) {  // the claude defaults are not opencode ids
        return "run --opencode needs --models <provider/model,...>";
    }
    const std::string source(source_dir);
    azri::ai::RunSettings& settings = request.settings;
    settings.label = *label;
    if (claude) {
        settings.claude = azri::ai::utf8_path(*claude);
    }
    if (opencode) {
        settings.opencode = azri::ai::utf8_path(*opencode);
    }
    settings.bench = azri::ai::utf8_path(AZRI_AI_BENCH_EXE);
    settings.tools = toolchain(options);
    settings.transcripts = azri::ai::utf8_path(
        option(options, "--transcripts").value_or(source + "/out/ai-bench/" + *label + "/transcripts"));
    settings.work = azri::ai::utf8_path(
        option(options, "--work").value_or(source + "/.scratch/ai-bench/" + *label));
    request.root = azri::ai::utf8_path(option(options, "--root").value_or(source + "/bench/ai"));
    request.data = azri::ai::utf8_path(option(options, "--data").value_or(source + "/out/suites"));
    request.results = azri::ai::utf8_path(option(options, "--results")
                                              .value_or(source + "/bench/ai/results/" + *label +
                                                        "/runs.jsonl"));
    const std::optional<std::string> reference = option(options, "--reference");
    if (reference && reference->empty()) {
        return "--reference needs a file name";
    }
    request.reference =
        azri::ai::utf8_path(reference.value_or(source + "/Docs/reference/azri-compact.md"));
    request.compact_reference = azri::ai::utf8_path(source + "/Docs/reference/azri-compact.md");
    return std::nullopt;
}

// The ids of the selected tasks in corpus order; nullopt after a usage error.
std::optional<std::vector<std::string>> select_tasks(const azri::ai::Corpus& corpus,
                                                     const std::vector<std::string>& wanted) {
    for (const std::string& id : wanted) {
        if (find_task(corpus, id) == nullptr) {
            usage_error("unknown task '" + id + "'");
            return std::nullopt;
        }
    }
    std::vector<std::string> ids;
    for (const azri::ai::Task& task : corpus.tasks) {
        if (wanted.empty() || std::find(wanted.begin(), wanted.end(), task.id) != wanted.end()) {
            ids.push_back(task.id);
        }
    }
    return ids;
}

// read_run_results and run_units (bench/ai/run_units.hpp) read runs.jsonl and run the
// pending units of every mode.

// One run per pending (model, arm, task).
bool run_tasks(const azri::ai::Corpus& corpus, const std::vector<azri::ai::Planned>& pending,
               const RunRequest& request) {
    return azri::ai::run_units(
        pending.size(), request.results, request.jobs,
        [&](std::size_t index, const azri::ai::Emit& emit) -> std::optional<std::string> {
            const azri::ai::Planned& run = pending[index];
            emit(azri::ai::run_one(corpus, *find_task(corpus, run.task), run, request.settings));
            return std::nullopt;
        },
        std::cout, std::cerr);
}

// One unit per pending (model, arm, chain): its steps run in order on one thread,
// each through run_one in the unit's workspace.
bool run_chains(const azri::ai::Corpus& corpus, const std::vector<azri::ai::PendingChain>& pending,
                const RunRequest& request) {
    const azri::ai::StepRunner run_step = [&](const azri::ai::Task& task,
                                              const azri::ai::Planned& step,
                                              const std::filesystem::path& workspace) {
        return azri::ai::run_one(corpus, task, step, request.settings, &workspace);
    };
    return azri::ai::run_units(
        pending.size(), request.results, request.jobs,
        [&](std::size_t index, const azri::ai::Emit& emit) -> std::optional<std::string> {
            const azri::ai::PendingChain& unit = pending[index];
            const std::optional<std::string> reason =
                azri::ai::run_chain_unit(unit, request.settings, run_step, emit);
            if (!reason) {
                return std::nullopt;
            }
            return unit.unit.key + ": " + *reason;
        },
        std::cout, std::cerr);
}

// One unit per pending (model, arm, suite): its steps run in order on one thread, each
// through run_judged in the unit's workspace (bench/ai/suite_run.hpp).
bool run_suites(const std::vector<azri::ai::PendingSuite>& pending, const RunRequest& request) {
    return azri::ai::run_units(
        pending.size(), request.results, request.jobs,
        [&](std::size_t index, const azri::ai::Emit& emit) -> std::optional<std::string> {
            const azri::ai::PendingSuite& unit = pending[index];
            const std::optional<std::string> reason =
                azri::ai::run_suite_unit(unit, request.settings, request.data, emit);
            if (!reason) {
                return std::nullopt;
            }
            return unit.unit.key + ": " + *reason;
        },
        std::cout, std::cerr);
}

// A path with a directory part becomes absolute (claude runs in the workspace);
// a bare name stays a PATH lookup.
void make_absolute(std::filesystem::path& path) {
    std::error_code ignored;
    if (path.has_parent_path()) {
        path = std::filesystem::absolute(path, ignored);
    }
}

// The corpus of a task or chain run; nullopt after its `invalid` lines when it is unusable.
std::optional<azri::ai::Corpus> load_run_corpus(const std::filesystem::path& root) {
    std::vector<std::string> errors;
    std::optional<azri::ai::Corpus> corpus = azri::ai::load_corpus(root, &errors);
    for (const std::string& error : errors) {
        std::cerr << "invalid " << error << '\n';
    }
    if (!corpus) {
        std::cerr << "invalid " << azri::ai::display_path(root)
                  << ": needs the directories projects/ and tasks/\n";
        return std::nullopt;
    }
    if (!errors.empty()) {
        return std::nullopt;
    }
    return corpus;
}

// The suites of `--suites`: <root>/suites/<id>, each loaded (load_suite) and fetched under
// --data; their ids go to `ids` in the given order, a repeated id once. 0 when ready, else 2
// after the reason on stderr (the load refusal `<path>: <reason>` or the not-fetched message
// of suites.hpp), before any run.
int load_suite_selection(const RunRequest& request, std::vector<azri::ai::Suite>& suites,
                         std::vector<std::string>& ids) {
    for (const std::string& id : request.suites) {
        if (std::find(ids.begin(), ids.end(), id) != ids.end()) {
            continue;
        }
        std::string error;
        std::optional<azri::ai::Suite> suite =
            azri::ai::load_suite(request.root / "suites" / azri::ai::utf8_path(id), error);
        if (!suite) {
            std::cerr << error << '\n';
            return 2;
        }
        if (azri::ai::missing_suite_file(*suite, request.data)) {
            std::cerr << azri::ai::not_fetched_message(*suite, request.data) << '\n';
            return 2;
        }
        ids.push_back(id);
        suites.push_back(std::move(*suite));
    }
    return 0;
}

// The chains of `--chains` (`all`: every chain of the corpus), loaded and checked;
// their ids go to `ids` in directory order. 0 when ready, else the exit code: 1 for
// a chain that breaks a static rule, 2 for an unknown chain (a usage error).
int load_chain_selection(const azri::ai::Corpus& corpus, const RunRequest& request,
                         std::vector<azri::ai::Chain>& chains, std::vector<std::string>& ids) {
    std::vector<std::string> errors;
    chains = azri::ai::load_chains(request.root, corpus, &errors);
    for (const std::string& error : errors) {
        std::cerr << "invalid " << error << '\n';
    }
    if (!errors.empty()) {
        return 1;
    }
    const auto has = [](const std::vector<std::string>& names, std::string_view name) {
        return std::find(names.begin(), names.end(), name) != names.end();
    };
    std::vector<std::string> known;
    for (const azri::ai::Chain& chain : chains) {
        known.push_back(chain.id);
    }
    for (const std::string& wanted : request.chains) {
        if (wanted != "all" && !has(known, wanted)) {
            return usage_error("unknown chain '" + wanted + "'");
        }
    }
    const bool all = has(request.chains, "all");
    for (const std::string& id : known) {
        if (all || has(request.chains, id)) {
            ids.push_back(id);
        }
    }
    return 0;
}

// `run`: exit 0 when every scheduled run has a record; 1 when the corpus or runs.jsonl is
// unusable, a chain arm is refused (refs_through, lang_plan.hpp) or an append failed; 2
// for a usage error, which includes a reference file that cannot be read and, with
// `--suites`, a suite that cannot be loaded, is not fetched or has a start program that cannot
// be read. With `--chains` the scheduled runs are chain units (bench/ai/chain_run.hpp), with
// `--suites` suite units (bench/ai/suite_run.hpp), which need no corpus.
int run(std::span<const std::string_view> args) {
    RunRequest request;
    if (const std::optional<std::string> reason = parse_run(args, request)) {
        return usage_error(*reason);
    }
    const bool suite_mode = !request.suites.empty();
    const bool chain_mode = !request.chains.empty();
    std::optional<azri::ai::Corpus> corpus;
    std::vector<azri::ai::Chain> chains;
    std::vector<azri::ai::Suite> suites;
    std::vector<std::string> names;  // the task ids, or the chain or suite ids
    if (suite_mode) {
        if (const int code = load_suite_selection(request, suites, names); code != 0) {
            return code;
        }
    } else if (corpus = load_run_corpus(request.root); !corpus) {
        return 1;
    } else if (chain_mode) {
        if (const int code = load_chain_selection(*corpus, request, chains, names); code != 0) {
            return code;
        }
    } else {
        const std::optional<std::vector<std::string>> tasks = select_tasks(*corpus, request.tasks);
        if (!tasks) {
            return 2;
        }
        names = *tasks;
    }
    std::vector<azri::ai::Arm> arms = request.arms;
    if (arms.empty()) {
        arms.assign(azri::ai::all_arms.begin(), azri::ai::all_arms.end());
    }
    std::vector<std::string> models = request.models;
    if (models.empty()) {
        models.assign(azri::ai::default_models.begin(), azri::ai::default_models.end());
    }
    azri::ai::RunSettings& settings = request.settings;
    // azri-compact reads its own reference file; --reference is the reference of every
    // other AZRI arm.
    const auto uses_reference = [](azri::ai::Arm arm) {
        return azri::ai::is_azri_arm(arm) && arm != azri::ai::Arm::azri_compact;
    };
    if (std::any_of(arms.begin(), arms.end(), uses_reference)) {
        const std::optional<std::string> reference = azri::ai::read_corpus_text(request.reference);
        if (!reference) {
            return usage_error("cannot read " + azri::ai::display_path(request.reference) +
                               ", the reference of the azri-text, azri-mcp and azri-skel arms");
        }
        settings.reference = *reference;
    }
    // Its own reference is read only when azri-compact is requested.
    if (std::find(arms.begin(), arms.end(), azri::ai::Arm::azri_compact) != arms.end()) {
        const std::optional<std::string> compact =
            azri::ai::read_corpus_text(request.compact_reference);
        if (!compact) {
            return usage_error("cannot read " +
                               azri::ai::display_path(request.compact_reference) +
                               ", the reference of the azri-compact arm");
        }
        settings.compact_reference = *compact;
    }
    for (std::filesystem::path* path :
         {&settings.claude, &settings.opencode, &settings.tools.azri, &settings.tools.cxx,
          &settings.tools.python, &settings.work, &settings.transcripts, &request.data}) {
        make_absolute(*path);
    }
    std::vector<azri::ai::Planned> planned = azri::ai::schedule(models, arms, names, settings.seed);
    if (!suite_mode) {
        // A unit whose project lacks its arm's language is skipped; the others keep their order.
        const azri::ai::LanguagePlan plan = azri::ai::plan_languages(planned, *corpus, chains);
        if (azri::ai::announce_plan(plan, std::cout, std::cerr) != 0) {
            return 1;  // a chain arm whose language refs_through ends early: no run
        }
        planned = plan.kept;
    }
    const std::optional<azri::ai::RecordedRuns> recorded =
        azri::ai::read_run_results(request.results, std::cerr);
    if (!recorded) {
        return 1;
    }
    std::vector<azri::ai::PendingSuite> suite_units;
    if (suite_mode) {  // a start program that cannot be read: exit 2 before any run (OWN-5)
        suite_units = azri::ai::pending_suites(planned, suites, *recorded);
        if (const std::optional<std::string> refused =
                azri::ai::start_program_refusal(suite_units, request.data)) {
            std::cerr << *refused << '\n';
            return 2;
        }
    }
    std::error_code ignored;
    std::filesystem::create_directories(settings.work, ignored);
    std::filesystem::create_directories(settings.transcripts, ignored);
    if (!settings.opencode.empty()) {
        // Before any run and before the worker threads: every opencode child inherits it.
        if (const std::optional<std::string> reason =
                azri::ai::isolate_opencode_config(settings.work)) {
            std::cerr << "invalid " << azri::ai::display_path(settings.work) << ": " << *reason
                      << '\n';
            return 1;
        }
    }
    if (suite_mode) {
        return run_suites(suite_units, request) ? 0 : 1;
    }
    if (chain_mode) {
        return run_chains(*corpus, azri::ai::pending_chains(planned, chains, *recorded), request)
                   ? 0
                   : 1;
    }
    return run_tasks(*corpus, azri::ai::pending_runs(planned, *recorded), request) ? 0 : 1;
}

// `gen-cases` (gen_cases.hpp); its scratch directory is the source tree's .scratch.
int gen_cases(std::span<const std::string_view> args) {
    constexpr std::array<std::string_view, 5> allowed{"--root", "--chain", "--count", "--commands",
                                                       "--seed"};
    Options options;
    if (const std::optional<std::string> reason = parse_options(args, allowed, options)) {
        return usage_error(*reason);
    }
    const std::optional<std::string> chain = option(options, "--chain");
    const auto count = parse_count(option(options, "--count").value_or(""));
    const auto commands = parse_count(option(options, "--commands").value_or(""));
    const auto seed = parse_seed(option(options, "--seed").value_or(""));
    if (!chain || !count || !commands || !seed) {
        return usage_error("gen-cases needs --chain, --count, --commands and --seed");
    }
    const std::string root = option(options, "--root").value_or(std::string(source_dir) + "/bench/ai");
    const azri::ai::GenOptions settings{
        azri::ai::utf8_path(root), *chain, *count, *commands, *seed, toolchain(options),
        azri::ai::utf8_path(AZRI_SOURCE_DIR "/.scratch/ai-bench-gen-cases")};
    return azri::ai::gen_cases_command(settings, std::cout);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        return usage_error("missing command");
    }
    const std::vector<std::string_view> words(argv + 1, argv + argc);
    const std::string_view command = words.front();
    const std::span<const std::string_view> rest = std::span(words).subspan(1);
    if (command == "validate") {
        return validate(rest);
    }
    if (command == "test") {
        return test(rest);
    }
    if (command == "report") {
        return report(rest);
    }
    if (command == "run") {
        return run(rest);
    }
    if (command == "gen-cases") {
        return gen_cases(rest);
    }
    if (command == "judge") {  // suites.hpp; it parses and prints its own usage
        return azri::ai::judge_main(rest, std::cout, std::cerr);
    }
    if (command == "exec") {  // commands.hpp, run.sh of a suite step; its own usage
        return azri::ai::exec_main(rest, std::cout, std::cerr);
    }
    return usage_error("unknown command '" + std::string(command) + "'");
}
