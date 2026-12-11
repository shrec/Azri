#pragma once

// The languages a `run` unit needs (Docs/measurements/2026-12-07-p3.md, Protocol,
// `azri_ai_bench run`): a project may list its languages in languages.json
// (tasks.hpp), and `run` schedules no unit whose arm's language its project lacks. A
// chain whose references in a language end early (refs_through, chains.hpp) cannot be
// run in that language: `run` refuses it and runs nothing.

#include <optional>
#include <ostream>
#include <string>
#include <vector>

#include "chains.hpp"
#include "driver.hpp"
#include "tasks.hpp"

namespace azri::ai {

struct LanguagePlan {
    std::vector<Planned> kept;         // in schedule order; `order` is unchanged
    std::vector<std::string> skipped;  // "skip <key>: project <p> has no <lang> program"
    // The first kept chain unit whose arm's language the chain's refs_through ends before
    // its last step: "refuse <key>: " + refs_end(chain, lang). nullopt when there is none.
    std::optional<std::string> refused;
};

// Splits the scheduled units of `run` into those that run and those that are
// skipped. A unit's project is its task's (a greenfield task has none and is always
// kept) or, when `chains` is not empty (`run --chains`), its chain's. A unit is
// skipped when that project does not have the language of the unit's arm; a chain
// unit of a language the chain has refs_through for sets `refused`.
LanguagePlan plan_languages(const std::vector<Planned>& planned, const Corpus& corpus,
                            const std::vector<Chain>& chains);

// Prints the plan before any run. With `refused`: that one line on `err`, and 1 (the
// caller runs nothing). Otherwise each skip line on `out`, in order, and 0.
int announce_plan(const LanguagePlan& plan, std::ostream& out, std::ostream& err);

}  // namespace azri::ai
