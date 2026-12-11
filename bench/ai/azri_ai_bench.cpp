// azri_ai_bench: the AI benchmark harness (Docs/plans/2026-12-07-azri-p3.md;
// method: Docs/measurements/2026-12-07-p3.md). This file parses the command
// line; validate and test live in the azri_ai library (commands.hpp), and `run`
// drives one run at a time through driver.hpp.

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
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
    "       azri_ai_bench test --lang azri|python|cpp --cases <file> [--dir .]\n"
    "                          [--form one-file|directory]\n"
    "       azri_ai_bench run --label <l> (--claude <path> | --opencode <path>) [--models <m,...>]\n"
    "                         [--arms <a,...>] [--tasks <t,...> | --chains <c,...>|all] [--seed 1]\n"
    "                         [--jobs 1] [--results <file>] [--transcripts <dir>] [--work <dir>]\n"
    "                         [--reference <file>] [--keep] [--root bench/ai]\n"
    "                         (--opencode needs --models <provider/model,...>)\n"
    "       azri_ai_bench report <runs.jsonl> [--transcripts <dir>]\n"
    "       azri_ai_bench gen-cases --chain <id> --count <n> --commands <m> --seed <s> [--root <dir>]\n"
    "validate, test, run and gen-cases also take [--azri <path>] [--cxx <path>] [--python <path>]\n";

constexpr std::array<std::string_view, 3> toolchain_options{"--azri", "--cxx", "--python"};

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
    return std::nullopt;
}

std::optional<std::string> option(const Options& options, std::string_view name) {
    const auto found = options.find(name);
    if (found == options.end()) {
        return std::nullopt;
    }
    return found->second;
}

azri::ai::Toolchain toolchain(const Options& options) {
    azri::ai::Toolchain tools = azri::ai::default_toolchain();
    if (const std::optional<std::string> path = option(options, "--azri")) {
        tools.azri = azri::ai::utf8_path(*path);
    }
    if (const std::optional<std::string> path = option(options, "--cxx")) {
        tools.cxx = azri::ai::utf8_path(*path);
    }
    if (const std::optional<std::string> path = option(options, "--python")) {
        tools.python = azri::ai::utf8_path(*path);
    }
    return tools;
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
    std::filesystem::path inferred_reference;  // azri-inferred; only read when it is scheduled
    std::vector<std::string> models;  // empty: both models
    std::vector<azri::ai::Arm> arms;  // empty: all four arms
    std::vector<std::string> tasks;   // empty: every task
    std::vector<std::string> chains;  // --chains: chain ids or `all`; empty: run tasks
    std::size_t jobs = 1;
    azri::ai::RunSettings settings;
};

