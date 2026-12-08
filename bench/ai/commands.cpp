// The validate and test subcommands of azri_ai_bench (commands.hpp).

#include "commands.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cstddef>
#include <exception>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "cases.hpp"
#include "chains.hpp"
#include "edits.hpp"
#include "files.hpp"
#include "process.hpp"
#include "tasks.hpp"

namespace azri::ai {

namespace fs = std::filesystem;

namespace {

constexpr std::size_t max_program_lines = 2000;
constexpr std::size_t build_output_limit = 8000;
constexpr std::size_t stdout_limit = 2000;
constexpr std::size_t reason_limit = 200;
constexpr std::array<Lang, 3> all_langs{Lang::azri, Lang::python, Lang::cpp};

// The first non-empty line of a build output, for a one-line reason.
std::string first_line(std::string_view text) {
    std::size_t begin = 0;
    while (begin < text.size()) {
        std::size_t end = text.find('\n', begin);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        std::string_view line = text.substr(begin, end - begin);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        if (!line.empty()) {
            return cut(line, reason_limit);
        }
        begin = end + 1;
    }
    return "no output";
}

bool all_passed(const std::vector<CaseResult>& results) {
    for (const CaseResult& result : results) {
        if (!result.passed) {
            return false;
        }
    }
    return true;
}

// "<name> (<reason>)" for every failed case, in case order, joined by ", ".
std::string failed_names(const std::vector<CaseResult>& results) {
    std::string names;
    for (const CaseResult& result : results) {
        if (!result.passed) {
            names += names.empty() ? "" : ", ";
            names += result.name + " (" + result.reason + ")";
        }
    }
    return names;
}

std::string lang_dir(Lang lang) {
    return std::string(lang_name(lang));
}

// The worker count validate uses when ValidateOptions::jobs is 0: the core
// count minus a quarter of it, so 25% of the cores stay free as headroom for the
// rest of the machine (an interactive server, the build that runs the gate). At
// least 1, and 1 when the core count is unknown.
std::size_t derived_validate_jobs() {
    const std::size_t cores = std::thread::hardware_concurrency();
    if (cores == 0) {
        return 1;
    }
    return std::max<std::size_t>(1, cores - cores / 4);
}

// Calls work(0), ..., work(count - 1), each exactly once, on at most `jobs`
// threads; the calling thread is one of them. Every index writes only its own
// state, so the outcome does not depend on `jobs`. An exception is held until
// every thread has joined; then the one of the lowest index is rethrown.
template <typename Work>
void run_parallel(std::size_t count, std::size_t jobs, const Work& work) {
    std::vector<std::exception_ptr> errors(count);
    std::atomic<std::size_t> next{0};
    const auto drain = [&work, &errors, &next, count] {
        for (std::size_t index = next.fetch_add(1); index < count; index = next.fetch_add(1)) {
            try {
                work(index);
            } catch (...) {
                errors[index] = std::current_exception();
            }
        }
    };
    {
        const std::size_t threads = std::min(std::max<std::size_t>(jobs, 1), count);
        std::vector<std::jthread> helpers;
        helpers.reserve(threads);
        for (std::size_t helper = 1; helper < threads; ++helper) {
            helpers.emplace_back(drain);
        }
        drain();
    }  // the helpers join here
    for (const std::exception_ptr& error : errors) {
        if (error) {
            std::rethrow_exception(error);
        }
    }
}

// The `invalid` lines of one unit of work, kept apart so that units can run
// concurrently and still print in the sequential order.
class Report {
public:
    void add(const std::string& line) { lines_.push_back("invalid " + line + "\n"); }
    void add(const fs::path& path, const std::string& reason) {
        add(display_path(path) + ": " + reason);
    }
    void append(const Report& other) {
        lines_.insert(lines_.end(), other.lines_.begin(), other.lines_.end());
    }
    bool empty() const { return lines_.empty(); }
    void print(std::ostream& out) const {
        for (const std::string& line : lines_) {
            out << line;
        }
    }

private:
    std::vector<std::string> lines_;
};

// A phase 1 unit: one program of one project. `cases` is null for a project
// whose cases.json is unusable; such a unit only carries that report. A shard
// also builds the bases of projects it does not own (`owned` false): those units
// stop after the build and never report.
struct ProjectUnit {
    const Project* project = nullptr;
    Lang lang = Lang::azri;
    const std::vector<Case>* cases = nullptr;
    bool owned = true;
    Report report;
    std::optional<fs::path> built;  // the directory of the built program
};

// A phase 2 unit: one task in one language.
struct TaskUnit {
    const Task* task = nullptr;
    Lang lang = Lang::azri;
    Report report;
};

// What phase 3 learns about state_k (k = index + 1) and step k of a chain in one
// language. The slot after the last state belongs to a step whose edits do not
// apply: it only carries that step's no-op check.
struct StepCheck {
    fs::path dir;                         // where state_k is built
    std::optional<std::string> size;      // state_k is over its line limit
    bool built = false;                   // state_k built
    std::string build_reason;             // the first build line when it did not
    std::optional<std::string> no_op;     // state_{k-1} already passes step k's hidden cases
    std::optional<std::string> failing;   // the failing hidden cases of state_k
};

// A phase 3 unit: one chain in one language. Its texts are computed in order; its
// builds and case runs are jobs of their own (check_chains).
struct ChainUnit {
    const Chain* chain = nullptr;
    Lang lang = Lang::azri;
    Report report;                         // only a program that cannot be read
    std::vector<std::string> texts;        // state_1..state_m, m <= the step count
    std::optional<std::string> apply_error;  // the edits of step m + 1 do not apply
    std::vector<StepCheck> steps;          // m slots, one more with an apply_error
};

// One job of phase 3: a build of state_{step+1}, or a no-op check or a reference
// check of step step + 1. Addressed by index, so the vectors never move under it.
struct ChainJob {
    std::size_t unit = 0;
    std::size_t step = 0;
    bool no_op = false;
};

// Where a unit runs its cases: next to its own build directory, never shared.
fs::path cases_dir(const fs::path& home, Lang lang) {
    return home / ("cases-" + lang_dir(lang));
}

class Validator {
public:
    // `options.scratch` is this run's own directory (validate_scratch).
    Validator(const ValidateOptions& options, std::size_t jobs) : options_(options), jobs_(jobs) {}

