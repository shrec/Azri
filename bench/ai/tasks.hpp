#pragma once

// The task corpus of the AI benchmark (Docs/plans/2026-12-07-azri-p3.md,
// Contract "Projects" and "Tasks"):
//
//   <root>/projects/<p>/  main.azr main.py main.cpp cases.json description.md
//   <root>/tasks/<t>/     task.json visible.json hidden.json
//                         ref/main.{azr,py,cpp}.edits (brownfield)
//                         ref/main.{azr,py,cpp}       (greenfield)
//
// Every text file of the corpus is read with each \r\n replaced by \n, so a
// checkout that converted line endings is read the same as the LF original.

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "cases.hpp"
#include "lang.hpp"

namespace azri::ai {

struct Project {
    std::string name;
    std::filesystem::path dir;
    std::string description;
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
//   projects: a missing program, description.md or cases.json, or a case file
//   that does not parse;
//   tasks (gates 2 and 3): task.json is not exactly {id = directory name, kind,
//   project (an existing project for brownfield, null for greenfield),
//   category (greenfield exactly for greenfield tasks), non-empty prompt}; a
//   case file does not parse; a visible case is missing from hidden.json or
//   differs there; hidden.json has fewer than 2 cases more than visible.json; a
//   reference file is missing.
// Returns nullopt only when <root>/projects or <root>/tasks is not a directory.
std::optional<Corpus> load_corpus(const std::filesystem::path& root,
                                  std::vector<std::string>* errors);

// Source text of `task` in `lang`: base + edits (brownfield) or the ref file.
std::optional<std::string> reference_source(const Corpus& corpus, const Task& task, Lang lang,
                                            std::string* error);
// The project's program in `lang`; nullopt for a greenfield task.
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
// (gates 2 and 3, reference files present), and it must be a brownfield task of
// `chain_project`. A failure is appended to `errors` as "<path>: <reason>".
std::optional<Task> load_chain_step_task(const std::filesystem::path& dir,
                                         const std::vector<Project>& projects,
                                         const std::string& chain_project,
                                         std::vector<std::string>& errors);

}  // namespace azri::ai
