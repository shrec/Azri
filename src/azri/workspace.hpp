#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "azri/ast.hpp"
#include "azri/cli.hpp"
#include "azri/outline.hpp"

// The workspace behind `azri mcp` (Docs/reference/azri-mcp.md: "Workspace
// paths", "Item addresses", "Edits", "Transactions", "Out-of-band changes",
// "Explain", "Run limits", "Modules").
//
// It caches every file it touched, keyed by the hash of its bytes: the text, the
// parse, the outline and the check result. Before a call touches a file it hashes
// the bytes on disk and reloads the file when they differ from the cache. The
// cache holds one entry per workspace file and drops an entry when its file
// disappears.
//
// Modules (M1-4, Docs/specs/2026-12-08-azri-modules-m1.md D6, D8, D9): a file
// with `use` lines is checked as the root of its program, whose modules are the
// files of its directory it reaches. Each module's check result is kept in memory
// (at most one per file and role), keyed by its text hash and the `pub`-interface
// hashes of the modules it reaches, so an edit inside a body re-checks only its
// module and an edit of a `pub` signature also its dependents. An edit or commit
// is refused when a file of the directory that reaches an edited file has an
// error (`refused: breaks <files>`). A workspace without `use` lines behaves as
// before M1: each file is checked on its own.
//
// Every reply is plain text; every line ends in LF. A refusal is `ok == false`
// and its first line is `refused: <reason>` (`refused: invalid path: <arg>`,
// `refused: hash required`, `refused: stale: <address> changed`, ...), preceded
// only by `reloaded <file>` lines.
namespace azri {

namespace workspace_detail {
struct CheckedModule;
struct FileDiagnostics;
struct FileState;
struct GateResult;
struct ModuleResult;
struct ProgramCheck;
}  // namespace workspace_detail

struct Reply {
    bool ok;
    std::string text;
};

struct EditRequest {
    std::string file, op, symbol, hash, text;
};

class Workspace {
public:
    // "Run limits" [proposal]: VM instructions per `run`, and per test case of `test`.
    static constexpr std::uint64_t default_step_limit = 100'000'000;

    // This workspace's limit; starts at default_step_limit (tests lower it).
    void set_step_limit(std::uint64_t limit) { step_limit_ = limit; }
    std::uint64_t step_limit() const { return step_limit_; }

    // The call rule every file is checked under (experiment only, typecheck.hpp):
    // set once before serving; files already cached keep the rule they were checked under.
    void set_check_options(const CheckOptions& options) { check_options_ = options; }
    const CheckOptions& check_options() const { return check_options_; }

    explicit Workspace(std::filesystem::path root, std::string default_author = "unknown")
        : root_(std::move(root)), default_author_(std::move(default_author)) {}

    // The author of auto-committed edits and of a `begin` without one.
    void set_default_author(std::string author) { default_author_ = std::move(author); }

    // No symbol and no lines: the outline. `symbol`: its outline line and text.
    // `lines` (`"A-B"`): the header `<file> <hash16> A-B` and those lines.
    // `view` `"pub"` (D8): the outline header, the module line, then each `pub`
    // item's outline line followed by its contract lines, never body text.
    Reply read(std::string_view file, std::optional<std::string_view> symbol,
               std::optional<std::string_view> lines,
               std::optional<std::string_view> view = std::nullopt);

    // `create`, `replace`, `insert_after` or `delete`. Outside a transaction the
    // edit is committed when the file and every file reaching it through `use`
    // have no error; inside one it is staged.
    Reply edit(const EditRequest& request);

    Reply begin(std::string author, std::optional<std::string> task);
    Reply commit();
    Reply rollback();
    bool in_transaction() const { return transaction_.has_value(); }

    // One file: its diagnostics or `ok`; a file with `use` lines: the diagnostics
    // of every module of its program. None: every `.azr` file under the root
    // outside dot-directories, then `<n> files, <e> errors, <w> warnings`.
    // During a transaction a staged file is checked in its staged text.
    Reply check(std::optional<std::string_view> file);

    // The item's explain lines; for a file of a program also one `used: <file>:<line>`
    // line per line of another file naming a `pub` item, or `used: this file
    // only` for a private one. `<kind> M.x` explains item `x` of the used module M.
    Reply explain(std::string_view file, std::string_view symbol);

    // "Incremental checking" (M1-4): how many times the stages after parsing
    // (resolve, types, ownership, layout, holes) started on one module of a
    // program check, over the life of this workspace. A module served from its
    // kept result does not count; a file checked on its own does not either.
    std::uint64_t module_checks() const { return module_checks_; }

    // `azri skeleton FILE FN [--template NAME]` (toolchain reference §8.5) through
    // the library's insert_skeleton and the embedded catalog, written through the
    // edit path (committed, or staged in an open transaction). Success: the
    // template, the new part functions, the changed items and the AZ-H0001 task of
    // each new hole. A refusal changes nothing and carries the CLI's reason, the
    // diagnostics behind it and the candidate templates.
    Reply skeleton(std::string_view file, std::string_view function,
                   std::optional<std::string_view> template_name);