    void check_projects(const Corpus& corpus, Report& out);
    std::size_t check_tasks(const Corpus& corpus, Report& out) const;
    std::size_t check_chains(const std::vector<Chain>& chains, Report& out) const;
    // How many of `total` projects or tasks (in corpus order) this run owns: all of
    // them, or with a shard the ones whose index is K - 1 modulo N.
    std::size_t owned_count(std::size_t total) const {
        std::size_t count = 0;
        for (std::size_t index = 0; index < total; ++index) {
            count += owns(index) ? 1 : 0;
        }
        return count;
    }

private:
    bool owns(std::size_t index) const {
        return !options_.shard || index % options_.shard->count == options_.shard->index - 1;
    }
    std::set<std::string> needed_bases(const Corpus& corpus) const;
    BuildResult prepare(Lang lang, std::string_view source, const fs::path& dir) const;
    void check_program(ProjectUnit& unit) const;
    void check_task(const Corpus& corpus, TaskUnit& unit) const;
    void compute_states(ChainUnit& unit) const;
    void build_state(ChainUnit& unit, std::size_t step) const;
    void check_no_op(ChainUnit& unit, std::size_t step) const;
    void check_state(ChainUnit& unit, std::size_t step) const;
    void check_base(const Task& task, Lang lang, const fs::path& cases, Report& report) const;
    void check_reference(const Corpus& corpus, const Task& task, Lang lang, const fs::path& cases,
                         Report& report) const;
    std::vector<CaseResult> run(Lang lang, const fs::path& dir, const std::vector<Case>& cases,
                                const fs::path& scratch) const {
        return run_cases(lang, dir, cases, options_.tools, scratch);
    }
    fs::path project_home(const Project& project) const {
        return options_.scratch / "projects" / utf8_path(project.name);
    }
    fs::path task_home(const Task& task) const {
        return options_.scratch / "tasks" / utf8_path(task.id);
    }
    fs::path chain_home(const Chain& chain) const {
        return options_.scratch / "chains" / utf8_path(chain.id);
    }

