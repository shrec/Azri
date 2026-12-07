#pragma once

// MCP over stdio: JSON-RPC 2.0, one message per line (plan P2a-04). The loop knows
// nothing about AZRI tools; it validates arguments against each tool's input_schema
// and calls the handler.

#include <functional>
#include <istream>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

#include "azri/json.hpp"

namespace azri {

struct ToolResult {
    bool is_error;
    std::string text;
};

struct ToolSpec {
    std::string name;
    std::string description;
    Json input_schema;
    std::function<ToolResult(const Json& arguments)> handler;
};

struct ServerInfo {
    std::string name;
    std::string version;
};

// Reads one message per line from `in` until EOF and writes one flushed reply line
// per request to `out`; nothing else is written to `out`. Returns 0 at EOF after
// replying to every complete line (also a final line without a newline), 1 when
// `out` fails. `on_initialize` receives the client's clientInfo.name (empty when
// absent) when an `initialize` request arrives.
int serve_mcp(std::istream& in, std::ostream& out, std::vector<ToolSpec> tools, ServerInfo info,
              std::function<void(std::string_view client_name)> on_initialize = {});

}  // namespace azri
