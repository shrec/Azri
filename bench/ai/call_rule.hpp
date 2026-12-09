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
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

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

// convert-calls (R1-3b, Docs/plans/2026-12-09-azri-r1-3-named-all.md §2 item 2). Experiment
// code like the rest of this file: the command is deleted by R1-3d.

// `text` written with named calls and in the canonical layout: convert_to_named_calls; when
// that changed the text and the result is not canonical (AZ-E0007), the layout of `azri fmt`
// (the library formatter); then checked once more under named_all: no AZ-E0107 and no AZ-E0007
// may remain. nullopt, with the reason (naming `name`) in `error`, otherwise. A text that needs
// no change is returned as it is, whatever its layout.
std::optional<std::string> convert_to_canonical_named_calls(std::string_view text,
                                                            std::string_view name,
                                                            std::string& error);

// The edit blocks (bench/ai/edits.hpp) that turn `before` into `after`: one FIND/REPLACE block
// per changed region of a line diff, each FIND with at least one unchanged context line and
// unique in the text it applies to, in order, one empty line between blocks. Identical texts
// give one block that replaces a unique line by itself (the format needs a block). nullopt,
// with the reason in `error`, when a text does not end with a LF, the diff is too large or no
// unique FIND exists.
std::optional<std::string> regenerate_edits(std::string_view before, std::string_view after,
                                            std::string& error);

// File mode: converts each file in place (text read with \r\n as \n). One line per file on
// `out`: `converted <file>`, `unchanged <file>`, `skipped <file>: call form is the subject`
// (first line `// expect:` naming AZ-E0107 or AZ-E0108) or `failed <file>: <reason>`; a file
// that cannot be converted is left unchanged. 0 when nothing failed, else 1.
int convert_calls_files(const std::vector<std::filesystem::path>& files, std::ostream& out);

// Corpus mode: converts the corpus under `root` (projects, tasks and chains as `validate`
// loads them): every project main.azr, every greenfield ref/main.azr, and for every brownfield
// task and chain step the states and the rewritten ref/main.azr.edits. All or nothing: every
// text is computed and checked in memory first; on a failure nothing is written, `out` names
// each file at fault as `failed <file>: <reason>` and the result is 1. On success one
// `converted <file>` line per written file, then `<n> files converted`, result 0.
int convert_calls_corpus(const std::filesystem::path& root, std::ostream& out);

// `convert-calls <file.azr>...` or `convert-calls --corpus <root>`: the result of the mode, or 2
// with the usage error in `usage_reason`.
int convert_calls_command(std::span<const std::string_view> args, std::ostream& out,
                          std::string& usage_reason);

}  // namespace azri::ai
