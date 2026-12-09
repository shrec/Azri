#pragma once

// The call-rule arms of the AI benchmark (Docs/specs/2026-12-09-azri-regularity.md, §4):
// azri-named-all and azri-optional-names are azri-compact with a variant reference and the
// environment variable AZRI_CALL_RULE set for every child process of their runs (the model
// CLI, and every process the bench starts to build, test or grade the run). For
// azri-named-all the starting `.azr` files are first converted mechanically: the AZ-E0107
// fixes the checker emits under CallRule::named_all are applied until none remains.
// Experiment only: the arms, and this file, go when the experiment is decided.

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include "azri/typecheck.hpp"
#include "driver.hpp"
#include "lang.hpp"
#include "process.hpp"

namespace azri::ai {

// The environment variable the `azri` program reads its call rule from.
inline constexpr std::string_view call_rule_variable = "AZRI_CALL_RULE";

// Its value for `arm`: "named-all" or "optional-names"; nullopt for every other arm.
std::optional<std::string_view> arm_call_rule(Arm arm);

// The variables set in every child process of a run of `arm`: AZRI_CALL_RULE for the two
// call-rule arms, none for every other arm (so azri-compact never carries a rule).
Environment arm_environment(Arm arm);

// `tools` with the environment of `arm`'s runs: what a run builds and grades with.
Toolchain run_toolchain(Arm arm, const Toolchain& tools);

// The options of every in-process azri_core check of a run of `arm`: its call rule.
azri::CheckOptions arm_check_options(Arm arm);

// A usage-error reason when AZRI_CALL_RULE is already set in the environment of the bench
// itself (it would reach every child, the azri-compact control included); else nullopt.
std::optional<std::string> inherited_call_rule_error();

// The text of one `.azr` file with every call written with names: loop { check_source under
// named_all; take the first AZ-E0107 that carries a fix; apply_fix } until none remains,
// at most text.size() + 1 times. nullopt, with the reason (naming `name`) in `error`, when an
// AZ-E0107 without a fix remains, the cap is hit or a fix changes nothing. No hand edits and
// no partial result.
std::optional<std::string> convert_to_named_calls(std::string_view text, std::string_view name,
                                                  std::string& error);

// azri-named-all only: converts the program file `program` in place (a missing file, as in a
// greenfield workspace, is left alone). Every other arm gets its starting code unchanged.
// The reason on failure, nullopt otherwise.
std::optional<std::string> convert_start_program(Arm arm, const std::filesystem::path& program);

}  // namespace azri::ai
