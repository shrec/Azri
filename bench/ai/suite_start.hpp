#pragma once

// suite.json's optional "start" (card OWN-5; bench/ai/README.md, section "Start suites"): a
// local suite whose units begin at step s from a given program per language, so its steps
// measure extending an existing codebase written in a stated design.
//
// "start" is {"step": s, "dir": "<dir>"} with exactly those two keys: s an integer 2..steps,
// and <dir> plain names joined by `/`, relative to the suite's problem directory (`local`),
// naming a directory there. <problem>/<dir>/<python|cpp|azri>/ holds the start program of that
// language, read like a saved step program (read_program_files of program.hpp). Only the local
// form may hold "start"; in a fetched suite.json it is an unknown key. Steps before s are never
// run, recorded or judged, and every step keeps its checkpoint number: step k is judged on the
// tests of checkpoints 1..k and its task key is <id>-<k>.

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include "azri/json.hpp"
#include "lang.hpp"
#include "program.hpp"
#include "suites.hpp"

namespace azri::ai {

// Plain names (plain_file_name of cases.hpp, and not `.`) joined by `/`: a relative directory
// that is never absolute and never above its base (suite.json's `local` and start dir).
bool is_plain_relative_dir(std::string_view text);

// Reads the value `start` of suite.json's key "start" (nullptr: absent) into suite.start; the
// reason, naming the field and its value, when it is malformed. `suite` already holds its id,
// local and steps; `problem` is its problem directory.
std::optional<std::string> read_suite_start(const Json* start, bool local,
                                            const std::filesystem::path& problem, Suite& suite);

// The first step of the suite that runs and is judged: start.step, or 1 without "start".
std::size_t first_suite_step(const Suite& suite);

// `step <k> is before the start step <s> of <id>`: the refusal of judging a step before it.
std::string before_start_message(const Suite& suite, std::size_t step);

// <problem>/<start dir>/<python|cpp|azri>: the start program of `lang`; empty without "start".
std::filesystem::path suite_start_dir(const Suite& suite, const std::filesystem::path& data,
                                      Lang lang);

// The start program of `lang`. nullopt with `<id>: cannot read the start program directory
// <path>` in `error` when that directory is missing or a file in it cannot be read, and with
// `<id>: the start program directory <path> holds no <main.ext>` when it has no entry file.
std::optional<ProgramFiles> read_start_program(const Suite& suite,
                                               const std::filesystem::path& data, Lang lang,
                                               std::string& error);

}  // namespace azri::ai
