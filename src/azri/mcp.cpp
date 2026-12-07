#include "azri/mcp.hpp"

#include <algorithm>
#include <array>
#include <exception>
#include <optional>
#include <utility>

namespace azri {
namespace {

constexpr std::array<std::string_view, 4> kProtocolVersions{"2025-11-25", "2025-06-18", "2025-03-26",
                                                            "2024-11-05"};
constexpr std::string_view kDefaultProtocol = "2025-11-25";

constexpr int kParseError = -32700;
constexpr int kInvalidRequest = -32600;
constexpr int kMethodNotFound = -32601;
constexpr int kInvalidParams = -32602;

struct Server {
    std::vector<ToolSpec> tools;
    ServerInfo info;
    std::function<void(std::string_view)> on_initialize;
};

Json text_value(std::string_view text) { return Json::make_string(std::string(text)); }

Json envelope(Json id) {
    Json reply = Json::make_object();
    reply.set("jsonrpc", text_value("2.0"));
    reply.set("id", std::move(id));
    return reply;
}

Json make_result(Json id, Json result) {
    Json reply = envelope(std::move(id));
    reply.set("result", std::move(result));
    return reply;
}

Json make_error(Json id, int code, std::string_view message) {
    Json error = Json::make_object();
    error.set("code", Json::make_int(code));
    error.set("message", text_value(message));
    Json reply = envelope(std::move(id));
    reply.set("error", std::move(error));
    return reply;
}

Json tool_result(bool is_error, std::string_view text) {
    Json part = Json::make_object();
    part.set("type", text_value("text"));
    part.set("text", text_value(text));
    Json content = Json::make_array();
    content.push_back(std::move(part));
    Json result = Json::make_object();
    result.set("content", std::move(content));
    result.set("isError", Json::make_bool(is_error));
    return result;
}

// --- argument validation: the schema subset the plan uses ---

std::string_view schema_type(const Json& schema) {
    const Json* type = schema.find("type");
    return type != nullptr ? type->as_string().value_or(std::string_view{}) : std::string_view{};
}

std::optional<std::string> check_string(std::string_view key, const Json& value, const Json& schema) {
    if (!value.is_string()) return "argument " + std::string(key) + " must be a string";
    const Json* allowed = schema.find("enum");
    if (allowed == nullptr || !allowed->is_array()) return std::nullopt;
    std::string list;
    for (const Json& item : allowed->items()) {
        if (item.as_string() == value.as_string()) return std::nullopt;
        if (!list.empty()) list += ", ";
        list += std::string(item.as_string().value_or(std::string_view{}));
    }
    return "argument " + std::string(key) + " must be one of " + list;
}

std::optional<std::string> check_array(std::string_view key, const Json& value) {
    const bool strings = value.is_array() && std::ranges::all_of(value.items(), [](const Json& item) {
                             return item.is_string();
                         });
    if (strings) return std::nullopt;
    return "argument " + std::string(key) + " must be an array of strings";
}

std::optional<std::string> check_value(std::string_view key, const Json& value, const Json& schema) {
    const std::string_view type = schema_type(schema);
    if (type == "string") return check_string(key, value, schema);
    if (type == "array") return check_array(key, value);
    return "unsupported schema type for argument " + std::string(key);
}

std::optional<std::string> validate_arguments(const Json& schema, const Json& arguments) {
    if (const Json* required = schema.find("required"); required != nullptr) {
        for (const Json& key : required->items()) {
            const std::string_view name = key.as_string().value_or(std::string_view{});
            if (arguments.find(name) == nullptr) return "missing required argument " + std::string(name);
        }
    }
    const Json* properties = schema.find("properties");
    const Json* extra = schema.find("additionalProperties");
    const bool closed = extra != nullptr && extra->as_bool() == false;
    for (const auto& [key, value] : arguments.members()) {
        const Json* property = properties != nullptr ? properties->find(key) : nullptr;
        if (property == nullptr) {
            if (closed) return "unknown argument " + key;
            continue;
        }
        if (auto reason = check_value(key, value, *property)) return reason;
    }
    return std::nullopt;
}

// --- methods ---

std::string_view client_name(const Json* params) {
    const Json* info = params != nullptr ? params->find("clientInfo") : nullptr;
    const Json* name = info != nullptr ? info->find("name") : nullptr;
    return name != nullptr ? name->as_string().value_or(std::string_view{}) : std::string_view{};
}

std::string_view negotiated_version(const Json* params) {
    const Json* wanted = params != nullptr ? params->find("protocolVersion") : nullptr;
    const std::string_view version = wanted != nullptr ? wanted->as_string().value_or(std::string_view{}) : "";
    const auto known = std::ranges::find(kProtocolVersions, version);
    return known != kProtocolVersions.end() ? *known : kDefaultProtocol;
}

Json handle_initialize(const Server& server, Json id, const Json* params) {
    if (server.on_initialize) server.on_initialize(client_name(params));
    Json capabilities = Json::make_object();
    capabilities.set("tools", Json::make_object());
    Json info = Json::make_object();
    info.set("name", text_value(server.info.name));
    info.set("version", text_value(server.info.version));
    Json result = Json::make_object();
    result.set("protocolVersion", text_value(negotiated_version(params)));
    result.set("capabilities", std::move(capabilities));
    result.set("serverInfo", std::move(info));
    return make_result(std::move(id), std::move(result));
}

Json handle_tools_list(const Server& server, Json id) {
    Json tools = Json::make_array();
    for (const ToolSpec& spec : server.tools) {
        Json entry = Json::make_object();
        entry.set("name", text_value(spec.name));
        entry.set("description", text_value(spec.description));
        entry.set("inputSchema", spec.input_schema);
        tools.push_back(std::move(entry));
    }
    Json result = Json::make_object();
    result.set("tools", std::move(tools));
    return make_result(std::move(id), std::move(result));
}

Json run_tool(const ToolSpec& spec, const Json& arguments) {
    if (auto reason = validate_arguments(spec.input_schema, arguments)) {
        return tool_result(true, "invalid arguments: " + *reason);
    }
    try {
        const ToolResult result = spec.handler(arguments);
        return tool_result(result.is_error, result.text);
    } catch (const std::exception& error) {
        return tool_result(true, std::string("tool failed: ") + error.what());
    } catch (...) {
        return tool_result(true, "tool failed: unknown exception");
    }
}

Json handle_tools_call(const Server& server, Json id, const Json* params) {
    if (params == nullptr || !params->is_object()) {
        return make_error(std::move(id), kInvalidParams, "invalid params: object expected");
    }
    const Json* name = params->find("name");
    if (name == nullptr || !name->is_string()) {
        return make_error(std::move(id), kInvalidParams, "invalid params: name must be a string");
    }
    const std::string_view tool_name = name->as_string().value_or(std::string_view{});
    const auto spec = std::ranges::find(server.tools, tool_name, &ToolSpec::name);
    if (spec == server.tools.end()) {
        return make_error(std::move(id), kInvalidParams, "unknown tool: " + std::string(tool_name));
    }
    const Json* arguments = params->find("arguments");
    if (arguments != nullptr && !arguments->is_object()) {
        return make_error(std::move(id), kInvalidParams, "invalid params: arguments must be an object");
    }
    const Json none = Json::make_object();
    return make_result(std::move(id), run_tool(*spec, arguments != nullptr ? *arguments : none));
}

bool valid_id(const Json& id) { return id.is_null() || id.is_string() || id.is_number(); }

Json dispatch(const Server& server, Json id, std::string_view method, const Json* params) {
    if (method == "initialize") return handle_initialize(server, std::move(id), params);
    if (method == "ping") return make_result(std::move(id), Json::make_object());
    if (method == "tools/list") return handle_tools_list(server, std::move(id));
    if (method == "tools/call") return handle_tools_call(server, std::move(id), params);
    return make_error(std::move(id), kMethodNotFound, "method not found: " + std::string(method));
}

// The reply to one parsed message; nullopt for a notification.
std::optional<Json> handle_message(const Server& server, const Json& message) {
    if (!message.is_object()) {
        const char* why = message.is_array() ? "invalid request: batches are not supported"
                                             : "invalid request: message must be an object";
        return make_error(Json::make_null(), kInvalidRequest, why);
    }
    const Json* id = message.find("id");
    if (id != nullptr && !valid_id(*id)) {
        return make_error(Json::make_null(), kInvalidRequest, "invalid request: id must be a string, number or null");
    }
    Json reply_id = id != nullptr ? *id : Json::make_null();
    const Json* version = message.find("jsonrpc");
    if (version == nullptr || version->as_string() != std::optional<std::string_view>("2.0")) {
        return make_error(std::move(reply_id), kInvalidRequest, "invalid request: jsonrpc must be 2.0");
    }
    const Json* method = message.find("method");
    if (method == nullptr || !method->is_string()) {
        return make_error(std::move(reply_id), kInvalidRequest, "invalid request: method must be a string");
    }
    if (id == nullptr) return std::nullopt;
    return dispatch(server, std::move(reply_id), method->as_string().value_or(std::string_view{}),
                    message.find("params"));
}

}  // namespace

int serve_mcp(std::istream& in, std::ostream& out, std::vector<ToolSpec> tools, ServerInfo info,
              std::function<void(std::string_view client_name)> on_initialize) {
    const Server server{std::move(tools), std::move(info), std::move(on_initialize)};
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        std::string error;
        const std::optional<Json> message = parse_json(line, &error);
        std::optional<Json> reply;
        if (message) {
            reply = handle_message(server, *message);
        } else {
            reply = make_error(Json::make_null(), kParseError, "parse error: " + error);
        }
        if (!reply) continue;
        out << to_json(*reply) << '\n';
        out.flush();
        if (!out) return 1;
    }
    return 0;
}

}  // namespace azri
