#pragma once

// The green final program of an AZRI run, kept for the report (Docs/measurements/
// 2026-12-07-p3.md, section "Program size and parse time"). A run record holds only the
// line count of its program and `run` removes the workspace, so without this the report
// could not read the program of a task run. A chain step already saves its program the
// same way (chain_run.hpp, saved_program_path).

#include <filesystem>
#include <string>
#include <string_view>

#include "driver.hpp"

namespace azri::ai {

// <key with every / replaced by _>.azr: the file of a one-file AZRI program next to the
// transcripts. It is the name chain_run.hpp's saved_program_path gives a chain step.
std::string final_program_name(std::string_view key);

// After a task run (not a chain step, which saves its own program): writes main.azr of the
// workspace to <settings.transcripts>/final_program_name(key) when the run is an AZRI arm
// in the one-file form, ended with status `ok` and turned green. Nothing is written for any
// other run, and a program that cannot be read or written leaves no file: the report then
// prints n/a for it.
void save_final_program(const RunSettings& settings, const Planned& planned, ProgramForm form,
                        const std::filesystem::path& workspace, const RunRecord& record);

}  // namespace azri::ai
