#pragma once

// The task corpus of the AI benchmark (Docs/plans/2026-12-07-azri-p3.md,
// Contract "Projects" and "Tasks"; the two program forms are in program.hpp):
//
//   <root>/projects/<p>/  per language main.<ext> or <lang>/, cases.json description.md
//                         languages.json (optional: the languages it has)
//   <root>/tasks/<t>/     task.json visible.json hidden.json
//                         ref/main.<ext>.edits or ref/<lang>/  (brownfield, by the
//                                                                project's form)
//                         ref/main.{azr,py,cpp}                (greenfield)
//
// A project without languages.json has all three languages. With it, the project
// has programs in exactly the listed languages; its tasks and chain steps have
// references in exactly those (a chain's refs_through may end the references of one
// language before its last step, chains.hpp), validate checks only those, and `run`
// schedules no unit of another language (Docs/measurements/2026-12-07-p3.md, "Corpus").
//
// Every text file of the corpus is read with each \r\n replaced by \n, so a
// checkout that converted line endings is read the same as the LF original.

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "cases.hpp"
#include "lang.hpp"
#include "program.hpp"

namespace azri::ai {

struct Project {
    std::string name;
    std::filesystem::path dir;
    std::string description;
    std::array<ProgramForm, 3> forms{};  // per language, indexed by Lang
    std::array<bool, 3> langs{true, true, true};  // languages.json, indexed by Lang
    ProgramForm form(Lang lang) const { return forms[static_cast<std::size_t>(lang)]; }
    // c is no task language (is_task_lang): no project has it, and langs has no slot for it.
    bool has(Lang lang) const {
        return is_task_lang(lang) && langs[static_cast<std::size_t>(lang)];
    }
};

struct Task {
    std::string id;
    std::string kind;  // "brownfield" | "greenfield"
    std::optional<std::string> project;
    std::string category;  // "bugfix" | "refactor" | "feature" | "greenfield"
    std::string prompt;
    std::filesystem::path dir;
    std::vector<Case> visible, hidden;
};

struct Corpus {
    std::vector<Project> projects;
    std::vector<Task> tasks;
};

// Loads every project and task, sorted by directory name; entries that are not
// directories (such as .gitkeep) are skipped. A project or task that breaks a
// static rule is left out and reported in `errors` as "<path>: <reason>":
//   projects: a malformed languages.json (its one line, nothing else is read), a
//   listed language whose program read_program (program.hpp) refuses, a program
//   of an unlisted language ("<p>/main.<ext>" or "<p>/<lang>": "<lang> is not
//   listed in languages.json"), a missing description.md or cases.json, or a case
//   file that does not parse;
//   tasks (gates 2 and 3): task.json is not exactly {id = directory name, kind,
//   project (an existing project for brownfield, null for greenfield),
//   category (greenfield exactly for greenfield tasks), non-empty prompt}; a
//   case file does not parse; a visible case is missing from hidden.json or
//   differs there; hidden.json has fewer than 2 cases more than visible.json; a
//   reference file of a listed language is missing, or a directory-form reference
//   that read_changes refuses; a brownfield reference of a language its project
//   does not list (ref/main.<ext>.edits or ref/<lang>: "<lang> is not a language
//   of the project '<p>'").
// Returns nullopt only when <root>/projects or <root>/tasks is not a directory.
std::optional<Corpus> load_corpus(const std::filesystem::path& root,
                                  std::vector<std::string>* errors);

// The project of a brownfield task; null for a greenfield task.
const Project* task_project(const Corpus& corpus, const Task& task);

// The languages marked in `langs` (indexed by Lang), in the order azri, python, cpp.
std::vector<Lang> langs_of(const std::array<bool, 3>& langs);
// The languages a task is checked and run in: its project's for a brownfield task,
// all three for a greenfield task.
std::vector<Lang> task_langs(const Corpus& corpus, const Task& task);

// Parses the text of languages.json into `langs`: a non-empty JSON array of distinct
// names from "azri", "python", "cpp", in that order. Returns why it is malformed
// ("invalid JSON: ..." or the shape rule), else nullopt.
std::optional<std::string> parse_languages(const std::string& text, std::array<bool, 3>& langs);

// The reference of `task` in `lang` as the report names it: ref/main.<ext>.edits
// (brownfield, one-file form), ref/<lang> (brownfield, directory form) or
// ref/main.<ext> (greenfield).
std::filesystem::path reference_path(const Corpus& corpus, const Task& task, Lang lang);

// The program of `task` in `lang` with its reference applied: the project's program
// with ref/main.<ext>.edits or the changes of ref/<lang>/ (brownfield), or the ref
// file (greenfield). nullopt with "<path>: <reason>" in `error` otherwise.
std::optional<Program> reference_program(const Corpus& corpus, const Task& task, Lang lang,
                                         std::string* error);
// The project's program in `lang`; nullopt for a greenfield task.
std::optional<Program> base_program(const Corpus& corpus, const Task& task, Lang lang);

// The one-file text of reference_program and base_program: main.<ext>, also of a
// directory-form program.
std::optional<std::string> reference_source(const Corpus& corpus, const Task& task, Lang lang,
                                            std::string* error);
std::optional<std::string> base_source(const Corpus& corpus, const Task& task, Lang lang);

// A corpus text file with every \r\n replaced by \n, or nullopt when unreadable.
std::optional<std::string> read_corpus_text(const std::filesystem::path& path);

// The path as printed in reports: UTF-8 with `/` separators.
std::string display_path(const std::filesystem::path& path);

// The parts of the loader that the chain loader (chains.hpp) reuses.
// The subdirectories of `dir` sorted by name; nullopt when `dir` is not a directory.
std::optional<std::vector<std::filesystem::path>> list_subdirectories(
    const std::filesystem::path& dir);
// A case file read as a corpus text and parsed; nullopt with `error` set otherwise.
std::optional<std::vector<Case>> load_case_file(const std::filesystem::path& path,
                                                std::string* error);
// Name, args, files (in any order), stdout and exit code are all equal.
bool same_case_content(const Case& left, const Case& right);
// One step directory of a chain as a task: the checks of a task of bench/ai/tasks
// (gates 2 and 3, reference files present in the listed languages that `ref_langs`
// marks, indexed by Lang: a language after the chain's refs_through is not required),
// and it must be a brownfield task of `chain_project`. A failure is appended to
// `errors` as "<path>: <reason>".
std::optional<Task> load_chain_step_task(const std::filesystem::path& dir,
                                         const std::vector<Project>& projects,
                                         const std::string& chain_project,
                                         const std::array<bool, 3>& ref_langs,
                                         std::vector<std::string>& errors);

}  // namespace azri::ai
