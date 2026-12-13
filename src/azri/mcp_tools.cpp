#include "azri/mcp_tools.hpp"

#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include "azri/json.hpp"

namespace azri {
namespace {

// Input schemas, exactly the tool table of Docs/reference/azri-mcp.md: type
// object, no unknown argument, the required ones listed. Like the descriptions,
// their bytes count against the 20k-token budget, so they stay short.
constexpr std::string_view kReadSchema =
    R"({"type":"object","properties":{"file":{"type":"string"},"symbol":{"type":"string"},"lines":{"type":"string"},"view":{"type":"string","enum":["pub"]}},"required":["file"],"additionalProperties":false})";
constexpr std::string_view kEditSchema =
    R"({"type":"object","properties":{"file":{"type":"string"},"op":{"type":"string","enum":["create","replace","insert_after","delete"]},"symbol":{"type":"string"},"hash":{"type":"string"},"text":{"type":"string"}},"required":["file","op"],"additionalProperties":false})";
constexpr std::string_view kTransactionSchema =
    R"({"type":"object","properties":{"op":{"type":"string","enum":["begin","commit","rollback"]},"author":{"type":"string"},"task":{"type":"string"}},"required":["op"],"additionalProperties":false})";
constexpr std::string_view kCheckSchema =
    R"({"type":"object","properties":{"file":{"type":"string"}},"additionalProperties":false})";
constexpr std::string_view kTestSchema =
    R"({"type":"object","properties":{"file":{"type":"string"}},"required":["file"],"additionalProperties":false})";
constexpr std::string_view kRunSchema =
    R"({"type":"object","properties":{"file":{"type":"string"},"args":{"type":"array","items":{"type":"string"}},"stdin":{"type":"string"}},"required":["file"],"additionalProperties":false})";
constexpr std::string_view kExplainSchema =
    R"({"type":"object","properties":{"file":{"type":"string"},"symbol":{"type":"string"}},"required":["file","symbol"],"additionalProperties":false})";
constexpr std::string_view kSkeletonSchema =
    R"({"type":"object","properties":{"file":{"type":"string"},"function":{"type":"string"},"template":{"type":"string"}},"required":["file","function"],"additionalProperties":false})";

constexpr const char* kReadDescription =
    "Read an AZRI file (path relative to the workspace root, ending in .azr). Without symbol "
    "and lines: the outline, one `<address> <first>-<last> <hash>` line per item, addresses "
    "like `fn name`, `struct Name`, `test name`. symbol: that item's outline line and text. "
    "lines \"A-B\": those lines. view \"pub\": the pub items with their contracts, no bodies.";
constexpr const char* kEditDescription =
    "Change a file by item. create: text is the whole new file. replace, insert_after, "
    "delete: symbol is an item address and hash its current hash from read; replace and "
    "insert_after put the items in text in place of or after it. The result must parse and "
    "is stored formatted. Outside a transaction it commits only without errors, also in the "
    "files that use it.";
constexpr const char* kTransactionDescription =
    "begin (optional author, task) stages later edits; commit writes them all, refused while "
    "any staged file or a file using one has an error; rollback drops them. run and test wait "
    "for commit or rollback.";
constexpr const char* kCheckDescription =
    "Check one file (with use lines: its whole program), or every .azr file under the root "
    "without file. Replies diagnostics or ok; inside a transaction staged text is checked.";
constexpr const char* kTestDescription =
    "Run every test case of a file like `azri test`. Replies `exit <code>`, the stdout, then "
    "`--- stderr` and the stderr when not empty; each cut at 16384 bytes.";
constexpr const char* kRunDescription =
    "Run entry main of a file like `azri run` with args; stdin is the text read_stdin() "
    "reads (default empty). Replies `exit <code>`, the stdout, then `--- stderr` and the "
    "stderr when not empty; each cut at 16384 bytes. Over 100000000 VM steps panics "
    "AZ-P0010.";
constexpr const char* kExplainDescription =
    "Explain an item of an error-free file: signature, effects, requires, ensures, calls, "
    "called by, used by, owns, borrows; in a program, `used: <file>:<line>` per use of a pub "
    "item. symbol `fn M.x` explains x of a used module M.";
constexpr const char* kSkeletonDescription =
    "Fill a fn whose body is only `hole` with a catalog template: its structure plus part fns "
    "holding `hole`. template picks one (default: the one that matches). Replies the parts and "
    "their holes (expected type, scope, effects). A refusal changes nothing.";

Json schema(std::string_view text) {
    std::optional<Json> parsed = parse_json(text);
    if (!parsed) {
        throw std::logic_error("azri mcp: malformed tool schema");
    }
    return std::move(*parsed);
}

// serve_mcp has already checked every argument's type, so a present key is a string.
std::string_view text_of(const Json& arguments, std::string_view key) {
    const Json* value = arguments.find(key);
    return value != nullptr ? value->as_string().value_or(std::string_view{}) : std::string_view{};
}

std::optional<std::string_view> optional_text(const Json& arguments, std::string_view key) {
    const Json* value = arguments.find(key);
    return value != nullptr ? value->as_string() : std::nullopt;
}

ToolResult result(Reply reply) {
    return ToolResult{!reply.ok, std::move(reply.text)};
}

ToolResult edit(Workspace& workspace, const Json& arguments) {
    return result(workspace.edit(EditRequest{
        std::string(text_of(arguments, "file")), std::string(text_of(arguments, "op")),
        std::string(text_of(arguments, "symbol")), std::string(text_of(arguments, "hash")),
        std::string(text_of(arguments, "text"))}));
}

ToolResult transaction(Workspace& workspace, const Json& arguments) {
    const std::string_view op = text_of(arguments, "op");
    if (op == "begin") {
        const std::optional<std::string_view> task = optional_text(arguments, "task");
        return result(workspace.begin(std::string(text_of(arguments, "author")),
                                      task ? std::optional<std::string>(*task) : std::nullopt));
    }
    if (op == "commit") {
        return result(workspace.commit());
    }
    if (op == "rollback") {
        return result(workspace.rollback());
    }
    return ToolResult{true, "refused: unknown op " + std::string(op) + "\n"};
}

ToolResult run(Workspace& workspace, const Json& arguments) {
    std::vector<std::string_view> args;
    if (const Json* list = arguments.find("args"); list != nullptr) {
        for (const Json& item : list->items()) {
            args.push_back(item.as_string().value_or(std::string_view{}));
        }
    }
    // An absent `stdin` is an empty standard input.
    return result(workspace.run(text_of(arguments, "file"), args, text_of(arguments, "stdin")));
}

}  // namespace

std::vector<ToolSpec> mcp_tools(Workspace& workspace) {
    Workspace* const ws = &workspace;
    std::vector<ToolSpec> tools;
    tools.push_back({"read", kReadDescription, schema(kReadSchema), [ws](const Json& arguments) {
                         return result(ws->read(text_of(arguments, "file"),
                                                optional_text(arguments, "symbol"),
                                                optional_text(arguments, "lines"),
                                                optional_text(arguments, "view")));
                     }});
    tools.push_back({"edit", kEditDescription, schema(kEditSchema),
                     [ws](const Json& arguments) { return edit(*ws, arguments); }});
    tools.push_back({"transaction", kTransactionDescription, schema(kTransactionSchema),
                     [ws](const Json& arguments) { return transaction(*ws, arguments); }});
    tools.push_back({"check", kCheckDescription, schema(kCheckSchema), [ws](const Json& arguments) {
                         return result(ws->check(optional_text(arguments, "file")));
                     }});
    tools.push_back({"test", kTestDescription, schema(kTestSchema), [ws](const Json& arguments) {
                         return result(ws->test(text_of(arguments, "file")));
                     }});
    tools.push_back({"run", kRunDescription, schema(kRunSchema),
                     [ws](const Json& arguments) { return run(*ws, arguments); }});
    tools.push_back({"explain", kExplainDescription, schema(kExplainSchema),
                     [ws](const Json& arguments) {
                         return result(ws->explain(text_of(arguments, "file"),
                                                   text_of(arguments, "symbol")));
                     }});
    tools.push_back({"skeleton", kSkeletonDescription, schema(kSkeletonSchema),
                     [ws](const Json& arguments) {
                         return result(ws->skeleton(text_of(arguments, "file"),
                                                    text_of(arguments, "function"),
                                                    optional_text(arguments, "template")));
                     }});
    return tools;
}

std::function<void(std::string_view client_name)> mcp_on_initialize(Workspace& workspace) {
    return [ws = &workspace](std::string_view client_name) {
        if (client_name.empty()) {
            return;
        }
        try {
            ws->set_default_author(std::string(client_name));
        } catch (const std::bad_alloc&) {
            // The only possible failure: the author stays as it was, and serve_mcp
            // still answers the initialize request.
        }
    };
}

}  // namespace azri