// `--keep` is a flag; every other option is a `--name value` pair.
std::optional<std::string> run_options(std::span<const std::string_view> args,
                                       RunRequest& request, Options& options) {
    constexpr std::array<std::string_view, 14> allowed{
        "--label", "--claude",  "--opencode",    "--models", "--arms", "--tasks", "--seed",
        "--jobs",  "--results", "--transcripts", "--work",   "--root", "--chains", "--reference"};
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

// --models, --arms, --tasks, --seed and --jobs.
std::optional<std::string> run_lists(const Options& options, RunRequest& request) {
    for (const auto& [name, list] : {std::pair{std::string_view("--models"), &request.models},
                                     std::pair{std::string_view("--tasks"), &request.tasks},
                                     std::pair{std::string_view("--chains"), &request.chains}}) {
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
            const std::optional<azri::ai::Arm> arm = azri::ai::parse_arm(name);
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
    request.inferred_reference =
        azri::ai::utf8_path(source + "/Docs/reference/azri-compact-inferred.md");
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

// What runs.jsonl already records (the keys, and the steps of chain units). A torn
// last line is cut off, so the next append starts on a fresh line; nullopt (with the
// reason on stderr) when runs.jsonl is unusable.
std::optional<azri::ai::RecordedRuns> read_results(const std::filesystem::path& results) {
    const std::string shown = azri::ai::display_path(results);
    std::error_code error;
    std::string text;
    if (std::filesystem::exists(results, error)) {
        const std::optional<std::string> bytes = read_file(results);
        if (!bytes) {
            std::cerr << "invalid " << shown << ": cannot read the file\n";
            return std::nullopt;
        }
        text = *bytes;
    }
    azri::ai::RecordedRuns recorded = azri::ai::read_recorded(text);
    for (const std::string& line : recorded.errors) {
        std::cerr << "invalid " << shown << ": " << line << '\n';
    }
    if (!recorded.errors.empty()) {
        return std::nullopt;
    }
    if (recorded.torn_line) {
        std::cerr << "note " << shown << ": line " << *recorded.torn_line
                  << " has no final LF (an interrupted append) and is run again\n";
        std::filesystem::resize_file(results, recorded.keep_bytes, error);
        if (error) {
            std::cerr << "invalid " << shown << ": cannot cut the torn line: " << error.message()
                      << '\n';
            return std::nullopt;
        }
    }
    if (results.has_parent_path()) {
        std::filesystem::create_directories(results.parent_path(), error);
    }
    return recorded;
}

std::string progress_line(const azri::ai::RunRecord& record) {
    const azri::ai::RunTotals totals = azri::ai::run_totals(record);
    std::array<char, 64> seconds{};
    const int length = std::snprintf(seconds.data(), seconds.size(), "%.1f", record.seconds);
    const auto flag = [](bool value) { return std::string(value ? "true" : "false"); };
    return std::to_string(record.order) + " " + record.key + " " + record.status +
           " first_pass=" + flag(totals.first_pass) + " green=" + flag(totals.green) +
           " rounds=" + std::to_string(totals.repair_rounds) +
           " tokens=" + std::to_string(totals.tokens_total) + " " +
           std::string(seconds.data(), length > 0 ? static_cast<std::size_t>(length) : 0U) + "s\n";
}

// Every record a unit finishes goes to `emit`: appended to runs.jsonl at once and
// announced by its progress line, so a unit with several steps is recorded step by step.
using Emit = std::function<void(const azri::ai::RunRecord&)>;
// Does unit `index`; the reason it stopped early (printed as an `invalid` line and
// the exit code 1), or nullopt.
using UnitWork = std::function<std::optional<std::string>(std::size_t index, const Emit& emit)>;

// Runs `count` units on `jobs` threads; the appends and the progress lines are serialized.
bool run_all(std::size_t count, const std::filesystem::path& results, std::size_t jobs,
             const UnitWork& unit) {
    std::ofstream file(results, std::ios::binary | std::ios::app);
    if (!file) {
        std::cerr << "invalid " << azri::ai::display_path(results) << ": cannot open for appending\n";
        return false;
    }
    std::mutex mutex;
    bool ok = true;
    std::atomic<std::size_t> next{0};
    const Emit emit = [&](const azri::ai::RunRecord& record) {
        const std::string line = azri::ai::record_json(record) + "\n";
        const std::lock_guard<std::mutex> lock(mutex);
        file.write(line.data(), static_cast<std::streamsize>(line.size()));
        file.flush();
        if (!file) {
            ok = false;
            std::cerr << "invalid " << azri::ai::display_path(results) << ": cannot append "
                      << record.key << '\n';
        }
        std::cout << progress_line(record) << std::flush;
    };
    const auto work = [&] {
        for (std::size_t index = next.fetch_add(1); index < count; index = next.fetch_add(1)) {
            if (const std::optional<std::string> reason = unit(index, emit)) {
                const std::lock_guard<std::mutex> lock(mutex);
                ok = false;
                std::cerr << "invalid " << *reason << '\n';
            }
        }
    };
    {
        const std::size_t threads = std::min(jobs, count);
        std::vector<std::jthread> helpers;
        for (std::size_t helper = 1; helper < threads; ++helper) {
            helpers.emplace_back(work);
        }
        work();
    }  // the helpers join here
    return ok;
}

// One run per pending (model, arm, task).
bool run_tasks(const azri::ai::Corpus& corpus, const std::vector<azri::ai::Planned>& pending,
               const RunRequest& request) {
    return run_all(pending.size(), request.results, request.jobs,
                   [&](std::size_t index, const Emit& emit) -> std::optional<std::string> {
                       const azri::ai::Planned& run = pending[index];
                       emit(azri::ai::run_one(corpus, *find_task(corpus, run.task), run,
                                              request.settings));
                       return std::nullopt;
                   });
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
    return run_all(pending.size(), request.results, request.jobs,
                   [&](std::size_t index, const Emit& emit) -> std::optional<std::string> {
                       const azri::ai::PendingChain& unit = pending[index];
                       const std::optional<std::string> reason =
                           azri::ai::run_chain_unit(unit, request.settings, run_step, emit);
                       if (!reason) {
                           return std::nullopt;
                       }
                       return unit.unit.key + ": " + *reason;
                   });
}

// A path with a directory part becomes absolute (claude runs in the workspace);
// a bare name stays a PATH lookup.
void make_absolute(std::filesystem::path& path) {
    std::error_code ignored;
    if (path.has_parent_path()) {
        path = std::filesystem::absolute(path, ignored);
    }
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
// unusable or an append failed; 2 for a usage error, which includes a reference file
// that cannot be read. With `--chains` the scheduled runs are chain units
// (bench/ai/chain_run.hpp).
int run(std::span<const std::string_view> args) {
    RunRequest request;
    if (const std::optional<std::string> reason = parse_run(args, request)) {
        return usage_error(*reason);
    }
    std::vector<std::string> errors;
    const std::optional<azri::ai::Corpus> corpus = azri::ai::load_corpus(request.root, &errors);
    for (const std::string& error : errors) {
        std::cerr << "invalid " << error << '\n';
    }
    if (!corpus) {
        std::cerr << "invalid " << azri::ai::display_path(request.root)
                  << ": needs the directories projects/ and tasks/\n";
        return 1;
    }
    if (!errors.empty()) {
        return 1;
    }
    const bool chain_mode = !request.chains.empty();
    std::vector<azri::ai::Chain> chains;
    std::vector<std::string> names;  // the task ids, or with --chains the chain ids
    if (chain_mode) {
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
    // azri-compact and azri-inferred read their own reference files; --reference is the
    // reference of every other AZRI arm.
    const auto uses_reference = [](azri::ai::Arm arm) {
        return azri::ai::is_azri_arm(arm) && arm != azri::ai::Arm::azri_compact &&
               arm != azri::ai::Arm::azri_inferred;
    };
    if (std::any_of(arms.begin(), arms.end(), uses_reference)) {
        const std::optional<std::string> reference = azri::ai::read_corpus_text(request.reference);
        if (!reference) {
            return usage_error("cannot read " + azri::ai::display_path(request.reference) +
                               ", the reference of the azri-text, azri-mcp and azri-skel arms");
        }
        settings.reference = *reference;
    }
    // Each own reference is read only when its arm is requested.
    const std::array<std::tuple<azri::ai::Arm, const std::filesystem::path*, std::string*>, 2>
        own_references{{{azri::ai::Arm::azri_compact, &request.compact_reference,
                         &settings.compact_reference},
                        {azri::ai::Arm::azri_inferred, &request.inferred_reference,
                         &settings.inferred_reference}}};
    for (const auto& [arm, path, text] : own_references) {
        if (std::find(arms.begin(), arms.end(), arm) == arms.end()) {
            continue;
        }
        const std::optional<std::string> read = azri::ai::read_corpus_text(*path);
        if (!read) {
            return usage_error("cannot read " + azri::ai::display_path(*path) +
                               ", the reference of the " + std::string(azri::ai::arm_name(arm)) +
                               " arm");
        }
        *text = *read;
    }
    for (std::filesystem::path* path :
         {&settings.claude, &settings.opencode, &settings.tools.azri, &settings.tools.cxx,
          &settings.tools.python, &settings.work, &settings.transcripts}) {
        make_absolute(*path);
    }
    // A unit whose project lacks its arm's language is skipped; the others keep their order.
    const azri::ai::LanguagePlan plan = azri::ai::plan_languages(
        azri::ai::schedule(models, arms, names, settings.seed), *corpus, chains);
    for (const std::string& line : plan.skipped) {
        std::cout << line << '\n';
    }
    const std::vector<azri::ai::Planned>& planned = plan.kept;
    const std::optional<azri::ai::RecordedRuns> recorded = read_results(request.results);
    if (!recorded) {
        return 1;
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
    return usage_error("unknown command '" + std::string(command) + "'");
}
