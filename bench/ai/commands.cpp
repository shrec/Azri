// The validate and test subcommands of azri_ai_bench (commands.hpp).

#include "commands.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <exception>
#include <map>
#include <optional>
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
// whose cases.json is unusable; such a unit only carries that report.
struct ProjectUnit {
    const Project* project = nullptr;
    Lang lang = Lang::azri;
    const std::vector<Case>* cases = nullptr;
    Report report;
    std::optional<fs::path> built;  // the directory of the built program
};

// A phase 2 unit: one task in one language.
struct TaskUnit {
    const Task* task = nullptr;
    Lang lang = Lang::azri;
    Report report;
};

// A phase 3 unit: one chain in one language (its steps run in order inside it).
struct ChainUnit {
    const Chain* chain = nullptr;
    Lang lang = Lang::azri;
    Report report;
};

// Where a unit runs its cases: next to its own build directory, never shared.
fs::path cases_dir(const fs::path& home, Lang lang) {
    return home / ("cases-" + lang_dir(lang));
}

class Validator {
public:
    Validator(const ValidateOptions& options, std::size_t jobs) : options_(options), jobs_(jobs) {}

    void check_projects(const Corpus& corpus, Report& out);
    std::size_t check_tasks(const Corpus& corpus, Report& out) const;
    std::size_t check_chains(const std::vector<Chain>& chains, Report& out) const;

private:
    BuildResult prepare(Lang lang, std::string_view source, const fs::path& dir) const;
    void check_program(ProjectUnit& unit) const;
    void check_task(const Corpus& corpus, TaskUnit& unit) const;
    void check_chain(ChainUnit& unit) const;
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

// Phase 1, gate 1: one unit per project and language. cases.json is read first,
// sequentially, so a project whose cases are unusable reports once. Each
// project's scratch directory is created here, before any unit runs, so
// concurrent units only ever create their own leaf directories.
void Validator::check_projects(const Corpus& corpus, Report& out) {
    std::vector<std::vector<Case>> cases(corpus.projects.size());
    std::vector<ProjectUnit> units;
    for (std::size_t index = 0; index < corpus.projects.size(); ++index) {
        const Project& project = corpus.projects[index];
        const fs::path cases_path = project.dir / "cases.json";
        const std::optional<std::string> cases_text = read_corpus_text(cases_path);
        std::string error = "cannot read";
        std::optional<std::vector<Case>> parsed;
        if (cases_text) {
            parsed = parse_cases(*cases_text, &error);
        }
        if (!parsed) {
            ProjectUnit unit;
            unit.project = &project;
            unit.report.add(cases_path, error);
            units.push_back(std::move(unit));
            continue;
        }
        cases[index] = std::move(*parsed);
        std::error_code ignored;
        fs::create_directories(project_home(project), ignored);
        for (const Lang lang : all_langs) {
            ProjectUnit unit;
            unit.project = &project;
            unit.lang = lang;
            unit.cases = &cases[index];
            units.push_back(std::move(unit));
        }
    }
    run_parallel(units.size(), jobs_,
                 [this, &units](std::size_t index) { check_program(units[index]); });
    for (const ProjectUnit& unit : units) {
        out.append(unit.report);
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
// task is valid when none of its units reported. Returns the valid task count.
std::size_t Validator::check_tasks(const Corpus& corpus, Report& out) const {
    std::vector<TaskUnit> units;
    units.reserve(corpus.tasks.size() * all_langs.size());
    for (const Task& task : corpus.tasks) {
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

// Gate 9 for one chain in one language. The steps run in order, each on the state
// the one before it left; `before` is the built state_{k-1}, empty when it did not
// build (reported with the step that made it). A step whose edit blocks do not
// apply has no state_k, so the steps after it are not checked in this language.
void Validator::check_chain(ChainUnit& unit) const {
    const Chain& chain = *unit.chain;
    const Lang lang = unit.lang;
    const fs::path home = chain_home(chain);
    const fs::path cases = cases_dir(home, lang);
    const fs::path program = chain.project_dir / std::string(source_name(lang));
    std::optional<std::string> source = read_corpus_text(program);
    if (!source) {
        unit.report.add(program, "cannot read");
        return;
    }
    std::optional<fs::path> before;  // the built state_{k-1}
    bool owned = false;              // a build of this unit, not the shared project base
    const auto base = built_bases_.find(chain.project + "/" + lang_dir(lang));
    if (base != built_bases_.end()) {
        before = base->second;
    }
    const auto discard = [&before, &owned] {
        std::error_code ignored;
        if (owned && before) {
            fs::remove_all(*before, ignored);
        }
        before.reset();
        owned = false;
    };
    for (std::size_t index = 0; index < chain.steps.size(); ++index) {
        const ChainStep& step = chain.steps[index];
        if (before && all_passed(run(lang, *before, step.task.hidden, cases))) {
            unit.report.add(step.task.dir, "the step is a no-op: the " + lang_dir(lang) +
                                               " state before it already passes every hidden case");
        }
        discard();
        const fs::path edits = step.task.dir / "ref" / (std::string(source_name(lang)) + ".edits");
        std::string reason;
        std::optional<std::string> next = apply_step(*source, step, lang, &reason);
        if (!next) {
            unit.report.add(edits, reason);
            return;
        }
        source = std::move(next);
        const fs::path dir = home / (lang_dir(lang) + "-" + std::to_string(index + 1));
        const BuildResult built = prepare(lang, *source, dir);
        if (!built.ok) {
            unit.report.add(edits, "the reference does not build: " + first_line(built.output));
            std::error_code ignored;
            fs::remove_all(dir, ignored);
            continue;
        }
        const std::vector<CaseResult> results = run(lang, dir, step.task.hidden, cases);
        if (!all_passed(results)) {
            unit.report.add(edits, "the reference fails hidden cases: " + failed_names(results));
        }
        before = dir;
        owned = true;
    }
    discard();
}

// Phase 3, gate 9: one unit per chain and language, after the phases that build
// the project bases. The steps of one unit are sequential, because each needs the
// state before it. Returns the number of chains that no unit reported on.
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
            units.push_back(std::move(unit));
        }
    }
    run_parallel(units.size(), jobs_,
                 [this, &units](std::size_t index) { check_chain(units[index]); });
    std::size_t valid_chains = 0;
    for (std::size_t first = 0; first < units.size(); first += all_langs.size()) {
        bool valid = true;
        for (std::size_t index = first; index < first + all_langs.size(); ++index) {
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

// Every line is collected per unit and printed after all phases, in the order of
// the sequential loop (load errors of the corpus and of the chains, projects x
// languages, tasks x languages, chains x languages, base before reference), so
// the output is the same for every worker count.
int validate_command(const ValidateOptions& options, std::ostream& out) {
    if (options.tools.python.empty()) {
        out << "python3 not found\n";
        return 1;
    }
    std::error_code ignored;
    fs::remove_all(options.scratch, ignored);
    Report report;
    std::vector<std::string> errors;
    const std::optional<Corpus> corpus = load_corpus(options.root, &errors);
    std::vector<Chain> chains;
    if (corpus) {
        chains = load_chains(options.root, *corpus, &errors);
    }
    for (const std::string& error : errors) {
        report.add(error);
    }
    std::size_t valid_tasks = 0;
    std::size_t valid_chains = 0;
    if (corpus) {
        Validator validator(options, options.jobs == 0 ? derived_validate_jobs() : options.jobs);
        validator.check_projects(*corpus, report);
        valid_tasks = validator.check_tasks(*corpus, report);
        valid_chains = validator.check_chains(chains, report);
        if (valid_tasks < options.min_tasks) {
            report.add(options.root / "tasks", std::to_string(valid_tasks) +
                                                   " valid tasks, fewer than --min-tasks " +
                                                   std::to_string(options.min_tasks));
        }
    }
    fs::remove_all(options.scratch, ignored);
    report.print(out);
    if (!corpus || !report.empty()) {
        return 1;
    }
    out << corpus->projects.size() << " projects, " << valid_tasks << " tasks, " << valid_chains
        << " chains valid\n";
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
