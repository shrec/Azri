#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The workspace behind `azri mcp` (Docs/plans/2026-12-07-azri-p2a.md, "Workspace
// paths", "Item addresses", "Edits", "Transactions", "Out-of-band changes",
// "Explain").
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
    explicit Workspace(std::filesystem::path root, std::string default_author = "unknown");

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
    bool in_transaction() const;

    // One file: its diagnostics or `ok`. None: every `.azr` file under the root
    // outside dot-directories, then `<n> files, <e> errors, <w> warnings`.
    // During a transaction a staged file is checked in its staged text.
    Reply check(std::optional<std::string_view> file);

    Reply explain(std::string_view file, std::string_view symbol);

    // P2a-05 adds receipts to commit; P2a-06 adds run/test via run_command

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

    Loaded load(std::string_view file);
    std::string sync(const std::string& file, std::optional<std::string>& refusal);
    std::shared_ptr<Entry> view(const std::string& file) const;
    std::optional<std::string> disk_hash(const std::string& file) const;
    Reply apply(const Transaction& transaction, std::string prefix);
    std::optional<std::string> write_files(const Transaction& transaction);
    Reply check_all();

    std::filesystem::path root_;
    std::string default_author_;
    std::map<std::string, std::shared_ptr<Entry>> cache_;  // the disk view, by workspace path
    std::optional<Transaction> transaction_;
};

}  // namespace azri
