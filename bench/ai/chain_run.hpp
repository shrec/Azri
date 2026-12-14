#pragma once

// `run --chains` (Docs/plans/2026-12-08-azri-p3-long-horizon.md, section Protocol;
// Docs/measurements/2026-12-07-p3.md, section Protocol, "Chains"). A chain unit is
// one (model, arm, chain): one workspace for all its steps, one fresh claude
// process per step (the existing run_one, never a second copy of it), the program
// carried on green and reset to state_k otherwise, one record per step.
//
// The units are scheduled by `schedule` of driver.hpp over the chain ids: a unit
// is a Planned whose `task` is the chain id and whose key is
// `<model>/<arm>/<chain>`. A step is a Planned whose task is the step id, whose
// key is `<model>/<arm>/<chain>-<k>` and whose `order` is its unit's.

#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "chains.hpp"
#include "driver.hpp"
#include "lang.hpp"

namespace azri::ai {

// A chain unit with steps still to run.
struct PendingChain {
    Planned unit;
    const Chain* chain = nullptr;
    std::size_t first_step = 1;  // 1-based: the first step without a record
    bool after_reset = false;    // an earlier step of the unit ended without green
    // First step above 1 only: true when the step before it ended green, so the unit
    // restarts from that step's saved program; false: from state_{first_step - 1}.
    bool from_saved = false;
};

// The step `step` of `unit`.
Planned step_planned(const Planned& unit, const ChainStep& step);

// The units that still have a step without a record, in schedule order. The steps
// recorded for a unit are 1..j (a gap ends the count); a unit with all its steps
// recorded is left out. A unit whose chain is not in `chains` is left out.
std::vector<PendingChain> pending_chains(const std::vector<Planned>& units,
                                         const std::vector<Chain>& chains,
                                         const RecordedRuns& recorded);

// A step is green when its record's status is `ok` and some round passed every
// hidden case. Anything else (a never-green run, `timeout`, `error`) resets.
bool step_green(const RunRecord& record);

// The names, in hidden order, of the failing hidden cases of the record's last
// round that are cases of carried_k (`step.carried`); empty without rounds.
std::vector<std::string> carried_failed(const ChainStep& step, const RunRecord& record);

// state_k of `lang`: the project's program with the reference edits (and, in the
// directory form, the new files) of steps 1..k applied in turn; nullopt with the
// reason in `error` when the program cannot be read or a reference does not apply.
std::optional<Program> chain_program(const Chain& chain, Lang lang, std::size_t k,
                                     std::string* error);
// The main.<ext> text of chain_program.
std::optional<std::string> chain_state(const Chain& chain, Lang lang, std::size_t k,
                                       std::string* error);

// <transcripts>/<step key with / replaced by _>.<ext> (azr, py or cpp): the program
// as the step left it, before any reset (one-file form).
std::filesystem::path saved_program_path(const RunSettings& settings, const Planned& step,
                                         Lang lang);
// <transcripts>/<step key with / replaced by _>/: the same for a directory-form
// program, holding every program file the step left in the workspace.
std::filesystem::path saved_program_dir(const RunSettings& settings, const Planned& step);

// Saves `program`, the workspace program as the step left it (read_session_program of
// program.hpp), to saved_program_path (one-file form) or saved_program_dir (directory
// form). An empty program removes the saved program: a step that left none saves none.
// Returns the reason the unit stops: nullopt `program` (a workspace file that cannot be
// read) gives "cannot read the workspace program <workspace>" and touches nothing, and
// a file that cannot be written gives "cannot write the saved program <path>".
std::optional<std::string> save_program(const RunSettings& settings, const Planned& step, Lang lang,
                                        ProgramForm form, const std::filesystem::path& workspace,
                                        const std::optional<ProgramFiles>& program);

// Runs one step in the unit's workspace; production passes run_one.
using StepRunner =
    std::function<RunRecord(const Task& task, const Planned& step, const std::filesystem::path& workspace)>;
// Receives each step's record as soon as the step is over.
using StepSink = std::function<void(const RunRecord& record)>;

// Runs the steps of `pending` from its first step on, in order, in one workspace
// (<work>/<unit key with / replaced by _>, made here and removed at the end unless
// settings.keep). Before the first step the workspace program is the saved program
// or state_{first_step - 1} (see PendingChain). After each step: the program is
// saved, a step that is not green gets state_k as the workspace program, the chain
// fields are set on the record (after_reset is true from the step after a reset
// on) and the record goes to `sink`. Returns the reason the unit stopped early (a
// workspace program that cannot be read or a saved program that cannot be written,
// which leave that step without a record; a saved program that cannot be read; a
// state that cannot be built), or nullopt when every step ran. A step that ends
// without green never stops the unit.
std::optional<std::string> run_chain_unit(const PendingChain& pending, const RunSettings& settings,
                                          const StepRunner& run_step, const StepSink& sink);

// The steps of one unit for run_unit_steps, the one step loop of chain units (run_chain_unit)
// and suite units (`run --suites`, suite_run.hpp). k is 1-based.
struct UnitSteps {
    std::string id;         // the chain or suite id: ChainFields::chain
    std::size_t count = 0;  // the unit's steps are 1..count
    ProgramForm form = ProgramForm::one_file;
    std::function<Planned(std::size_t k)> planned;
    // Runs step k in the workspace: its record without the chain fields.
    std::function<RunRecord(std::size_t k, const Planned& step,
                            const std::filesystem::path& workspace)>
        run;
    std::function<std::vector<std::string>(std::size_t k, const RunRecord& record)> carried_failed;
    // After a step that is not green: replaces the workspace program, or returns why the unit
    // stops. Empty: nothing is reset, the next step continues from the model's own program.
    std::function<std::optional<std::string>(std::size_t k, const std::filesystem::path& workspace)>
        reset{};
    // True: a step that left no program file still leaves an empty saved program directory, so
    // a resume can start from it (suites). False: it leaves no saved program (chains).
    bool keep_empty_saved = false;
};

// Runs steps first_step..count of `unit` in one workspace (<work>/<unit key with / replaced
// by _>, made here with `start` as its program and removed at the end unless settings.keep).
// After each step: the chain fields are set (after_reset is true from the step after one that
// was not green), the program is saved (save_program), `reset` runs when the step is not green,
// and the record goes to `sink`. Returns the reason the unit stopped early, as run_chain_unit.
std::optional<std::string> run_unit_steps(const Planned& unit, std::size_t first_step,
                                          bool after_reset, const ProgramFiles& start,
                                          const UnitSteps& steps, const RunSettings& settings,
                                          const StepSink& sink);

// The steps first..j that runs.jsonl records for the unit `key` (`<model>/<arm>/<id>`; a step
// before `first` is ignored and a gap ends the prefix) and what a resume needs of them. `first`
// is 1 for every chain and suite unit but a start suite's (suite_start.hpp, card OWN-5), whose
// steps begin at its start step.
struct RecordedPrefix {
    std::size_t steps = 0;     // j; first - 1 when step `first` has no record
    bool after_reset = false;  // step j+1 is after_reset: some step of first..j was not green
    bool last_green = false;   // step j was green
};
RecordedPrefix recorded_prefix(const RecordedRuns& recorded, std::string_view key,
                               std::size_t first = 1);

}  // namespace azri::ai