    const ValidateOptions& options_;
    std::size_t jobs_;
    // "<project>/<lang>" -> its built program; filled after phase 1, read-only in phase 2.
    std::map<std::string, fs::path> built_bases_;
};

// Writes `source` into the fresh directory `dir` and builds it there, so no
// build product ever lands in the corpus.
BuildResult Validator::prepare(Lang lang, std::string_view source, const fs::path& dir) const {
    std::error_code ignored;
    fs::remove_all(dir, ignored);
    fs::create_directories(dir, ignored);
    const fs::path program = dir / std::string(source_name(lang));
    if (!write_file(program, source)) {
        BuildResult failed;
        failed.output = "cannot write " + display_path(program);
        return failed;
    }
    return build(lang, dir, options_.tools);
}

// The "<project>/<lang>" bases the brownfield tasks this shard owns run in phase 2.
std::set<std::string> Validator::needed_bases(const Corpus& corpus) const {
    std::set<std::string> keys;
    for (std::size_t index = 0; index < corpus.tasks.size(); ++index) {
        const Task& task = corpus.tasks[index];
        if (task.kind == "brownfield" && owns(index)) {
            for (const Lang lang : all_langs) {
                keys.insert(task.project.value_or("") + "/" + lang_dir(lang));
            }
        }
    }
    return keys;
}

// Phase 1, gate 1: one unit per project and language. cases.json is read first,
// sequentially, so a project whose cases are unusable reports once. Each
// project's scratch directory is created here, before any unit runs, so
// concurrent units only ever create their own leaf directories. A shard runs the
// projects it owns, and builds (without a report or a cases.json run) the bases
// that the tasks it owns need: the owning shard reports those.
void Validator::check_projects(const Corpus& corpus, Report& out) {
    const std::set<std::string> needed = needed_bases(corpus);
    std::vector<std::vector<Case>> cases(corpus.projects.size());
    std::vector<ProjectUnit> units;
    for (std::size_t index = 0; index < corpus.projects.size(); ++index) {
        const Project& project = corpus.projects[index];
        const bool owned = owns(index);
        const fs::path cases_path = project.dir / "cases.json";
        const std::optional<std::string> cases_text = read_corpus_text(cases_path);
        std::string error = "cannot read";
        std::optional<std::vector<Case>> parsed;
        if (cases_text) {
            parsed = parse_cases(*cases_text, &error);
        }
        if (!parsed) {
            if (owned) {
                ProjectUnit unit;
                unit.project = &project;
                unit.report.add(cases_path, error);
                units.push_back(std::move(unit));
            }
            continue;
        }
        cases[index] = std::move(*parsed);
        std::error_code ignored;
        fs::create_directories(project_home(project), ignored);
        for (const Lang lang : all_langs) {
            if (!owned && !needed.contains(project.name + "/" + lang_dir(lang))) {
                continue;
            }
            ProjectUnit unit;
            unit.project = &project;
            unit.lang = lang;
            unit.cases = &cases[index];
            unit.owned = owned;
            units.push_back(std::move(unit));
        }
    }
    run_parallel(units.size(), jobs_,
                 [this, &units](std::size_t index) { check_program(units[index]); });
    for (const ProjectUnit& unit : units) {
        if (unit.owned) {
            out.append(unit.report);
        }
        if (unit.built) {
            built_bases_[unit.project->name + "/" + lang_dir(unit.lang)] = *unit.built;
        }
    }
}

// Gate 1 for one program: it has a valid size, builds and passes cases.json.
void Validator::check_program(ProjectUnit& unit) const {
    if (unit.cases == nullptr) {
        return;  // the unit only carries its project's cases.json report
    }
    const Lang lang = unit.lang;
    const fs::path program = unit.project->dir / std::string(source_name(lang));
    const std::optional<std::string> source = read_corpus_text(program);
    if (!source) {
        unit.report.add(program, "cannot read");
        return;
    }
    const std::size_t lines = count_lines(*source);
    if (lines < options_.min_lines || lines > max_program_lines) {
        unit.report.add(program, "has " + std::to_string(lines) + " lines, not between " +
                                     std::to_string(options_.min_lines) + " and " +
                                     std::to_string(max_program_lines));
    }
    const fs::path home = project_home(*unit.project);
    const fs::path dir = home / lang_dir(lang);
    const BuildResult built = prepare(lang, *source, dir);
    if (!built.ok) {
        unit.report.add(program, "does not build: " + first_line(built.output));
        return;
    }
    unit.built = dir;
    if (!unit.owned) {
        return;  // a base built only for the tasks of this shard; its project reports it
    }
    const std::vector<CaseResult> results = run(lang, dir, *unit.cases, cases_dir(home, lang));
    if (!all_passed(results)) {
        unit.report.add(program, "fails cases.json cases: " + failed_names(results));
    }
}

// Gate 4, first half: the base program fails at least one hidden case. Bases are
// only read here, so units of different tasks may run the same base at once,
// each in its own case directories.
void Validator::check_base(const Task& task, Lang lang, const fs::path& cases,
                           Report& report) const {
    const auto found = built_bases_.find(task.project.value_or("") + "/" + lang_dir(lang));
    if (found == built_bases_.end()) {
        return;  // a base that does not build fails every case (reported with its project)
    }
    if (all_passed(run(lang, found->second, task.hidden, cases))) {
        report.add(task.dir,
                   "the base " + lang_dir(lang) + " program already passes every hidden case");
    }
}

// Gate 4, second half, and gate 5: the reference builds and passes every hidden case.
void Validator::check_reference(const Corpus& corpus, const Task& task, Lang lang,
                                const fs::path& cases, Report& report) const {
    std::string error;
    const std::optional<std::string> source = reference_source(corpus, task, lang, &error);
    if (!source) {
        report.add(error);
        return;
    }
    const std::string suffix = task.kind == "brownfield" ? ".edits" : "";
    const fs::path reference = task.dir / "ref" / (std::string(source_name(lang)) + suffix);
    const fs::path dir = task_home(task) / lang_dir(lang);
    const BuildResult built = prepare(lang, *source, dir);
    if (!built.ok) {
        report.add(reference, "the reference does not build: " + first_line(built.output));
    } else {
        const std::vector<CaseResult> results = run(lang, dir, task.hidden, cases);
        if (!all_passed(results)) {
            report.add(reference, "the reference fails hidden cases: " + failed_names(results));
        }
    }
    std::error_code ignored;
    fs::remove_all(dir, ignored);
}

void Validator::check_task(const Corpus& corpus, TaskUnit& unit) const {
    const fs::path cases = cases_dir(task_home(*unit.task), unit.lang);
    if (unit.task->kind == "brownfield") {
        check_base(*unit.task, unit.lang, cases, unit.report);
    }
    check_reference(corpus, *unit.task, unit.lang, cases, unit.report);
}

// Phase 2, gates 4 and 5: one unit per task and language. It runs only after
// phase 1 has finished, because the base checks run the bases phase 1 built. A
// task is valid when none of its units reported. A shard runs the tasks it owns.
// Returns the valid task count.
std::size_t Validator::check_tasks(const Corpus& corpus, Report& out) const {
    std::vector<TaskUnit> units;
    units.reserve(corpus.tasks.size() * all_langs.size());
    for (std::size_t index = 0; index < corpus.tasks.size(); ++index) {
        if (!owns(index)) {
            continue;
        }
        const Task& task = corpus.tasks[index];
        std::error_code ignored;
        fs::create_directories(task_home(task), ignored);
        for (const Lang lang : all_langs) {
            TaskUnit unit;
            unit.task = &task;
            unit.lang = lang;
            units.push_back(std::move(unit));
        }
    }
    run_parallel(units.size(), jobs_, [this, &corpus, &units](std::size_t index) {
        check_task(corpus, units[index]);
    });
    std::size_t valid_tasks = 0;
    for (std::size_t first = 0; first < units.size(); first += all_langs.size()) {
        bool valid = true;
        for (std::size_t index = first; index < first + all_langs.size(); ++index) {
            out.append(units[index].report);
            valid = valid && units[index].report.empty();
        }
        valid_tasks += valid ? 1 : 0;
    }
    return valid_tasks;
}

// The gate 9 line of a state that is over its line limit: the AZRI limit
// (ValidateOptions::max_azri_lines) first, then the project limit of every language.
std::optional<std::string> state_size_reason(Lang lang, std::size_t step, std::string_view text,
                                             std::size_t azri_limit) {
    const std::size_t lines = count_lines(text);
    const std::size_t limit = lang == Lang::azri && lines > azri_limit ? azri_limit : max_program_lines;
    if (lines <= limit) {
        return std::nullopt;
    }
    return "state_" + std::to_string(step + 1) + " " + std::string(source_name(lang)) + " has " +
           std::to_string(lines) + " lines, more than " + std::to_string(limit);
}

// Every job has its own cases directory: state_k is run by the reference job of
// step k and by the no-op job of step k + 1, possibly at the same time.
fs::path step_cases(const fs::path& home, Lang lang, std::size_t step, std::string_view job) {
    return home / ("cases-" + lang_dir(lang) + "-" + std::to_string(step + 1) + "-" +
                   std::string(job));
}

// Phase 3a for one chain in one language: the texts state_1..state_m, in order,
// because each is the one before it with a step's edits applied (cheap, no build).
// A step whose edit blocks do not apply has no state, so the steps after it are not
// checked in this language; the failing step keeps a slot for its no-op check.
void Validator::compute_states(ChainUnit& unit) const {
    const Chain& chain = *unit.chain;
    const fs::path program = chain.project_dir / std::string(source_name(unit.lang));
    std::optional<std::string> source = read_corpus_text(program);
    if (!source) {
        unit.report.add(program, "cannot read");
        return;
    }
    for (const ChainStep& step : chain.steps) {
        std::string reason;
        std::optional<std::string> next = apply_step(*source, step, unit.lang, &reason);
        if (!next) {
            unit.apply_error = reason;
            break;
        }
        source = std::move(next);
        unit.texts.push_back(*source);
    }
    unit.steps.resize(unit.texts.size() + (unit.apply_error ? 1 : 0));
    for (std::size_t index = 0; index < unit.texts.size(); ++index) {
        unit.steps[index].dir =
            chain_home(chain) / (lang_dir(unit.lang) + "-" + std::to_string(index + 1));
        unit.steps[index].size =
            state_size_reason(unit.lang, index, unit.texts[index], options_.max_azri_lines);
    }
}

// Phase 3b: builds state_{step+1} in its own directory.
void Validator::build_state(ChainUnit& unit, std::size_t step) const {
    StepCheck& check = unit.steps[step];
    const BuildResult built = prepare(unit.lang, unit.texts[step], check.dir);
    check.built = built.ok;
    if (!built.ok) {
        check.build_reason = first_line(built.output);
        std::error_code ignored;
        fs::remove_all(check.dir, ignored);
    }
}

// Phase 3c, the no-op check of step `step` + 1: state_{step} (the project base for
// the first step), when it built, fails at least one hidden case of the step.
void Validator::check_no_op(ChainUnit& unit, std::size_t step) const {
    std::optional<fs::path> before;
    if (step == 0) {
        const auto base = built_bases_.find(unit.chain->project + "/" + lang_dir(unit.lang));
        if (base != built_bases_.end()) {
            before = base->second;
        }
    } else if (unit.steps[step - 1].built) {
        before = unit.steps[step - 1].dir;
    }
    if (!before) {
        return;  // a state that does not build is reported with the step that made it
    }
    const std::vector<Case>& hidden = unit.chain->steps[step].task.hidden;
    const fs::path cases = step_cases(chain_home(*unit.chain), unit.lang, step, "noop");
    if (all_passed(run(unit.lang, *before, hidden, cases))) {
        unit.steps[step].no_op = "the step is a no-op: the " + lang_dir(unit.lang) +
                                 " state before it already passes every hidden case";
    }
}

// Phase 3c, the reference check of step `step` + 1: state_{step + 1}, when it
// built, passes every hidden case of the step.
void Validator::check_state(ChainUnit& unit, std::size_t step) const {
    StepCheck& check = unit.steps[step];
    if (!check.built) {
        return;
    }
    const std::vector<Case>& hidden = unit.chain->steps[step].task.hidden;
    const fs::path cases = step_cases(chain_home(*unit.chain), unit.lang, step, "ref");
    const std::vector<CaseResult> results = run(unit.lang, check.dir, hidden, cases);
    if (!all_passed(results)) {
        check.failing = failed_names(results);
    }
}

// The lines of one unit, per step in order: the no-op line, then the edit reason
// (the end of the unit) or the size line, then the build or the cases line.
void collect_chain_report(ChainUnit& unit) {
    for (std::size_t index = 0; index < unit.steps.size(); ++index) {
        const ChainStep& step = unit.chain->steps[index];
        const StepCheck& check = unit.steps[index];
        const fs::path edits = step.task.dir / "ref" / (std::string(source_name(unit.lang)) + ".edits");
        if (check.no_op) {
            unit.report.add(step.task.dir, *check.no_op);
        }
        if (index == unit.texts.size()) {
            unit.report.add(edits, *unit.apply_error);
            return;
        }
        if (check.size) {
            unit.report.add(edits, *check.size);
        }
        if (!check.built) {
            unit.report.add(edits, "the reference does not build: " + check.build_reason);
        } else if (check.failing) {
            unit.report.add(edits, "the reference fails hidden cases: " + *check.failing);
        }
    }
}

// Phase 3, gate 9, after the phases that build the project bases. Per chain and
// language the texts state_1..state_n are computed one after the other, because
// each is the one before it with a step's edits applied; that is cheap and builds
// nothing. Everything else is independent and runs on the worker pool: one build
// job per state_k, then, once all builds are done, one no-op job and one
// reference job per step (state_k is run by two jobs, so each job has its own
// cases directory). The lines are collected after the pool, per unit and step in
// the order of the sequential loop, so they do not depend on the worker count.
// Returns the number of chains that no unit reported on.
std::size_t Validator::check_chains(const std::vector<Chain>& chains, Report& out) const {
    std::vector<ChainUnit> units;
    units.reserve(chains.size() * all_langs.size());
    for (const Chain& chain : chains) {
        std::error_code ignored;
        fs::create_directories(chain_home(chain), ignored);
        for (const Lang lang : all_langs) {
            ChainUnit unit;
            unit.chain = &chain;
            unit.lang = lang;
            compute_states(unit);
            units.push_back(std::move(unit));
        }
    }
    std::vector<ChainJob> builds;
    std::vector<ChainJob> cases;
    for (std::size_t unit = 0; unit < units.size(); ++unit) {
        for (std::size_t step = 0; step < units[unit].steps.size(); ++step) {
            cases.push_back({unit, step, true});
            if (step < units[unit].texts.size()) {
                builds.push_back({unit, step, false});
                cases.push_back({unit, step, false});
            }
        }
    }
    run_parallel(builds.size(), jobs_, [this, &units, &builds](std::size_t index) {
        build_state(units[builds[index].unit], builds[index].step);
    });
    run_parallel(cases.size(), jobs_, [this, &units, &cases](std::size_t index) {
        const ChainJob& job = cases[index];
        if (job.no_op) {
            check_no_op(units[job.unit], job.step);
        } else {
            check_state(units[job.unit], job.step);
        }
    });
    std::size_t valid_chains = 0;
    for (std::size_t first = 0; first < units.size(); first += all_langs.size()) {
        bool valid = true;
        for (std::size_t index = first; index < first + all_langs.size(); ++index) {
            for (const StepCheck& check : units[index].steps) {
                std::error_code ignored;
                fs::remove_all(check.dir, ignored);
            }
            collect_chain_report(units[index]);
            out.append(units[index].report);
            valid = valid && units[index].report.empty();
        }
        valid_chains += valid ? 1 : 0;
    }
    return valid_chains;
}

// Prints at most `limit` bytes of `text`, ending with a LF when it is not empty.
void print_block(std::ostream& out, std::string_view text, std::size_t limit) {
    const std::string shown = cut(text, limit);
    out << shown;
    if (!shown.empty() && shown.back() != '\n') {
        out << '\n';
    }
}

}  // namespace

std::optional<ValidatePart> parse_validate_part(std::string_view text) {
    if (text == "tasks") {
        return ValidatePart::tasks;
    }
    if (text == "chains") {
        return ValidatePart::chains;
    }
    return std::nullopt;
}

// Every line is collected per unit and printed after all phases, in the order of
// the sequential loop (load errors of the corpus and of the chains, projects x
// languages, tasks x languages, chains x languages, base before reference), so
// the output is the same for every worker count. `--part tasks` runs phases 1
// and 2 (gates 1-6) and never loads the chains; `--part chains` runs phases 1 and
// 3 (gates 1 and 7-9) and does not apply --min-tasks. The errors of load_corpus
// are reported in every part: they belong to gates 1-3 (only shard 1 prints them).
// The run works in its own validate_scratch directory.
int validate_command(const ValidateOptions& options, std::ostream& out) {
    if (options.shard && (options.part != ValidatePart::tasks || options.min_tasks != 0)) {
        out << "--shard needs --part tasks and no --min-tasks\n";
        return 2;
    }
    if (options.tools.python.empty()) {
        out << "python3 not found\n";
        return 1;
    }
    const bool with_tasks = options.part != ValidatePart::chains;
    const bool with_chains = options.part != ValidatePart::tasks;
    ValidateOptions run = options;
    run.scratch = validate_scratch(options);
    std::error_code ignored;
    fs::remove_all(run.scratch, ignored);
    // Another run's closing fs::remove(options.scratch) can delete the empty parent
    // between the two mkdirs of create_directories. Each run removes it at most once
    // and only while it is empty, so a bounded retry ends with run.scratch present.
    for (int attempt = 0; attempt < 16 && !fs::is_directory(run.scratch); ++attempt) {
        fs::create_directories(run.scratch, ignored);
    }
    Report report;
    std::vector<std::string> errors;
    const std::optional<Corpus> corpus = load_corpus(options.root, &errors);
    std::vector<Chain> chains;
    if (corpus && with_chains) {
        chains = load_chains(options.root, *corpus, &errors);
    }
    for (const std::string& error : errors) {
        if (!options.shard || options.shard->index == 1) {
            report.add(error);
        }
    }
    std::size_t projects = 0;
    std::size_t valid_tasks = 0;
    std::size_t valid_chains = 0;
    if (corpus) {
        Validator validator(run, options.jobs == 0 ? derived_validate_jobs() : options.jobs);
        projects = validator.owned_count(corpus->projects.size());
        validator.check_projects(*corpus, report);
        if (with_tasks) {
            valid_tasks = validator.check_tasks(*corpus, report);
        }
        if (with_chains) {
            valid_chains = validator.check_chains(chains, report);
        }
        if (with_tasks && valid_tasks < options.min_tasks) {
            report.add(options.root / "tasks", std::to_string(valid_tasks) +
                                                   " valid tasks, fewer than --min-tasks " +
                                                   std::to_string(options.min_tasks));
        }
    }
    fs::remove_all(run.scratch, ignored);
    fs::remove(options.scratch, ignored);  // only when empty: another run may still use it
    report.print(out);
    if (!corpus || !report.empty()) {
        return 1;
    }
    if (options.shard) {
        out << "shard " << options.shard->index << '/' << options.shard->count << ": ";
    }
    out << projects << " projects, ";
    if (with_tasks) {
        out << valid_tasks << " tasks" << (with_chains ? ", " : "");
    }
    if (with_chains) {
        out << valid_chains << " chains";
    }
    out << " valid\n";
    return 0;
}

int test_command(const TestOptions& options, std::ostream& out) {
    std::error_code ignored;
    const fs::path dir = fs::absolute(options.dir, ignored);
    const std::optional<std::string> text = read_corpus_text(options.cases);
    std::string error = "cannot read";
    std::optional<std::vector<Case>> cases;
    if (text) {
        cases = parse_cases(*text, &error);
    }
    if (!cases) {
        out << "invalid " << display_path(options.cases) << ": " << error << '\n';
        return 2;
    }
    const BuildResult built = build(options.lang, dir, options.tools);
    if (!built.ok) {
        out << "build failed\n";
        print_block(out, built.output, build_output_limit);
        return 1;
    }
    const std::vector<CaseResult> results =
        run_cases(options.lang, dir, *cases, options.tools, dir / ".azri_ai_cases");
    std::size_t passed = 0;
    for (std::size_t index = 0; index < results.size(); ++index) {
        const CaseResult& result = results[index];
        const Case& expected = (*cases)[index];
        if (result.passed) {
            ++passed;
            out << "pass " << result.name << '\n';
            continue;
        }
        out << "fail " << result.name << '\n';
        out << "  expected exit " << expected.exit_code << ", got "
            << (result.timed_out ? std::string("a timeout after 10 s")
                                 : std::to_string(result.exit_code))
            << '\n';
        out << "  expected stdout:\n";
        print_block(out, expected.stdout_text, stdout_limit);
        out << "  actual stdout:\n";
        print_block(out, result.stdout_text, stdout_limit);
    }
    out << passed << '/' << results.size() << " passed\n";
    return passed == results.size() ? 0 : 1;
}

}  // namespace azri::ai
