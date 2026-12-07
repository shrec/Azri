// The validate and test subcommands of azri_ai_bench (commands.hpp).

#include "commands.hpp"

#include <array>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "cases.hpp"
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

std::string failed_names(const std::vector<CaseResult>& results) {
    std::string names;
    for (const CaseResult& result : results) {
        if (!result.passed) {
            names += names.empty() ? "" : ", ";
            names += result.name;
        }
    }
    return names;
}

std::string lang_dir(Lang lang) {
    return std::string(lang_name(lang));
}

class Validator {
public:
    Validator(const ValidateOptions& options, std::ostream& out) : options_(options), out_(out) {}

    std::size_t failures() const { return failures_; }

    void report(const std::string& line) {
        out_ << "invalid " << line << '\n';
        ++failures_;
    }
    void report(const fs::path& path, const std::string& reason) {
        report(display_path(path) + ": " + reason);
    }

    void check_project(const Project& project);
    void check_task(const Corpus& corpus, const Task& task);

private:
    BuildResult prepare(Lang lang, std::string_view source, const fs::path& dir);
    void check_base(const Task& task, Lang lang);
    void check_reference(const Corpus& corpus, const Task& task, Lang lang);
    std::vector<CaseResult> run(Lang lang, const fs::path& dir, const std::vector<Case>& cases) {
        return run_cases(lang, dir, cases, options_.tools, options_.scratch / "cases");
    }

    const ValidateOptions& options_;
    std::ostream& out_;
    std::size_t failures_ = 0;
    std::map<std::string, fs::path> built_bases_;  // "<project>/<lang>" -> its built program
};

// Writes `source` into the fresh directory `dir` and builds it there, so no
// build product ever lands in the corpus.
BuildResult Validator::prepare(Lang lang, std::string_view source, const fs::path& dir) {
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

// Gate 1: the three programs build, pass cases.json and have a valid size.
void Validator::check_project(const Project& project) {
    const fs::path cases_path = project.dir / "cases.json";
    const std::optional<std::string> cases_text = read_corpus_text(cases_path);
    std::string error = "cannot read";
    std::optional<std::vector<Case>> cases;
    if (cases_text) {
        cases = parse_cases(*cases_text, &error);
    }
    if (!cases) {
        report(cases_path, error);
        return;
    }
    for (const Lang lang : all_langs) {
        const fs::path program = project.dir / std::string(source_name(lang));
        const std::optional<std::string> source = read_corpus_text(program);
        if (!source) {
            report(program, "cannot read");
            continue;
        }
        const std::size_t lines = count_lines(*source);
        if (lines < options_.min_lines || lines > max_program_lines) {
            report(program, "has " + std::to_string(lines) + " lines, not between " +
                                std::to_string(options_.min_lines) + " and " +
                                std::to_string(max_program_lines));
        }
        const fs::path dir = options_.scratch / "projects" / utf8_path(project.name) / lang_dir(lang);
        const BuildResult built = prepare(lang, *source, dir);
        if (!built.ok) {
            report(program, "does not build: " + first_line(built.output));
            continue;
        }
        built_bases_[project.name + "/" + lang_dir(lang)] = dir;
        const std::vector<CaseResult> results = run(lang, dir, *cases);
        if (!all_passed(results)) {
            report(program, "fails cases.json cases: " + failed_names(results));
        }
    }
}

// Gate 4, first half: the base program fails at least one hidden case.
void Validator::check_base(const Task& task, Lang lang) {
    const auto found = built_bases_.find(task.project.value_or("") + "/" + lang_dir(lang));
    if (found == built_bases_.end()) {
        return;  // a base that does not build fails every case (reported with its project)
    }
    if (all_passed(run(lang, found->second, task.hidden))) {
        report(task.dir, "the base " + lang_dir(lang) + " program already passes every hidden case");
    }
}

// Gate 4, second half, and gate 5: the reference builds and passes every hidden case.
void Validator::check_reference(const Corpus& corpus, const Task& task, Lang lang) {
    std::string error;
    const std::optional<std::string> source = reference_source(corpus, task, lang, &error);
    if (!source) {
        report(error);
        return;
    }
    const std::string suffix = task.kind == "brownfield" ? ".edits" : "";
    const fs::path reference = task.dir / "ref" / (std::string(source_name(lang)) + suffix);
    const fs::path dir = options_.scratch / "tasks" / utf8_path(task.id) / lang_dir(lang);
    const BuildResult built = prepare(lang, *source, dir);
    if (!built.ok) {
        report(reference, "the reference does not build: " + first_line(built.output));
    } else {
        const std::vector<CaseResult> results = run(lang, dir, task.hidden);
        if (!all_passed(results)) {
            report(reference, "the reference fails hidden cases: " + failed_names(results));
        }
    }
    std::error_code ignored;
    fs::remove_all(dir, ignored);
}

void Validator::check_task(const Corpus& corpus, const Task& task) {
    for (const Lang lang : all_langs) {
        if (task.kind == "brownfield") {
            check_base(task, lang);
        }
        check_reference(corpus, task, lang);
    }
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

int validate_command(const ValidateOptions& options, std::ostream& out) {
    if (options.tools.python.empty()) {
        out << "python3 not found\n";
        return 1;
    }
    std::error_code ignored;
    fs::remove_all(options.scratch, ignored);
    Validator validator(options, out);
    std::vector<std::string> errors;
    const std::optional<Corpus> corpus = load_corpus(options.root, &errors);
    for (const std::string& error : errors) {
        validator.report(error);
    }
    std::size_t valid_tasks = 0;
    if (corpus) {
        for (const Project& project : corpus->projects) {
            validator.check_project(project);
        }
        for (const Task& task : corpus->tasks) {
            const std::size_t before = validator.failures();
            validator.check_task(*corpus, task);
            valid_tasks += validator.failures() == before ? 1 : 0;
        }
        if (valid_tasks < options.min_tasks) {
            validator.report(options.root / "tasks",
                             std::to_string(valid_tasks) + " valid tasks, fewer than --min-tasks " +
                                 std::to_string(options.min_tasks));
        }
    }
    fs::remove_all(options.scratch, ignored);
    if (!corpus || validator.failures() > 0) {
        return 1;
    }
    out << corpus->projects.size() << " projects, " << valid_tasks << " tasks valid\n";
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
