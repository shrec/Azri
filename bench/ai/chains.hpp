#pragma once

// The chain corpus of the long-horizon benchmark
// (Docs/plans/2026-12-08-azri-p3-long-horizon.md, sections Corpus and Validate
// gates; Docs/measurements/2026-12-07-p3.md, section Corpus):
//
//   <root>/chains/<c>/chain.json                {"id": "<c>", "project": "<p>", "steps": ["<c>-1", ...]}
//   <root>/chains/<c>/<c>-<k>/task.json         a brownfield task of project <p>
//   <root>/chains/<c>/<c>-<k>/visible.json hidden.json
//   <root>/chains/<c>/<c>-<k>/ref/main.<ext>.edits   per language, one-file form
//   <root>/chains/<c>/<c>-<k>/ref/<lang>/<f>.edits|.new  per language, directory form
//   <root>/chains/<c>/<c>-<k>/retire.json       optional: names of carried cases the step changes
//
// state_0 is the project's program; state_k is state_{k-1} with step k's edits
// and new files applied, per language (program.hpp). carried_1 is the project's
// cases.json, carried_k is step k-1's hidden.json. Text files are read with each
// \r\n replaced by \n.

#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "lang.hpp"
#include "program.hpp"
#include "tasks.hpp"

namespace azri::ai {

struct ChainStep {
    Task task;                         // a brownfield task of the chain's project; id = "<c>-<k>"
    std::vector<std::string> retire;   // retire.json, empty when the file is absent
    std::vector<std::string> carried;  // names of carried_k, in order
    std::array<std::string, 3> edits;  // one-file form: ref/main.<ext>.edits, indexed by Lang
    // Directory form: the changes of ref/<lang>/ in name order, indexed by Lang.
    std::array<std::vector<FileChange>, 3> changes{};

    const std::string& edits_for(Lang lang) const { return edits[static_cast<std::size_t>(lang)]; }
    const std::vector<FileChange>& changes_for(Lang lang) const {
        return changes[static_cast<std::size_t>(lang)];
    }
};

struct Chain {
    std::string id;       // the directory name
    std::string project;  // an existing project
    std::filesystem::path dir;
    std::filesystem::path project_dir;
    std::vector<ChainStep> steps;  // 3 to 10, step k at index k - 1
    std::array<ProgramForm, 3> forms{};  // the project's form per language, indexed by Lang
    // The project's languages (languages.json, tasks.hpp): a step has references, and
    // gate 9 checks states, in exactly these.
    std::array<bool, 3> langs{true, true, true};

    ProgramForm form(Lang lang) const { return forms[static_cast<std::size_t>(lang)]; }
};

// Loads every chain of <root>/chains, sorted by directory name; entries that are
// not directories are skipped, and a missing <root>/chains means zero chains. A
// chain that breaks a static rule is left out and each failing step is reported
// in `errors` as "<path>: <reason>" (gates 7 and 8):
//   chain.json is not exactly {id = directory name, project = a project of
//   `corpus`, steps = 3 to 10 ids "<c>-<k>" in order, each a subdirectory};
//   a step's task.json, visible.json, hidden.json or reference files break the
//   task rules of load_corpus (gates 2 and 3), or the task is not a brownfield
//   task of the chain's project;
//   retire.json is not a JSON array of distinct names, or names a case that is
//   not in carried_k; a case of carried_k is missing from the step's hidden.json
//   or differs there without being retired.
std::vector<Chain> load_chains(const std::filesystem::path& root, const Corpus& corpus,
                               std::vector<std::string>* errors);

// `state` with the step's reference edits for `lang` applied (state_{k-1} ->
// state_k) to a one-file program's text; nullopt with the reason when an edit
// block does not apply.
std::optional<std::string> apply_step(std::string_view state, const ChainStep& step, Lang lang,
                                      std::string* error);

// The same for a program of either form: a one-file program gets ref/main.<ext>.edits
// on main.<ext>, a directory-form program the changes of ref/<lang>/ (apply_changes).
// nullopt with the reference file at fault and the reason in `failure`.
std::optional<Program> apply_step(const Program& state, const ChainStep& step, Lang lang,
                                  ApplyFailure* failure);

}  // namespace azri::ai
