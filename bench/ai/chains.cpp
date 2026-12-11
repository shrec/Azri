// The chain corpus (chains.hpp).

#include "chains.hpp"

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

constexpr std::size_t min_steps = 3;
constexpr std::size_t max_steps = 12;

using Errors = std::vector<std::string>;

void report(Errors& errors, const fs::path& path, const std::string& reason) {
    errors.push_back(display_path(path) + ": " + reason);
}

bool is_regular(const fs::path& path) {
    std::error_code error;
    return fs::is_regular_file(path, error);
}

bool dir_exists(const fs::path& path) {
    std::error_code error;
    return fs::is_directory(path, error);
}

const Case* find_case(const std::vector<Case>& cases, std::string_view name) {
    for (const Case& item : cases) {
        if (item.name == name) {
            return &item;
        }
    }
    return nullptr;
}

// What chain.json says: the project and the step ids, already checked.
struct ChainSpec {
    std::string project;
    std::vector<std::string> steps;
};

// Gate 7, chain.json: returns why it is invalid, or fills `spec`.
std::optional<std::string> read_chain_json(const Json& value, const std::string& id,
                                           const Corpus& corpus, ChainSpec& spec) {
    if (!value.is_object()) {
        return std::string("chain.json must be an object");
    }
    for (const Json::Member& member : value.members()) {
        if (member.first != "id" && member.first != "project" && member.first != "steps") {
            return "unknown key '" + member.first + "'";
        }
    }
    const Json* name = value.find("id");
    if (name == nullptr || !name->as_string() || *name->as_string() != id) {
        return "id must be the directory name '" + id + "'";
    }
    const Json* project = value.find("project");
    const bool known =
        project != nullptr && project->as_string() &&
        std::any_of(corpus.projects.begin(), corpus.projects.end(), [&](const Project& item) {
            return item.name == *project->as_string();
        });
    if (!known) {
        return std::string("project must name an existing valid project");
    }
    const Json* steps = value.find("steps");
    if (steps == nullptr || !steps->is_array()) {
        return std::string("steps must be an array of step ids");
    }
    const std::size_t count = steps->items().size();
    if (count < min_steps || count > max_steps) {
        return "steps has " + std::to_string(count) + " ids, not " + std::to_string(min_steps) +
               " to " + std::to_string(max_steps);
    }
    for (std::size_t index = 0; index < count; ++index) {
        const std::string expected = id + "-" + std::to_string(index + 1);
        const std::optional<std::string_view> step = steps->items()[index].as_string();
        if (!step || *step != expected) {
            return "step " + std::to_string(index + 1) + " must be '" + expected + "'";
        }
        spec.steps.push_back(expected);
    }
    spec.project = std::string(*project->as_string());
    return std::nullopt;
}

// retire.json is optional: a JSON array of distinct, non-empty case names.
bool read_retire(const fs::path& dir, std::vector<std::string>& retire, Errors& errors) {
    const fs::path path = dir / "retire.json";
    if (!is_regular(path)) {
        return true;
    }
    const std::optional<std::string> text = read_corpus_text(path);
    if (!text) {
        report(errors, path, "cannot read");
        return false;
    }
    std::string error;
    const std::optional<Json> value = parse_json(*text, &error);
    if (!value) {
        report(errors, path, "invalid JSON: " + error);
        return false;
    }
    if (!value->is_array()) {
        report(errors, path, "must be a JSON array of case names");
        return false;
    }
    for (const Json& item : value->items()) {
        const std::optional<std::string_view> name = item.as_string();
        if (!name || name->empty()) {
            report(errors, path, "must hold only non-empty strings");
            return false;
        }
        if (std::find(retire.begin(), retire.end(), *name) != retire.end()) {
            report(errors, path, "names '" + std::string(*name) + "' twice");
            return false;
        }
        retire.emplace_back(*name);
    }
    return true;
}

struct Finding {
    const char* file;  // the file of the step the reason is about
    std::string reason;
};

