#pragma once

// The eight tools of `azri mcp` (Docs/reference/azri-mcp.md): read, edit,
// transaction, check, test, run, explain and skeleton, each a thin handler over one
// Workspace. serve_mcp validates the arguments against each input schema before a
// handler runs; a Workspace refusal becomes a result with isError true.

#include <functional>
#include <string_view>
#include <vector>

#include "azri/mcp.hpp"
#include "azri/workspace.hpp"

namespace azri {

// The specs in the order above. Every handler calls `workspace`, which must
// outlive the specs.
std::vector<ToolSpec> mcp_tools(Workspace& workspace);

// The serve_mcp `on_initialize` callback: a non-empty clientInfo.name becomes the
// author of auto-committed edits and of a `begin` without an author. It never
// throws.
std::function<void(std::string_view client_name)> mcp_on_initialize(Workspace& workspace);

}  // namespace azri