    // `azri run` / `azri test` of the file on disk through run_command, with
    // `step_limit`. Refused during a transaction (`commit or roll back first`).
    // Reply: `exit <code>`, the stdout, then `--- stderr` and the stderr when
    // that is not empty; reports name the workspace path. Each stream keeps at
    // most kMaxRunOutputBytes, then `... <n> more bytes not shown` (BoundedOutput).
    Reply run(std::string_view file, std::span<const std::string_view> args) {
        return execute(Command::run, file, args);
    }
    Reply test(std::string_view file) { return execute(Command::test, file, {}); }

private:
    struct Entry;  // one cached file version, defined in workspace.cpp

    struct Staged {
        std::shared_ptr<Entry> entry;
        std::optional<std::string> base;  // the disk hash when staged; none: no file
    };

    struct Transaction {
        std::string author;
        std::optional<std::string> task;
        std::map<std::string, Staged> files;  // by workspace path, so commit order is sorted
    };

    struct Loaded {
        std::string prefix;                  // `reloaded <file>` lines
        std::optional<std::string> refusal;  // the reason when the file cannot be used
        std::shared_ptr<Entry> entry;        // the current view; null when there is no file
    };

    // Candidate versions an edit or commit checks before writing, by workspace
    // path; they take the place of the staged and disk versions.
    using Overlay = std::map<std::string, std::shared_ptr<Entry>>;

    // `must_exist`: a missing file is the refusal `no such file: <file>`.
    Loaded load(std::string_view file, bool must_exist = false);
    std::string sync(const std::string& file, std::optional<std::string>& refusal);
    std::shared_ptr<Entry> view(const std::string& file) const;
    std::optional<std::string> disk_hash(const std::string& file) const;
    Reply apply(const Transaction& transaction, std::string prefix, bool gated = false);
    Reply store(const std::string& file, const std::string& prefix,
                const std::shared_ptr<Entry>& entry, bool gated = false);
    std::optional<std::string> write_files(const Transaction& transaction);
    Reply check_all();
    Reply execute(Command command, std::string_view file, std::span<const std::string_view> args);

    // workspace_modules.cpp (M1-4).
    // The overlay version of `file`, else the current one after `sync`.
    std::shared_ptr<Entry> current(const std::string& file, const Overlay& overlay,
                                   std::string& prefix, std::optional<std::string>& refusal);
    // The version of `file` without touching the cache: overlay, staged, cached
    // when the disk bytes still match, else a fresh scan; null without a file.
    // `problem`, when given, receives why a file that exists cannot be read
    // (`cannot read <file>`, `<file> is larger than <n> bytes`).
    std::shared_ptr<const workspace_detail::FileState> peek(
        const std::string& file, const Overlay& overlay,
        std::optional<std::string>* problem = nullptr) const;
    // The regular file names of the workspace directory `directory` (`` or
    // `dir/`) on disk, plus the staged and overlay files in it, sorted; nothing
    // when the directory cannot be listed to its end within `limit` entries.
    std::optional<std::vector<std::string>> directory_files(const std::string& directory,
                                                            std::size_t limit,
                                                            const Overlay& overlay) const;
    // The incremental check of the program rooted at `root` (module results kept
    // in `modules_`, counted in `module_checks_`).
    workspace_detail::ProgramCheck check_root(const std::string& root, const Overlay& overlay,
                                              std::string& prefix,
                                              std::optional<std::string>& refusal);
    // Adds the diagnostics of `root` (its program when it has `use` lines) to
    // `into`; the refusal when a file cannot be read.
    std::optional<std::string> collect(const std::string& root, const Overlay& overlay,
                                       std::map<std::string, workspace_detail::FileDiagnostics>& into,
                                       std::string& prefix);
    // D6: checks every file of the edited files' directories that reaches one.
    workspace_detail::GateResult gate(const Overlay& edited, std::string& prefix);
    // Whether an edit of `edited` can affect another file: an edited file declares
    // a `pub` item now or did before, or a loaded (cached, staged or edited) file
    // of an edited file's directory has `use` lines.
    bool may_have_dependents(const Overlay& edited) const;
    // The `use` edges of every file of the edited files' directories: `users`
    // (a file -> the files using it) and `uses_of` (a file -> the files it uses).
    // The refusal when a directory cannot be listed or a listed file read.
    std::optional<std::string> use_graph(const Overlay& edited,
                                         std::map<std::string, std::vector<std::string>>& users,
                                         std::map<std::string, std::vector<std::string>>& uses_of) const;
    // The rendered diagnostics of `file` in the program rooted at it.
    std::string program_diagnostics(const std::string& file, const Overlay& overlay,
                                    std::string& prefix);
    Reply check_program_reply(const std::string& file, std::string prefix);
    std::optional<Reply> explain_qualified(const std::string& file, const Entry& entry,
                                           std::string_view symbol, const std::string& prefix);
    Reply explain_in_program(const std::string& file, std::string prefix, const Entry& entry,
                             const OutlineItem& item);
    // D9: the `used:` lines of `item`; empty for a file outside any program.
    std::string used_lines(const std::string& file, const Entry& entry, const OutlineItem& item,
                           const ast::File* tree) const;

    std::filesystem::path root_;
    std::string default_author_;
    std::map<std::string, std::shared_ptr<Entry>> cache_;  // the disk view, by workspace path
    std::optional<Transaction> transaction_;
    std::uint64_t step_limit_ = default_step_limit;
    CheckOptions check_options_;
    // The kept module results, by workspace path and role (true: the root).
    std::map<std::pair<std::string, bool>, std::shared_ptr<workspace_detail::ModuleResult>>
        modules_;
    std::uint64_t module_checks_ = 0;
};

}  // namespace azri