bool is_retired(const std::vector<std::string>& retire, const std::string& name) {
    return std::find(retire.begin(), retire.end(), name) != retire.end();
}

// Gate 8, the carry rule: the first violation, if any. Every retired name is a case
// of carried_k, an own case (the content of hidden.json) with the name of a carried case
// is identical to it, and a retired name is not in the file: the case comes back as
// "<n>-s<k>". The files written before the implicit carry list every non-retired
// carried case (the full form) and re-add a retired case under its name: they stay valid.
std::optional<Finding> check_carried(const std::vector<Case>& carried, const std::vector<Case>& own,
                                     const std::vector<std::string>& retire, std::size_t number) {
    for (const std::string& name : retire) {
        if (find_case(carried, name) == nullptr) {
            return Finding{"retire.json", "'" + name + "' is not a case of the carried set"};
        }
    }
    const bool full_form = std::all_of(carried.begin(), carried.end(), [&](const Case& item) {
        return is_retired(retire, item.name) || find_case(own, item.name) != nullptr;
    });
    for (const Case& item : own) {
        if (is_retired(retire, item.name)) {
            if (full_form) {
                continue;
            }
            return Finding{"hidden.json", "case '" + item.name + "' is retired; add it again as '" +
                                              item.name + "-s" + std::to_string(number) + "'"};
        }
        const Case* before = find_case(carried, item.name);
        if (before != nullptr && !same_case_content(*before, item)) {
            return Finding{"hidden.json",
                           "carried case '" + item.name +
                               "' differs from the carried case and is not listed in retire.json"};
        }
    }
    return std::nullopt;
}

// The step's hidden set: carried_k without the retired names, in carried order, then
// the own cases of hidden.json except identical copies of carried cases.
std::vector<Case> full_hidden(const std::vector<Case>& carried, std::vector<Case>& own,
                              const std::vector<std::string>& retire) {
    std::vector<Case> full;
    for (const Case& item : carried) {
        if (!is_retired(retire, item.name)) {
            full.push_back(item);
        }
    }
    for (Case& item : own) {
        if (find_case(carried, item.name) == nullptr || is_retired(retire, item.name)) {
            full.push_back(std::move(item));
        }
    }
    return full;
}

// One step directory, step `number` (from 1). `carried` is carried_k, unknown (nullopt)
// when the step before it could not be read. Violations are appended to `errors`; the step
// is returned whenever its task could be read, so the next step still has its carried set.
// Its task.hidden is the full hidden set (carried_k minus retired, then the own cases).
// The chain's project forms per language say which reference files the step has
// (ref/main.<ext>.edits or ref/<lang>/), and its languages which languages have one.
std::optional<ChainStep> load_step(const fs::path& dir, const Chain& chain, const Corpus& corpus,
                                   const std::optional<std::vector<Case>>& carried,
                                   std::size_t number, Errors& errors) {
    std::optional<Task> task = load_chain_step_task(dir, corpus.projects, chain.project, errors);
    if (!task) {
        return std::nullopt;
    }
    ChainStep step;
    step.task = std::move(*task);
    const bool retire_read = read_retire(dir, step.retire, errors);
    if (carried) {
        if (const std::optional<Finding> finding =
                retire_read ? check_carried(*carried, step.task.hidden, step.retire, number)
                            : std::nullopt) {
            report(errors, dir / finding->file, finding->reason);
        }
        for (const Case& item : *carried) {
            step.carried.push_back(item.name);
        }
        step.task.hidden = full_hidden(*carried, step.task.hidden, step.retire);
    }
    for (const Lang lang : langs_of(chain.langs)) {
        const std::size_t index = static_cast<std::size_t>(lang);
        if (chain.forms[index] == ProgramForm::directory) {
            if (std::optional<std::vector<FileChange>> changes = read_changes(dir / "ref", lang, errors)) {
                step.changes[index] = std::move(*changes);
            }
            continue;
        }
        const fs::path path = dir / "ref" / (std::string(source_name(lang)) + ".edits");
        const std::optional<std::string> text = read_corpus_text(path);
        if (!text) {
            report(errors, path, "cannot read");
            continue;
        }
        step.edits[index] = *text;
    }
    return step;
}

