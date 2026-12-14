// The task corpus (tasks.hpp).

#include "tasks.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string_view>
#include <system_error>
#include <utility>

#include "azri/json.hpp"
#include "edits.hpp"
#include "files.hpp"
#include "process.hpp"

namespace azri::ai {

namespace fs = std::filesystem;

namespace {

using azri::Json;

constexpr std::array<Lang, 3> all_langs{Lang::azri, Lang::python, Lang::cpp};

// Subdirectories of `dir` sorted by name; nullopt when `dir` is not a directory.
std::optional<std::vector<fs::path>> subdirectories(const fs::path& dir) {
    std::error_code error;
    if (!fs::is_directory(dir, error)) {
        return std::nullopt;
    }
    std::vector<fs::path> found;
    for (fs::directory_iterator it(dir, error); !error && it != fs::directory_iterator();
         it.increment(error)) {
        std::error_code kind;
        if (it->is_directory(kind)) {
            found.push_back(it->path());
        }
    }
    std::sort(found.begin(), found.end());
    return found;
}

bool is_file(const fs::path& path) {
    std::error_code error;
    return fs::is_regular_file(path, error);
}

std::optional<std::vector<Case>> load_cases(const fs::path& path, std::string* error) {
    const std::optional<std::string> text = read_corpus_text(path);
    if (!text) {
        *error = "cannot read";
        return std::nullopt;
    }
    return parse_cases(*text, error);
}

bool same_case(const Case& left, const Case& right) {
    auto left_files = left.files;
    auto right_files = right.files;
    std::sort(left_files.begin(), left_files.end());
    std::sort(right_files.begin(), right_files.end());
    return left.name == right.name && left.args == right.args && left_files == right_files &&
           left.stdout_text == right.stdout_text && left.exit_code == right.exit_code;
}

bool path_exists(const fs::path& path) {
    std::error_code error;
    return fs::exists(path, error);
}

// languages.json of the project directory `dir` into `langs`; all three languages
// without the file. A file that cannot be read or is malformed appends its one line
// to `errors` and gives false (fail closed: the project is invalid).
bool read_languages(const fs::path& dir, std::array<bool, 3>& langs,
                    std::vector<std::string>& errors) {
    const fs::path path = dir / "languages.json";
    if (!path_exists(path)) {
        return true;
    }
    const std::optional<std::string> text = read_corpus_text(path);
    std::optional<std::string> reason = std::string("cannot read");
    if (text) {
        reason = parse_languages(*text, langs);
    }
    if (reason) {
        errors.push_back(display_path(path) + ": " + *reason);
        return false;
    }
    return true;
}

// The paths at which a program, or a brownfield reference, of `lang` would be:
// <dir>/<file> and <dir>/<lang>.
std::array<fs::path, 2> lang_paths(const fs::path& dir, Lang lang, std::string_view suffix) {
    return {dir / (std::string(source_name(lang)) + std::string(suffix)),
            dir / std::string(lang_name(lang))};
}

// A project has no program in a language that languages.json does not list, in
// either form; each one found is reported.
void check_unlisted_program(const fs::path& dir, Lang lang, std::vector<std::string>& errors) {
    for (const fs::path& path : lang_paths(dir, lang, "")) {
        if (path_exists(path)) {
            errors.push_back(display_path(path) + ": " + std::string(lang_name(lang)) +
                             " is not listed in languages.json");
        }
    }
}

// A task or chain step has no reference (ref/main.<ext>.edits or ref/<lang>) in a
// language its project does not list; each one found is reported. True when none is.
bool no_unlisted_reference(const fs::path& ref, Lang lang, const Project& project,
                           std::vector<std::string>& errors) {
    bool none = true;
    for (const fs::path& path : lang_paths(ref, lang, ".edits")) {
        if (path_exists(path)) {
            errors.push_back(display_path(path) + ": " + std::string(lang_name(lang)) +
                             " is not a language of the project '" + project.name + "'");
            none = false;
        }
    }
    return none;
}

std::optional<Project> load_project(const fs::path& dir, std::vector<std::string>& errors) {
    const std::size_t before = errors.size();
    Project project;
    project.name = path_utf8(dir.filename());
    project.dir = dir;
    if (!read_languages(dir, project.langs, errors)) {
        return std::nullopt;  // one line for the project, nothing else is read
    }
    for (const Lang lang : all_langs) {
        if (!project.has(lang)) {
            check_unlisted_program(dir, lang, errors);
        } else if (const std::optional<Program> program = read_program(dir, lang, errors)) {
            project.forms[static_cast<std::size_t>(lang)] = program->form;
        }
    }
    const fs::path description_path = dir / "description.md";
    const std::optional<std::string> description = read_corpus_text(description_path);
    if (!description) {
        errors.push_back(display_path(description_path) + ": missing");
    } else if (count_lines(*description) < 3 || count_lines(*description) > 10) {
        errors.push_back(display_path(description_path) + ": has " +
                         std::to_string(count_lines(*description)) + " lines, not 3 to 10");
    } else {
        project.description = *description;
    }
    std::string error;
    if (!load_cases(dir / "cases.json", &error)) {
        errors.push_back(display_path(dir / "cases.json") + ": " + error);
    }
    if (errors.size() != before) {
        return std::nullopt;
    }
    return project;
}

bool known_task_key(std::string_view key) {
    return key == "id" || key == "kind" || key == "project" || key == "category" ||
           key == "prompt";
}

bool has_project(const std::vector<Project>& projects, std::string_view name) {
    return std::any_of(projects.begin(), projects.end(),
                       [name](const Project& project) { return project.name == name; });
}

const Project* find_project(const std::vector<Project>& projects,
                            const std::optional<std::string>& name) {
    if (!name) {
        return nullptr;
    }
    for (const Project& project : projects) {
        if (project.name == *name) {
            return &project;
        }
    }
    return nullptr;
}

std::optional<std::string> string_member(const Json& object, std::string_view key) {
    const Json* value = object.find(key);
    if (value == nullptr || !value->as_string()) {
        return std::nullopt;
    }
    return std::string(*value->as_string());
}

// Reads the fields of task.json (gate 2) into `task`; returns why it is invalid.
std::optional<std::string> read_task_json(const Json& value, Task& task,
                                          const std::vector<Project>& projects,
                                          const std::string& dir_name) {
    if (!value.is_object()) {
        return std::string("task.json must be an object");
    }
    for (const Json::Member& member : value.members()) {
        if (!known_task_key(member.first)) {
            return "unknown key '" + member.first + "'";
        }
    }
    if (string_member(value, "id") != dir_name) {
        return "id must be the directory name '" + dir_name + "'";
    }
    task.id = dir_name;
    task.kind = string_member(value, "kind").value_or("");
    if (task.kind != "brownfield" && task.kind != "greenfield") {
        return std::string("kind must be \"brownfield\" or \"greenfield\"");
    }
    const Json* project = value.find("project");
    const bool brownfield = task.kind == "brownfield";
    if (brownfield) {
        task.project = string_member(value, "project");
        if (!task.project || !has_project(projects, *task.project)) {
            return std::string("a brownfield task names an existing valid project");
        }
    } else if (project == nullptr || !project->is_null()) {
        return std::string("a greenfield task has \"project\": null");
    }
    task.category = string_member(value, "category").value_or("");
    const bool known = task.category == "bugfix" || task.category == "refactor" ||
                       task.category == "feature" || task.category == "greenfield";
    if (!known || (task.category == "greenfield") == brownfield) {
        return std::string(brownfield ? "category must be bugfix, refactor or feature"
                                      : "category must be greenfield");
    }
    task.prompt = string_member(value, "prompt").value_or("");
    if (task.prompt.empty()) {
        return std::string("prompt must be a non-empty string");
    }
    return std::nullopt;
}

// Gate 3: every visible case is in hidden.json unchanged, and hidden has 2 more.
std::optional<std::string> check_visible(const Task& task) {
    for (const Case& visible : task.visible) {
        const auto found = std::find_if(task.hidden.begin(), task.hidden.end(),
                                        [&](const Case& hidden) { return hidden.name == visible.name; });
        if (found == task.hidden.end()) {
            return "visible case '" + visible.name + "' is missing";
        }
        if (!same_case(visible, *found)) {
            return "visible case '" + visible.name + "' differs from visible.json";
        }
    }
    if (task.hidden.size() < task.visible.size() + 2) {
        return "has " + std::to_string(task.hidden.size()) + " cases; visible.json has " +
               std::to_string(task.visible.size()) + ", so at least " +
               std::to_string(task.visible.size() + 2) + " are needed";
    }
    return std::nullopt;
}

// `chain_project` is null for a task of bench/ai/tasks; for a chain step it names
// the chain's project, which the task must belong to (gate 7). `ref_langs` are the
// listed languages whose reference must be present: all of them for a task, those
// refs_through reaches for a chain step (chains.cpp checks the others have none).
std::optional<Task> load_task(const fs::path& dir, const std::vector<Project>& projects,
                              const std::string* chain_project,
                              const std::array<bool, 3>& ref_langs,
                              std::vector<std::string>& errors) {
    const auto report = [&errors](const fs::path& path, const std::string& reason) {
        errors.push_back(display_path(path) + ": " + reason);
        return std::optional<Task>();
    };
    Task task;
    task.dir = dir;
    const fs::path task_json = dir / "task.json";
    const std::optional<std::string> text = read_corpus_text(task_json);
    if (!text) {
        return report(task_json, "cannot read");
    }
    std::string error;
    const std::optional<Json> value = parse_json(*text, &error);
    if (!value) {
        return report(task_json, "invalid JSON: " + error);
    }
    if (std::optional<std::string> reason =
            read_task_json(*value, task, projects, path_utf8(dir.filename()))) {
        return report(task_json, *reason);
    }
    if (chain_project != nullptr &&
        (task.kind != "brownfield" || task.project != *chain_project)) {
        return report(task_json, "a chain step is a brownfield task of the project '" +
                                     *chain_project + "'");
    }
    std::optional<std::vector<Case>> visible = load_cases(dir / "visible.json", &error);
    if (!visible) {
        return report(dir / "visible.json", error);
    }
    std::optional<std::vector<Case>> hidden = load_cases(dir / "hidden.json", &error);
    if (!hidden) {
        return report(dir / "hidden.json", error);
    }
    task.visible = std::move(*visible);
    task.hidden = std::move(*hidden);
    if (std::optional<std::string> reason = check_visible(task)) {
        return report(dir / "hidden.json", *reason);
    }
    const Project* project = find_project(projects, task.project);
    if (project != nullptr) {
        // Every unlisted language is checked before any return, so each reference
        // file of each unlisted language is reported.
        bool listed_only = true;
        for (const Lang lang : all_langs) {
            if (!project->has(lang) &&
                !no_unlisted_reference(dir / "ref", lang, *project, errors)) {
                listed_only = false;
            }
        }
        if (!listed_only) {
            return std::nullopt;
        }
    }
    for (const Lang lang : all_langs) {
        if (project != nullptr && !project->has(lang)) {
            continue;  // checked above
        }
        if (!ref_langs[static_cast<std::size_t>(lang)]) {
            continue;  // a chain step after refs_through: chains.cpp checks there is none
        }
        if (project != nullptr && project->form(lang) == ProgramForm::directory) {
            if (!read_changes(dir / "ref", lang, errors)) {
                return std::nullopt;  // read_changes reported every problem
            }
            continue;
        }
        const std::string suffix = task.kind == "brownfield" ? ".edits" : "";
        const fs::path reference = dir / "ref" / (std::string(source_name(lang)) + suffix);
        if (!is_file(reference)) {
            return report(reference, "missing");
        }
    }
    return task;
}

}  // namespace

std::optional<std::vector<fs::path>> list_subdirectories(const fs::path& dir) {
    return subdirectories(dir);
}

std::optional<std::vector<Case>> load_case_file(const fs::path& path, std::string* error) {
    return load_cases(path, error);
}

bool same_case_content(const Case& left, const Case& right) {
    return same_case(left, right);
}

std::optional<Task> load_chain_step_task(const fs::path& dir, const std::vector<Project>& projects,
                                         const std::string& chain_project,
                                         const std::array<bool, 3>& ref_langs,
                                         std::vector<std::string>& errors) {
    return load_task(dir, projects, &chain_project, ref_langs, errors);
}

std::optional<std::string> read_corpus_text(const fs::path& path) {
    const std::optional<std::string> bytes = read_file(path);
    if (!bytes) {
        return std::nullopt;
    }
    return normalize_newlines(*bytes);
}

std::string display_path(const fs::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

std::optional<Corpus> load_corpus(const fs::path& root, std::vector<std::string>* errors) {
    std::vector<std::string> ignored;
    std::vector<std::string>& sink = errors != nullptr ? *errors : ignored;
    const std::optional<std::vector<fs::path>> project_dirs = subdirectories(root / "projects");
    const std::optional<std::vector<fs::path>> task_dirs = subdirectories(root / "tasks");
    if (!project_dirs || !task_dirs) {
        sink.push_back(display_path(root / (project_dirs ? "tasks" : "projects")) +
                       ": not a directory");
        return std::nullopt;
    }
    Corpus corpus;
    for (const fs::path& dir : *project_dirs) {
        if (std::optional<Project> project = load_project(dir, sink)) {
            corpus.projects.push_back(std::move(*project));
        }
    }
    for (const fs::path& dir : *task_dirs) {
        constexpr std::array<bool, 3> every{true, true, true};  // a task has every reference
        if (std::optional<Task> task = load_task(dir, corpus.projects, nullptr, every, sink)) {
            corpus.tasks.push_back(std::move(*task));
        }
    }
    return corpus;
}

const Project* task_project(const Corpus& corpus, const Task& task) {
    return find_project(corpus.projects, task.project);
}

std::vector<Lang> langs_of(const std::array<bool, 3>& langs) {
    std::vector<Lang> listed;
    for (const Lang lang : all_langs) {
        if (langs[static_cast<std::size_t>(lang)]) {
            listed.push_back(lang);
        }
    }
    return listed;
}

std::vector<Lang> task_langs(const Corpus& corpus, const Task& task) {
    const Project* project = task_project(corpus, task);
    return langs_of(project != nullptr ? project->langs : std::array<bool, 3>{true, true, true});
}

std::optional<std::string> parse_languages(const std::string& text, std::array<bool, 3>& langs) {
    std::string error;
    const std::optional<Json> value = parse_json(text, &error);
    if (!value) {
        return "invalid JSON: " + error;
    }
    const std::string shape =
        "must be a non-empty array of distinct names from \"azri\", \"python\", \"cpp\", in "
        "that order";
    if (!value->is_array() || value->items().empty()) {
        return shape;
    }
    std::array<bool, 3> found{};
    std::optional<std::size_t> last;
    for (const Json& item : value->items()) {
        const std::optional<std::string_view> name = item.as_string();
        std::optional<Lang> lang = name ? parse_lang(*name) : std::nullopt;
        if (lang && !is_task_lang(*lang)) {
            lang.reset();  // c runs suites only: a project has no C program
        }
        const std::size_t index = lang ? static_cast<std::size_t>(*lang) : 0;
        if (!lang || (last && index <= *last)) {
            return shape;
        }
        last = index;
        found[index] = true;
    }
    langs = found;
    return std::nullopt;
}

std::optional<Program> base_program(const Corpus& corpus, const Task& task, Lang lang) {
    const Project* project = task_project(corpus, task);
    if (project == nullptr) {
        return std::nullopt;
    }
    std::vector<std::string> ignored;  // a valid project's program always reads
    return read_program(project->dir, lang, ignored);
}

fs::path reference_path(const Corpus& corpus, const Task& task, Lang lang) {
    const std::string source(source_name(lang));
    if (task.kind != "brownfield") {
        return task.dir / "ref" / source;
    }
    const Project* project = task_project(corpus, task);
    if (project != nullptr && project->form(lang) == ProgramForm::directory) {
        return task.dir / "ref" / std::string(lang_name(lang));
    }
    return task.dir / "ref" / (source + ".edits");
}

std::optional<Program> reference_program(const Corpus& corpus, const Task& task, Lang lang,
                                         std::string* error) {
    const auto fail = [error](std::string reason) -> std::optional<Program> {
        if (error != nullptr) {
            *error = std::move(reason);
        }
        return std::nullopt;
    };
    const std::string source(source_name(lang));
    if (task.kind != "brownfield") {
        const fs::path path = task.dir / "ref" / source;
        std::optional<std::string> text = read_corpus_text(path);
        if (!text) {
            return fail(display_path(path) + ": cannot read");
        }
        Program program;
        program.files.emplace(source, std::move(*text));
        return program;
    }
    std::optional<Program> program = base_program(corpus, task, lang);
    if (!program) {
        return fail(display_path(task.dir) + ": the project has no readable " + source);
    }
    if (program->form == ProgramForm::directory) {
        std::vector<std::string> errors;
        const std::optional<std::vector<FileChange>> changes = read_changes(task.dir / "ref", lang, errors);
        if (!changes) {
            return fail(errors.empty() ? display_path(task.dir / "ref") + ": cannot read" : errors.front());
        }
        if (const std::optional<ApplyFailure> failure = apply_changes(program->files, *changes)) {
            return fail(display_path(failure->path) + ": " + failure->reason);
        }
        return program;
    }
    const fs::path path = task.dir / "ref" / (source + ".edits");
    const std::optional<std::string> edits = read_corpus_text(path);
    if (!edits) {
        return fail(display_path(path) + ": cannot read");
    }
    std::string reason;
    std::optional<std::string> edited = apply_edits(program->files[source], *edits, &reason);
    if (!edited) {
        return fail(display_path(path) + ": " + reason);
    }
    program->files[source] = std::move(*edited);
    return program;
}

std::optional<std::string> base_source(const Corpus& corpus, const Task& task, Lang lang) {
    const std::optional<Program> program = base_program(corpus, task, lang);
    if (!program || !program->files.contains(std::string(source_name(lang)))) {
        return std::nullopt;
    }
    return program->files.at(std::string(source_name(lang)));
}

std::optional<std::string> reference_source(const Corpus& corpus, const Task& task, Lang lang,
                                            std::string* error) {
    const std::optional<Program> program = reference_program(corpus, task, lang, error);
    if (!program || !program->files.contains(std::string(source_name(lang)))) {
        return std::nullopt;
    }
    return program->files.at(std::string(source_name(lang)));
}

}  // namespace azri::ai
