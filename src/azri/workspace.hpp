#pragma once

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

#include "azri/cli.hpp"

// The workspace behind `azri mcp` (Docs/reference/azri-mcp.md: "Workspace
// paths", "Item addresses", "Edits", "Transactions", "Out-of-band changes",
// "Explain", "Run limits").
//
// It caches every file it touched, keyed by the hash of its bytes: the text, the
// parse, the outline and the check result. Before a call touches a file it hashes
// the bytes on disk and reloads the file when they differ from the cache, so an
// edit re-checks exactly one file. The cache holds one entry per workspace file
// and drops an entry when its file disappears.
//
// Every reply is plain text; every line ends in LF. A refusal is `ok == false`
// and its first line is `refused: <reason>` (`refused: invalid path: <arg>`,
// `refused: hash required`, `refused: stale: <address> changed`, ...), preceded
// only by `reloaded <file>` lines.
namespace azri {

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
    Reply read(std::string_view file, std::optional<std::string_view> symbol,
               std::optional<std::string_view> lines);

    // `create`, `replace`, `insert_after` or `delete`. Outside a transaction the
    // edit is committed when the file has no error; inside one it is staged.
    Reply edit(const EditRequest& request);

    Reply begin(std::string author, std::optional<std::string> task);
    Reply commit();
    Reply rollback();
    bool in_transaction() const { return transaction_.has_value(); }

    // One file: its diagnostics or `ok`. None: every `.azr` file under the root
    // outside dot-directories, then `<n> files, <e> errors, <w> warnings`.
    // During a transaction a staged file is checked in its staged text.
    Reply check(std::optional<std::string_view> file);

    Reply explain(std::string_view file, std::string_view symbol);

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

    // `must_exist`: a missing file is the refusal `no such file: <file>`.
    Loaded load(std::string_view file, bool must_exist = false);
    std::string sync(const std::string& file, std::optional<std::string>& refusal);
    std::shared_ptr<Entry> view(const std::string& file) const;
    std::optional<std::string> disk_hash(const std::string& file) const;
    Reply apply(const Transaction& transaction, std::string prefix);
    Reply store(const std::string& file, const std::string& prefix,
                const std::shared_ptr<Entry>& entry);
    std::optional<std::string> write_files(const Transaction& transaction);
    Reply check_all();
    Reply execute(Command command, std::string_view file, std::span<const std::string_view> args);

    std::filesystem::path root_;
    std::string default_author_;
    std::map<std::string, std::shared_ptr<Entry>> cache_;  // the disk view, by workspace path
    std::optional<Transaction> transaction_;
    std::uint64_t step_limit_ = default_step_limit;
    CheckOptions check_options_;
};

}  // namespace azri