// One chain directory; nullopt when anything about it was reported.
std::optional<Chain> load_chain(const fs::path& dir, const Corpus& corpus, Errors& errors) {
    const std::size_t before = errors.size();
    const fs::path chain_json = dir / "chain.json";
    const std::string id = path_utf8(dir.filename());
    const std::optional<std::string> text = read_corpus_text(chain_json);
    if (!text) {
        report(errors, chain_json, "cannot read");
        return std::nullopt;
    }
    std::string error;
    const std::optional<Json> value = parse_json(*text, &error);
    if (!value) {
        report(errors, chain_json, "invalid JSON: " + error);
        return std::nullopt;
    }
    ChainSpec spec;
    if (const std::optional<std::string> reason = read_chain_json(*value, id, corpus, spec)) {
        report(errors, chain_json, *reason);
        return std::nullopt;
    }
    Chain chain;
    chain.id = id;
    chain.project = spec.project;
    chain.dir = dir;
    for (const Project& project : corpus.projects) {
        if (project.name == spec.project) {
            chain.project_dir = project.dir;
            chain.forms = project.forms;
            chain.langs = project.langs;
        }
    }
    // carried_1 is the project's cases.json (a valid project's file always parses).
    std::optional<std::vector<Case>> carried = load_case_file(chain.project_dir / "cases.json", &error);
    for (std::size_t at = 0; at < spec.steps.size(); ++at) {
        const std::string& step_id = spec.steps[at];
        const fs::path step_dir = dir / utf8_path(step_id);
        if (!dir_exists(step_dir)) {
            report(errors, chain_json, "step '" + step_id + "' is not a subdirectory");
            carried.reset();
            continue;
        }
        std::optional<ChainStep> step = load_step(step_dir, chain, corpus, carried, at + 1, errors);
        if (!step) {
            carried.reset();
            continue;
        }
        carried = step->task.hidden;  // the full set of the step, carried_{k+1}
        chain.steps.push_back(std::move(*step));
    }
    if (errors.size() != before) {
        return std::nullopt;
    }
    return chain;
}

}  // namespace

std::vector<Chain> load_chains(const fs::path& root, const Corpus& corpus,
                               std::vector<std::string>* errors) {
    std::vector<std::string> ignored;
    std::vector<std::string>& sink = errors != nullptr ? *errors : ignored;
    std::vector<Chain> chains;
    const std::optional<std::vector<fs::path>> dirs = list_subdirectories(root / "chains");
    if (!dirs) {
        return chains;  // no chains directory: zero chains
    }
    for (const fs::path& dir : *dirs) {
        if (std::optional<Chain> chain = load_chain(dir, corpus, sink)) {
            chains.push_back(std::move(*chain));
        }
    }
    return chains;
}

std::optional<std::string> apply_step(std::string_view state, const ChainStep& step, Lang lang,
                                      std::string* error) {
    return apply_edits(state, step.edits_for(lang), error);
}

std::optional<Program> apply_step(const Program& state, const ChainStep& step, Lang lang,
                                  ApplyFailure* failure) {
    Program next = state;
    std::optional<ApplyFailure> problem;
    if (state.form == ProgramForm::directory) {
        problem = apply_changes(next.files, step.changes_for(lang));
    } else {
        const std::string source(source_name(lang));
        std::string reason;
        std::optional<std::string> edited = apply_edits(next.files[source], step.edits_for(lang), &reason);
        if (edited) {
            next.files[source] = std::move(*edited);
        } else {
            problem = ApplyFailure{step.task.dir / "ref" / (source + ".edits"), reason};
        }
    }
    if (problem) {
        if (failure != nullptr) {
            *failure = std::move(*problem);
        }
        return std::nullopt;
    }
    return next;
}

}  // namespace azri::ai
