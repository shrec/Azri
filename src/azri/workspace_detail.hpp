#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/index.hpp"
#include "azri/outline.hpp"
#include "azri/resolve.hpp"
#include "azri/source.hpp"
#include "azri/typecheck.hpp"
#include "azri/workspace.hpp"

// What workspace.cpp, workspace_modules.cpp and workspace_skeleton.cpp share: one
// cached version of one file, the module results of the incremental check, and
// the helpers around them. Not a public API.
namespace azri {

namespace workspace_detail {

// [proposal] Bounds of one call: a larger file is refused.
constexpr std::uintmax_t kMaxFileBytes = 8u * 1024u * 1024u;
// A directory is listed up to this many entries, the program loader's bound.
constexpr std::size_t kMaxListedEntries = 4096;

// One version of one file. `items` exists whenever the file lexes and parses,
// also when a later stage reported an error, so a staged file with a type error
// still has an outline. `checked` holds the full check of the file on its own;
// when the file does not parse, or has `use` lines (module_root), it holds only
// the lex and parse diagnostics: such a file is checked as the root of its
// program (M1-4, Workspace::check_root).
struct FileState {
    std::string hash;
    std::unique_ptr<SourceFile> source;  // on the heap: never moves while `checked` refers to it
    bool parses = false;
    std::vector<OutlineItem> items;
    CheckResult checked;
    std::optional<SymbolIndex> index;  // built by the first explain
    std::string module_name;           // the module line's name; empty without one
    std::vector<std::string> uses;     // the module names of the `use` lines, in source order
    bool declares_pub = false;         // some item is `pub`

    bool has_errors() const { return checked.has_errors(); }
    bool module_root() const { return !uses.empty(); }
};

// Lexes and parses `text` as the file `file`: everything of FileState but `checked`
// (which then holds the lex and parse diagnostics only) and `index`.
FileState scan(const std::string& file, std::string text);

// scan, then (when it parses and has no `use` line) the check of the file on
// its own, under the call rule of `options` (typecheck.hpp; experiment only).
FileState analyze(const std::string& file, std::string text, const CheckOptions& options = {});

// The rendered diagnostics of `state`.
std::string diagnostics_text(const FileState& state);

// `<prefix>refused: <reason>` and then `details`, as a failed Reply.
Reply refuse(const std::string& prefix, const std::string& reason, const std::string& details = {});

// The outline line of every item of `now` that is new or whose text changed;
// `old` is null for a new file.
std::string changed_items(const FileState* old, const FileState& now);

// `read` with `view: "pub"` (D8) of `state`: render_pub_view, or for a file that
// does not parse its outline header and its diagnostics.
std::string pub_view_text(const FileState& state);

// "Workspace paths": relative, `/`-separated, ending in `.azr`, no empty, `.` or
// `..` segment, no segment ending in `.` or a space, no `\`, `:` or control byte.
bool valid_path(std::string_view path);

// The native path of the workspace path `file` under `root`.
std::filesystem::path native(const std::filesystem::path& root, std::string_view file);

enum class DiskState { missing, present, too_large, unreadable };

struct Disk {
    DiskState state;
    std::string bytes;
};

// The bytes of a regular file of at most kMaxFileBytes, or why there are none.
Disk read_disk(const std::filesystem::path& path);

// One module's check result in the incremental check (M1-4, "Incremental
// checking"). `key` is FNV-1a 64 of the module's text hash, its role (root of
// the program, or a module another one uses), its name and the `pub`-interface
// hash of every module it reaches. The resolution and types point into `file`
// and into the dependency ASTs that `deps` keeps alive. Only a module of a
// program without errors is kept.
struct ModuleResult {
    std::uint64_t key = 0;
    std::shared_ptr<const FileState> state;  // the text it was checked in
    std::unique_ptr<ast::File> file;
    std::unique_ptr<ResolvedProgram> resolved;
    std::unique_ptr<TypedProgram> typed;
    std::vector<Diagnostic> diagnostics;
    std::vector<std::shared_ptr<ModuleResult>> deps;  // the results its types point into
};

// One module of a checked program: its workspace path, the text it was checked
// in and its diagnostics.
struct CheckedModule {
    std::string path;
    std::shared_ptr<const FileState> state;
    std::vector<Diagnostic> diagnostics;
};

struct ProgramCheck {
    std::vector<CheckedModule> modules;  // dependencies first, the root last

    bool has_errors() const;
};

// The diagnostics found for one file over one or more checks, each once.
struct FileDiagnostics {
    std::shared_ptr<const FileState> state;
    std::vector<Diagnostic> diagnostics;
};

// The D6 edit gate's verdict (Workspace::gate).
struct GateResult {
    std::optional<std::string> refusal;  // a file could not be read, or a directory listed
    // Files with an error of their own, sorted: the edited ones, and modules of a
    // checked program that reach no edited file.
    std::vector<std::string> erroneous;
    std::vector<std::string> broken;  // files reaching an edited file with an error, sorted
    std::string erroneous_text;          // their diagnostics, file by file
    std::string broken_text;             // their diagnostics and use-site lines (D10)
    std::map<std::string, std::string> diagnostics;  // the rendered diagnostics of each edited file
};

// What the D10 lines of a `refused: breaks` refusal need (Workspace::gate).
struct BreakContext {
    std::map<std::string, const FileState*> edited;  // each edited file's new version
    std::map<std::string, const FileState*> before;  // its version before the edit; none when new
    // Each listed file of the edited files' directories -> the files it uses.
    std::map<std::string, std::vector<std::string>> uses_of;
};

// D10 for the dependent `file`, which has an error after the edit: per error line,
// sorted, one `  at <file>:<line>: <M>.<x> is defined at <def>:<line>` line per
// item of a directly used edited module the line names (`is not declared in
// <def>` when the edit removed it); a line naming none gets one `  at
// <file>:<line>: reaches <edited> through <file> -> ... -> <edited>` line per
// edited file `file` reaches, followed by `; ` and that file's changed `pub`
// items (changed_pub_items) when there are any.
std::string break_lines(const std::string& file, const FileState& state,
                        const std::vector<Diagnostic>& diagnostics, const BreakContext& context);

// The `pub` items of the edited file `path` the edit changed, in source order and
// comma-separated: `<M>.<x> is defined at <path>:<line>` for one that is new or
// whose interface lines (module_interface.hpp) changed, then `<M>.<x> is no
// longer pub in <path>` for one removed or made private.
std::string changed_pub_items(const std::string& path, const BreakContext& context);

// D9 and AZ-E0208: when `state` declares the `<kind> <name>` item without `pub`,
// the checker's AZ-E0208 message for `<module>.<name>`; nothing otherwise.
std::optional<std::string> private_item(const FileState& state, std::string_view kind,
                                        const std::string& module, const std::string& name);

}  // namespace workspace_detail

struct Workspace::Entry : workspace_detail::FileState {
    explicit Entry(workspace_detail::FileState&& state)
        : workspace_detail::FileState(std::move(state)) {}
};

}  // namespace azri
