// `run --chains`: chain units, carry and reset, per-step records (chain_run.hpp).

#include "chain_run.hpp"

#include <algorithm>
#include <system_error>
#include <utility>

#include "files.hpp"
#include "process.hpp"

namespace azri::ai {

namespace fs = std::filesystem;

namespace {

std::string extension_of(Lang lang) {
    const std::string name(source_name(lang));
    return name.substr(name.find('.'));
}

fs::path program_path(const fs::path& workspace, Lang lang) {
    return workspace / utf8_path(source_name(lang));
}

// Saves the workspace program as the step left it; a step that left no program
// leaves no saved program either. The reason when the file cannot be written.
std::optional<std::string> save_program(const RunSettings& settings, const Planned& step, Lang lang,
                                        const fs::path& workspace) {
    const fs::path target = saved_program_path(settings, step, lang);
    std::error_code ignored;
    const std::optional<std::string> program = read_file(program_path(workspace, lang));
    if (!program) {
        fs::remove(target, ignored);
        return std::nullopt;
    }
    fs::create_directories(target.parent_path(), ignored);
    if (!write_file(target, *program)) {
        return "cannot write the saved program " + display_path(target);
    }
    return std::nullopt;
}

// The program of the workspace before the first pending step; `error` says why not.
std::optional<std::string> start_program(const PendingChain& pending, const RunSettings& settings,
                                         std::string& error) {
    const Chain& chain = *pending.chain;
    const Lang lang = arm_lang(pending.unit.arm);
    if (pending.from_saved && pending.first_step > 1) {
        const Planned previous = step_planned(pending.unit, chain.steps[pending.first_step - 2]);
        const fs::path saved = saved_program_path(settings, previous, lang);
        std::optional<std::string> program = read_file(saved);
        if (!program) {
            error = "cannot read the saved program " + display_path(saved) + " of " + previous.key;
        }
        return program;
    }
    return chain_state(chain, lang, pending.first_step - 1, &error);
}

// A step that ended without green: the workspace program becomes state_k.
std::optional<std::string> reset_program(const Chain& chain, Lang lang, std::size_t step,
                                         const fs::path& workspace) {
    std::string error;
    const std::optional<std::string> state = chain_state(chain, lang, step, &error);
    if (!state) {
        return error;
    }
    if (!write_file(program_path(workspace, lang), *state)) {
        return "cannot reset the workspace program to state_" + std::to_string(step);
    }
    return std::nullopt;
}

std::optional<std::string> run_steps(const PendingChain& pending, const RunSettings& settings,
                                     const fs::path& workspace, const StepRunner& run_step,
                                     const StepSink& sink) {
    const Chain& chain = *pending.chain;
    const Lang lang = arm_lang(pending.unit.arm);
    bool after_reset = pending.after_reset;
    // The workspace program comes from the corpus (not from the model) at the first step and
    // after a reset: azri-named-all converts it before the round 1 of that step.
    bool corpus_program = !pending.from_saved;
    for (std::size_t index = pending.first_step - 1; index < chain.steps.size(); ++index) {
        const ChainStep& step = chain.steps[index];
        Planned planned = step_planned(pending.unit, step);
        planned.starting_code = corpus_program;
        RunRecord record = run_step(step.task, planned, workspace);
        record.chain = ChainFields{chain.id, index + 1, after_reset, carried_failed(step, record)};
        // The saved program comes first and before any reset. Without it there is no
        // record, so a resume runs the step again instead of missing its program.
        if (std::optional<std::string> saved = save_program(settings, planned, lang, workspace)) {
            return saved;
        }
        std::optional<std::string> reset;
        corpus_program = false;
        if (!step_green(record)) {
            after_reset = true;
            corpus_program = true;
            reset = reset_program(chain, lang, index + 1, workspace);
        }
        sink(record);
        if (reset) {
            return reset;
        }
    }
    return std::nullopt;
}

}  // namespace

Planned step_planned(const Planned& unit, const ChainStep& step) {
    return Planned{unit.model, unit.arm, step.task.id,
                   unit.model + "/" + std::string(arm_name(unit.arm)) + "/" + step.task.id,
                   unit.order};
}

std::vector<PendingChain> pending_chains(const std::vector<Planned>& units,
                                         const std::vector<Chain>& chains,
                                         const RecordedRuns& recorded) {
    std::vector<PendingChain> pending;
    for (const Planned& unit : units) {
        const auto chain = std::find_if(chains.begin(), chains.end(),
                                        [&unit](const Chain& item) { return item.id == unit.task; });
        if (chain == chains.end()) {
            continue;
        }
        PendingChain next;
        next.unit = unit;
        next.chain = &*chain;
        std::size_t done = 0;
        const auto found = recorded.chain_steps.find(unit.key);
        if (found != recorded.chain_steps.end()) {
            for (const RecordedStep& step : found->second) {
                if (step.step != done + 1) {
                    break;  // a gap: the steps after it are not a prefix
                }
                ++done;
                next.after_reset = step.after_reset || !step.green;
                next.from_saved = step.green;
            }
        }
        if (done < chain->steps.size()) {
            next.first_step = done + 1;
            pending.push_back(next);
        }
    }
    return pending;
}

bool step_green(const RunRecord& record) {
    return record.status == "ok" && run_totals(record).green;
}

std::vector<std::string> carried_failed(const ChainStep& step, const RunRecord& record) {
    std::vector<std::string> names;
    if (record.rounds.empty()) {
        return names;
    }
    for (const std::string& name : record.rounds.back().failed) {
        if (std::find(step.carried.begin(), step.carried.end(), name) != step.carried.end()) {
            names.push_back(name);
        }
    }
    return names;
}

std::optional<std::string> chain_state(const Chain& chain, Lang lang, std::size_t k,
                                       std::string* error) {
    std::string unused;
    std::string& reason = error != nullptr ? *error : unused;
    std::optional<std::string> state =
        read_corpus_text(chain.project_dir / std::string(source_name(lang)));
    if (!state) {
        reason = "cannot read the program of the project '" + chain.project + "'";
        return std::nullopt;
    }
    for (std::size_t index = 0; index < k && index < chain.steps.size(); ++index) {
        std::string why;
        std::optional<std::string> next = apply_step(*state, chain.steps[index], lang, &why);
        if (!next) {
            reason = "the reference edits of " + chain.steps[index].task.id + " do not apply: " + why;
            return std::nullopt;
        }
        state = std::move(next);
    }
    return state;
}

fs::path saved_program_path(const RunSettings& settings, const Planned& step, Lang lang) {
    return settings.transcripts / utf8_path(key_dir(step.key) + extension_of(lang));
}

std::optional<std::string> run_chain_unit(const PendingChain& pending, const RunSettings& settings,
                                          const StepRunner& run_step, const StepSink& sink) {
    std::string error;
    const std::optional<std::string> program = start_program(pending, settings, error);
    if (!program) {
        return error;
    }
    const fs::path workspace = settings.work / utf8_path(key_dir(pending.unit.key));
    std::error_code code;
    fs::remove_all(workspace, code);
    code.clear();
    fs::create_directories(workspace, code);
    std::optional<std::string> failure;
    if (code) {
        failure = "cannot create the workspace " + display_path(workspace) + ": " + code.message();
    } else if (!write_file(program_path(workspace, arm_lang(pending.unit.arm)), *program)) {
        failure = "cannot write the program into the workspace " + display_path(workspace);
    } else {
        failure = run_steps(pending, settings, workspace, run_step, sink);
    }
    std::error_code ignored;
    if (!settings.keep) {
        fs::remove_all(workspace, ignored);
    }
    return failure;
}

}  // namespace azri::ai
