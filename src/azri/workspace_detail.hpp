#pragma once

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/index.hpp"
#include "azri/outline.hpp"
#include "azri/source.hpp"
#include "azri/workspace.hpp"

// What workspace.cpp and workspace_skeleton.cpp share: one cached version of one
// file and the helpers around it. Not a public API.
namespace azri {

namespace workspace_detail {

// One version of one file. `items` exists whenever the file lexes and parses,
// also when a later stage reported an error, so a staged file with a type error
// still has an outline. `checked` holds the full check; when the file does not
// parse it holds only the lex and parse diagnostics.
struct FileState {
    std::string hash;
    std::unique_ptr<SourceFile> source;  // on the heap: never moves while `checked` refers to it
    bool parses = false;
    std::vector<OutlineItem> items;
    CheckResult checked;
    std::optional<SymbolIndex> index;  // built by the first explain

    bool has_errors() const { return checked.has_errors(); }
};

// Lexes, parses and (when it parses) checks `text` as the file `file`, under the
// call rule of `options` (typecheck.hpp; experiment only).
FileState analyze(const std::string& file, std::string text, const CheckOptions& options = {});

// The rendered diagnostics of `state`.
std::string diagnostics_text(const FileState& state);

// `<prefix>refused: <reason>` and then `details`, as a failed Reply.
Reply refuse(const std::string& prefix, const std::string& reason, const std::string& details = {});

// The outline line of every item of `now` that is new or whose text changed;
// `old` is null for a new file.
std::string changed_items(const FileState* old, const FileState& now);

}  // namespace workspace_detail

struct Workspace::Entry : workspace_detail::FileState {
    explicit Entry(workspace_detail::FileState&& state)
        : workspace_detail::FileState(std::move(state)) {}
};

}  // namespace azri
