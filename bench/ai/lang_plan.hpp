#pragma once

// The languages a `run` unit needs (Docs/measurements/2026-12-07-p3.md, Protocol,
// `azri_ai_bench run`): a project may list its languages in languages.json
// (tasks.hpp), and `run` schedules no unit whose arm's language its project lacks.

#include <string>
#include <vector>

#include "chains.hpp"
#include "driver.hpp"
#include "tasks.hpp"

namespace azri::ai {

struct LanguagePlan {
    std::vector<Planned> kept;         // in schedule order; `order` is unchanged
    std::vector<std::string> skipped;  // "skip <key>: project <p> has no <lang> program"
};

// Splits the scheduled units of `run` into those that run and those that are
// skipped. A unit's project is its task's (a greenfield task has none and is always
// kept) or, when `chains` is not empty (`run --chains`), its chain's. A unit is
// skipped when that project does not have the language of the unit's arm.
LanguagePlan plan_languages(const std::vector<Planned>& planned, const Corpus& corpus,
                            const std::vector<Chain>& chains);

}  // namespace azri::ai
