#pragma once

#include <memory>
#include <vector>

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/program.hpp"
#include "azri/resolve.hpp"
#include "azri/source.hpp"
#include "azri/typecheck.hpp"

// The driver: the full static check of reference §8.1 as one call.
//
// Stages, in order: lex and parse, resolve, check_types (the overload with the
// SourceFile), check_ownership, layout. A stage runs only when every earlier
// stage reported no error (warnings do not stop it), so a later stage never
// reports a false error caused by an earlier one. Lexing and parsing are one
// stage: the parser always runs after the lexer, so lexical and syntax errors
// are reported together.
//
// Layout is the last stage: AZ-E0007 (the file differs from format_file of its
// tree, reference §1.8) is reported only when every other stage was clean. Its
// span is the whole file and its fix replaces the whole file.
//
// A program of several modules (M1, program.hpp) runs the same stages: each one
// over every module, dependencies first, and only when no module had an error in
// an earlier stage. Loading (AZ-E0207, AZ-E0209) belongs to the first stage.
namespace azri {

// The outcome of check_source. `diagnostics` holds every diagnostic of every
// stage that ran, in report order (render_text and render_json sort them).
//
// When no error was reported, `file`, `resolved` and `typed` are set. They are
// heap objects held by pointer on purpose: the maps of ResolvedProgram and
// TypedProgram are keyed by node addresses of `*file`, so moving a CheckResult
// moves the pointers and never an object they point into. They stay valid as
// long as the CheckResult that owns them, and as long as the SourceFile that
// was checked is not needed again by the caller. When an error was reported all
// three are null.
struct CheckResult {
    std::vector<Diagnostic> diagnostics;
    std::unique_ptr<ast::File> file;
    std::unique_ptr<ResolvedProgram> resolved;
    std::unique_ptr<TypedProgram> typed;

    bool has_errors() const;
};

// The static check of `azri check`. A hole is a task there: AZ-H0001 (severity
// `hole`), reported last and only for a program without errors, never an error.
// `options` carries the experiment-only call rule (typecheck.hpp); the default is
// the reference rule. One file on its own: its `use` lines are kept, never
// followed (check_program follows them).
CheckResult check_source(const SourceFile& source, const CheckOptions& options = {});

// The static check of `azri run`: check_source plus the run-only AZ-E0701
// (no `entry main`), reported through report_missing_entry before the
// ownership stage.
CheckResult check_source_for_run(const SourceFile& source, const CheckOptions& options = {});

// The static check of `azri test`. Like `azri run` (and unlike `azri check`) it
// refuses a program with a hole: each hole is AZ-E0111, an error.
CheckResult check_source_for_test(const SourceFile& source, const CheckOptions& options = {});

// Which command a program check is for: `run` adds AZ-E0701 for the root, and
// `run` and `test` refuse holes (AZ-E0111) where `check` lists them (AZ-H0001).
enum class CheckMode { check, run, test };

// The static check of the program rooted at `root` (modules, M1): load_program,
// then the stages above over every module. `root` must outlive the result. Each
// module keeps its own diagnostics, in report order; for a root without `use`
// lines they are exactly those of check_source, check_source_for_run or
// check_source_for_test.
Program check_program(const SourceFile& root, CheckMode mode, const CheckOptions& options = {});

// The stages of check_program over `program`, already loaded (load_program),
// for the incremental check of `azri mcp` (M1-4). A module whose `reused` flag
// is set must already hold the `file`, `resolved`, `typed` and diagnostics of a
// complete check without errors; no stage runs on it again, and the modules
// checked after it take its types as from a module checked in this run. A
// `reused` of another size than `program.modules` reuses nothing.
void check_loaded_program(Program& program, CheckMode mode, const std::vector<bool>& reused,
                          const CheckOptions& options = {});

// What check_program_cached ran, in modules: `checked` went through every stage,
// `context` only through the resolve and type stages.
struct CheckStats {
    std::size_t checked = 0;
    std::size_t context = 0;
};

// The stages of check_program over `program`, already loaded, for the module graph
// cache (M1-6, toolchain reference §8.6). A module whose `context` flag is set has
// a cached verdict: its text and everything it reaches are unchanged since a
// check of this build found it without a diagnostic, so it is resolved and typed
// (its dependents and the lowering need its types) and gets no ownership, layout
// or hole stage and no diagnostic of its own. `context` of another size than
// `program.modules` flags nothing. `stats` counts the modules per kind.
void check_program_cached(Program& program, CheckMode mode, const std::vector<bool>& context,
                          CheckStats& stats, const CheckOptions& options = {});

}  // namespace azri
