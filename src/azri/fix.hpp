#pragma once

#include <functional>
#include <iosfwd>
#include <memory>
#include <optional>
#include <string>

#include "azri/program.hpp"
#include "azri/source.hpp"

// `azri fix [--json] <file.azr>` (toolchain reference §8.1): applies the
// machine-applicable fixes (reference §7.2) of the program rooted at a file.
//
// A round checks the program as `azri check` does (no module graph cache), takes
// the fix of every error diagnostic except the guesses of AZ-E0201, AZ-E0207 and
// AZ-E0317 (warnings and holes never), selects per file, in source order, each
// fix whose edits overlap no earlier selected fix of that file (two edits that
// start at one offset overlap), applies them and checks again. When that check
// reports more errors in the whole program than the one before, the round is
// undone and its fixes are tried one at a time, each kept only when the next
// check reports fewer errors. Rounds repeat until one applies nothing, at most
// max_fix_rounds. Every round runs on the texts in memory; at the end each file
// whose bytes changed is written once. Nothing is run and no file is created.
namespace azri {

inline constexpr int max_fix_rounds = 64;

// Replaces the file at `path` with `text`; false when it cannot be written.
using FixWriter = std::function<bool(const std::string& path, const std::string& text)>;

struct FixOutcome {
    // The root as last checked and the program of that check, which points into
    // it: the diagnostics that remain.
    std::unique_ptr<SourceFile> root;
    Program program;
    // The first file that could not be written; the files after it are not
    // written either, and no line is printed for a fix in any of them.
    std::optional<std::string> unwritable;
};

// Fixes the program rooted at `root` and writes its changed files through
// `write`. `out` gets one line per applied fix, `path:line:column: fixed
// <code> (<title>)` at the fix's diagnostic in the text before its round, or
// under `json` one object per line with the keys file, line, column, code and
// title. The remaining diagnostics are the caller's to print.
FixOutcome fix_program(const SourceFile& root, bool json, const FixWriter& write,
                       std::ostream& out);

}  // namespace azri
