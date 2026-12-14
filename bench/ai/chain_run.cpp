// `run --chains`: chain units, carry and reset, per-step records (chain_run.hpp).

#include "chain_run.hpp"

#include <algorithm>
#include <system_error>
#include <utility>
#include <vector>

#include "files.hpp"
#include "process.hpp"
#include "program.hpp"

namespace azri::ai {

namespace fs = std::filesystem;

namespace {

std::string extension_of(Lang lang) {
    const std::string name(source_name(lang));
    return name.substr(name.find('.'));
}

// Replaces every program file of the workspace with `files`, so a file the model
// added does not outlive a reset; the reason when a file cannot be written.
std::optional<std::string> put_program(const fs::path& workspace, Lang lang,
                                       const ProgramFiles& files) {
    remove_program_files(workspace, lang);
    return write_program_files(files, workspace);
}

// The program of the workspace before the first pending step; `error` says why not.
std::optional<ProgramFiles> start_program(const PendingChain& pending, const RunSettings& settings,
                                          std::string& error) {
    const Chain& chain = *pending.chain;
    const Lang lang = arm_lang(pending.unit.arm);
    if (pending.from_saved && pending.first_step > 1) {
        const Planned previous = step_planned(pending.unit, chain.steps[pending.first_step - 2]);
        const bool directory = chain.form(lang) == ProgramForm::directory;
        const fs::path saved = directory ? saved_program_dir(settings, previous)
                                         : saved_program_path(settings, previous, lang);
        std::optional<ProgramFiles> program;
        if (directory) {
            program = read_program_files(saved, lang);
        } else if (std::optional<std::string> text = read_file(saved)) {
            program = ProgramFiles{{std::string(source_name(lang)), std::move(*text)}};
        }
        if (!program || program->empty()) {
            error = "cannot read the saved program " + display_path(saved) + " of " + previous.key;
            return std::nullopt;
        }
        return program;
    }
    std::optional<Program> state = chain_program(chain, lang, pending.first_step - 1, &error);
    if (!state) {
        return std::nullopt;
    }
    return std::move(state->files);
}

// A step that ended without green: the workspace program becomes state_k.
std::optional<std::string> reset_program(const Chain& chain, Lang lang, std::size_t step,
                                         const fs::path& workspace) {
    std::string error;
    const std::optional<Program> state = chain_program(chain, lang, step, &error);
    if (!state) {
        return error;
    }
    if (put_program(workspace, lang, state->files)) {
        return "cannot reset the workspace program to state_" + std::to_string(step);
    }
    return std::nullopt;
}

std::optional<std::string> run_steps(Arm arm, std::size_t first_step, bool after_reset,
                                     const UnitSteps& steps, const RunSettings& settings,
                                     const fs::path& workspace, const StepSink& sink) {
    const Lang lang = arm_lang(arm);
    for (std::size_t k = first_step; k <= steps.count; ++k) {
        const Planned planned = steps.planned(k);
        RunRecord record = steps.run(k, planned, workspace);
        record.chain = ChainFields{steps.id, k, after_reset, steps.carried_failed(k, record)};
        // The saved program comes first and before any reset. Without it there is no
        // record, so a resume runs the step again instead of missing its program. A
        // workspace program that cannot be read stops the unit the same way.
        const std::optional<ProgramFiles> program = read_session_program(workspace, lang, steps.form);
        if (std::optional<std::string> saved =
                save_program(settings, planned, lang, steps.form, workspace, program)) {
            return saved;
        }
        if (steps.keep_empty_saved && program->empty()) {
            std::error_code code;
            const fs::path empty = saved_program_dir(settings, planned);
            fs::create_directories(empty, code);
            if (code) {
                return "cannot write the saved program " + display_path(empty);
            }
        }
        std::optional<std::string> reset;
        if (!step_green(record)) {
            after_reset = true;
            if (steps.reset) {
                reset = steps.reset(k, workspace);
            }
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
        const RecordedPrefix prefix = recorded_prefix(recorded, unit.key);
        next.after_reset = prefix.after_reset;
        next.from_saved = prefix.last_green;
        if (prefix.steps < chain->steps.size()) {
            next.first_step = prefix.steps + 1;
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

std::optional<Program> chain_program(const Chain& chain, Lang lang, std::size_t k,
                                     std::string* error) {
    std::string unused;
    std::string& reason = error != nullptr ? *error : unused;
    std::vector<std::string> problems;
    std::optional<Program> state = read_program(chain.project_dir, lang, problems);
    if (!state) {
        reason = "cannot read the program of the project '" + chain.project + "'";
        return std::nullopt;
    }
    for (std::size_t index = 0; index < k && index < chain.steps.size(); ++index) {
        ApplyFailure failure;
        std::optional<Program> next = apply_step(*state, chain.steps[index], lang, &failure);
        if (!next) {
            const std::string why = state->form == ProgramForm::directory
                                        ? display_path(failure.path) + ": " + failure.reason
                                        : failure.reason;
            reason = "the reference edits of " + chain.steps[index].task.id + " do not apply: " + why;
            return std::nullopt;
        }
        state = std::move(next);
    }
    return state;
}

std::optional<std::string> chain_state(const Chain& chain, Lang lang, std::size_t k,
                                       std::string* error) {
    const std::optional<Program> state = chain_program(chain, lang, k, error);
    const std::string entry(source_name(lang));
    if (!state || !state->files.contains(entry)) {
        return std::nullopt;
    }
    return state->files.at(entry);
}

fs::path saved_program_path(const RunSettings& settings, const Planned& step, Lang lang) {
    return settings.transcripts / utf8_path(key_dir(step.key) + extension_of(lang));
}

fs::path saved_program_dir(const RunSettings& settings, const Planned& step) {
    return settings.transcripts / utf8_path(key_dir(step.key));
}

std::optional<std::string> save_program(const RunSettings& settings, const Planned& step, Lang lang,
                                        ProgramForm form, const fs::path& workspace,
                                        const std::optional<ProgramFiles>& program) {
    if (!program) {  // before any removal: the saved program of an earlier run stays
        return "cannot read the workspace program " + display_path(workspace);
    }
    std::error_code ignored;
    const bool directory = form == ProgramForm::directory;
    const fs::path target =
        directory ? saved_program_dir(settings, step) : saved_program_path(settings, step, lang);
    if (directory) {
        fs::remove_all(target, ignored);
    }
    if (program->empty()) {
        fs::remove(target, ignored);
        return std::nullopt;
    }
    fs::create_directories(directory ? target : target.parent_path(), ignored);
    // The one-file form holds only main.<ext> (read_session_program).
    const bool written = directory ? !write_program_files(*program, target).has_value()
                                   : write_file(target, program->begin()->second);
    if (!written) {
        return "cannot write the saved program " + display_path(target);
    }
    return std::nullopt;
}

std::optional<std::string> run_chain_unit(const PendingChain& pending, const RunSettings& settings,
                                          const StepRunner& run_step, const StepSink& sink) {
    std::string error;
    const std::optional<ProgramFiles> program = start_program(pending, settings, error);
    if (!program) {
        return error;
    }
    const Chain& chain = *pending.chain;
    const Lang lang = arm_lang(pending.unit.arm);
    UnitSteps steps;
    steps.id = chain.id;
    steps.count = chain.steps.size();
    steps.form = chain.form(lang);
    steps.planned = [&](std::size_t k) { return step_planned(pending.unit, chain.steps[k - 1]); };
    steps.run = [&](std::size_t k, const Planned& step, const fs::path& workspace) {
        return run_step(chain.steps[k - 1].task, step, workspace);
    };
    steps.carried_failed = [&](std::size_t k, const RunRecord& record) {
        return carried_failed(chain.steps[k - 1], record);
    };
    steps.reset = [&](std::size_t k, const fs::path& workspace) {
        return reset_program(chain, lang, k, workspace);
    };
    return run_unit_steps(pending.unit, pending.first_step, pending.after_reset, *program, steps,
                          settings, sink);
}

std::optional<std::string> run_unit_steps(const Planned& unit, std::size_t first_step,
                                          bool after_reset, const ProgramFiles& start,
                                          const UnitSteps& steps, const RunSettings& settings,
                                          const StepSink& sink) {
    const fs::path workspace = settings.work / utf8_path(key_dir(unit.key));
    std::error_code code;
    fs::remove_all(workspace, code);
    code.clear();
    fs::create_directories(workspace, code);
    std::optional<std::string> failure;
    if (code) {
        failure = "cannot create the workspace " + display_path(workspace) + ": " + code.message();
    } else if (write_program_files(start, workspace)) {
        failure = "cannot write the program into the workspace " + display_path(workspace);
    } else {
        failure = run_steps(unit.arm, first_step, after_reset, steps, settings, workspace, sink);
    }
    std::error_code ignored;
    if (!settings.keep) {
        fs::remove_all(workspace, ignored);
    }
    return failure;
}

RecordedPrefix recorded_prefix(const RecordedRuns& recorded, std::string_view key,
                               std::size_t first) {
    RecordedPrefix prefix;
    prefix.steps = first - 1;
    const auto found = recorded.chain_steps.find(key);
    if (found == recorded.chain_steps.end()) {
        return prefix;
    }
    for (const RecordedStep& step : found->second) {
        if (step.step < first) {
            continue;  // before the unit's first step: never part of the prefix
        }
        if (step.step != prefix.steps + 1) {
            break;  // a gap: the steps after it are not a prefix
        }
        ++prefix.steps;
        prefix.after_reset = step.after_reset || !step.green;
        prefix.last_green = step.green;
    }
    return prefix;
}

}  // namespace azri::ai
