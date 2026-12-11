// The languages a `run` unit needs (lang_plan.hpp).

#include "lang_plan.hpp"

#include <optional>
#include <string>

namespace azri::ai {

namespace {

// The chain of a `run --chains` unit; null for a task unit.
const Chain* unit_chain(const Planned& unit, const std::vector<Chain>& chains) {
    for (const Chain& chain : chains) {
        if (chain.id == unit.task) {
            return &chain;
        }
    }
    return nullptr;
}

// The project of the unit's task or chain; nullopt for a greenfield task.
std::optional<std::string> unit_project(const Planned& unit, const Corpus& corpus,
                                        const std::vector<Chain>& chains) {
    if (const Chain* chain = unit_chain(unit, chains)) {
        return chain->project;
    }
    if (!chains.empty()) {
        return std::nullopt;
    }
    for (const Task& task : corpus.tasks) {
        if (task.id == unit.task) {
            return task.project;
        }
    }
    return std::nullopt;
}

}  // namespace

LanguagePlan plan_languages(const std::vector<Planned>& planned, const Corpus& corpus,
                            const std::vector<Chain>& chains) {
    LanguagePlan plan;
    for (const Planned& unit : planned) {
        const std::optional<std::string> name = unit_project(unit, corpus, chains);
        const Lang lang = arm_lang(unit.arm);
        const Project* project = nullptr;
        for (const Project& candidate : corpus.projects) {
            if (name && candidate.name == *name) {
                project = &candidate;
            }
        }
        if (project != nullptr && !project->has(lang)) {
            plan.skipped.push_back("skip " + unit.key + ": project " + project->name + " has no " +
                                   std::string(lang_name(lang)) + " program");
            continue;
        }
        const Chain* chain = unit_chain(unit, chains);
        if (chain != nullptr && chain->partial(lang) && !plan.refused) {
            plan.refused = "refuse " + unit.key + ": " + refs_end(*chain, lang);
        }
        plan.kept.push_back(unit);
    }
    return plan;
}

int announce_plan(const LanguagePlan& plan, std::ostream& out, std::ostream& err) {
    if (plan.refused) {
        err << *plan.refused << '\n';
        return 1;
    }
    for (const std::string& line : plan.skipped) {
        out << line << '\n';
    }
    return 0;
}

}  // namespace azri::ai
