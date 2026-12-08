#pragma once

// The chain corpus of the long-horizon benchmark
// (Docs/plans/2026-12-08-azri-p3-long-horizon.md, sections Corpus and Validate
// gates; Docs/measurements/2026-12-07-p3.md, section Corpus):
//
//   <root>/chains/<c>/chain.json                {"id": "<c>", "project": "<p>", "steps": ["<c>-1", ...]}
//   <root>/chains/<c>/<c>-<k>/task.json         a brownfield task of project <p>
//   <root>/chains/<c>/<c>-<k>/visible.json hidden.json
//   <root>/chains/<c>/<c>-<k>/ref/main.{azr,py,cpp}.edits
//   <root>/chains/<c>/<c>-<k>/retire.json       optional: names of carried cases the step changes
//
// state_0 is the project's program; state_k is state_{k-1} with step k's edits
// applied. carried_1 is the project's cases.json, carried_k is step k-1's
// hidden.json. Text files are read with each \r\n replaced by \n.

#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "lang.hpp"
#include "tasks.hpp"

namespace azri::ai {

struct ChainStep {
    Task task;                         // a brownfield task of the chain's project; id = "<c>-<k>"
    std::vector<std::string> retire;   // retire.json, empty when the file is absent
    std::vector<std::string> carried;  // names of carried_k, in order
    std::array<std::string, 3> edits;  // ref/main.{azr,py,cpp}.edits, indexed by Lang

    const std::string& edits_for(Lang lang) const { return edits[static_cast<std::size_t>(lang)]; }
};

struct Chain {
    std::string id;       // the directory name
    std::string project;  // an existing project
    std::filesystem::path dir;
    std::filesystem::path project_dir;
    std::vector<ChainStep> steps;  // 3 to 10, step k at index k - 1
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
// state_k); nullopt with the reason when an edit block does not apply.
std::optional<std::string> apply_step(std::string_view state, const ChainStep& step, Lang lang,
                                      std::string* error);

}  // namespace azri::ai
