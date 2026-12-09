// Case files of the AI benchmark (cases.hpp).

#include "cases.hpp"

#include <climits>
#include <cstddef>
#include <cstdint>
#include <set>

#include "azri/json.hpp"

namespace azri::ai {

// Plain: not empty, and no `/`, `\`, `:` or `..` anywhere in it.
bool plain_file_name(std::string_view name) {
    return !name.empty() && name.find_first_of("/\\:") == std::string_view::npos &&
           name.find("..") == std::string_view::npos;
}

namespace {

using azri::Json;

bool known_key(std::string_view key) {
    return key == "name" || key == "args" || key == "files" || key == "stdout" || key == "exit";
}

std::optional<std::string> read_strings(const Json* value, std::vector<std::string>& out) {
    if (value == nullptr || !value->is_array()) {
        return std::string("args must be an array of strings");
    }
    for (const Json& item : value->items()) {
        const std::optional<std::string_view> text = item.as_string();
        if (!text) {
            return std::string("args must be an array of strings");
        }
        out.emplace_back(*text);
    }
    return std::nullopt;
}

std::optional<std::string> read_files(const Json* value, Case& out) {
    if (value == nullptr || !value->is_object()) {
        return std::string("files must be an object whose values are strings");
    }
    for (const Json::Member& member : value->members()) {
        if (!plain_file_name(member.first)) {
            return "file name '" + member.first + "' is not plain";
        }
        const std::optional<std::string_view> text = member.second.as_string();
        if (!text) {
            return "file '" + member.first + "' must be a string";
        }
        out.files.emplace_back(member.first, std::string(*text));
    }
    return std::nullopt;
}

// Reads one case object into `out`; returns the reason it is invalid.
std::optional<std::string> read_case(const Json& value, Case& out) {
    if (!value.is_object()) {
        return std::string("not an object");
    }
    for (const Json::Member& member : value.members()) {
        if (!known_key(member.first)) {
            return "unknown key '" + member.first + "'";
        }
    }
    const Json* name = value.find("name");
    if (name == nullptr || !name->as_string() || name->as_string()->empty()) {
        return std::string("name must be a non-empty string");
    }
    out.name = std::string(*name->as_string());
    if (std::optional<std::string> reason = read_strings(value.find("args"), out.args)) {
        return reason;
    }
    if (std::optional<std::string> reason = read_files(value.find("files"), out)) {
        return reason;
    }
    const Json* expected = value.find("stdout");
    if (expected == nullptr || !expected->as_string()) {
        return std::string("stdout must be a string");
    }
    out.stdout_text = std::string(*expected->as_string());
    if (out.stdout_text.find('\r') != std::string::npos) {
        return std::string("stdout must not contain \\r");
    }
    const Json* exit_value = value.find("exit");
    std::optional<std::int64_t> code;
    if (exit_value != nullptr) {
        code = exit_value->as_int64();
    }
    if (!code || *code < INT_MIN || *code > INT_MAX) {
        return std::string("exit must be an integer");
    }
    out.exit_code = static_cast<int>(*code);
    return std::nullopt;
}

}  // namespace

std::optional<std::vector<Case>> parse_cases(std::string_view json, std::string* error) {
    const auto fail = [error](std::string reason) -> std::optional<std::vector<Case>> {
        if (error != nullptr) {
            *error = std::move(reason);
        }
        return std::nullopt;
    };
    std::string parse_error;
    const std::optional<Json> root = parse_json(json, &parse_error);
    if (!root) {
        return fail("invalid JSON: " + parse_error);
    }
    if (!root->is_array()) {
        return fail("a case file must be a JSON array");
    }
    std::vector<Case> cases;
    std::set<std::string> names;
    for (std::size_t index = 0; index < root->items().size(); ++index) {
        Case item;
        const std::optional<std::string> reason = read_case(root->items()[index], item);
        const std::string label = "case " + std::to_string(index + 1) +
                                  (item.name.empty() ? std::string() : " '" + item.name + "'");
        if (reason) {
            return fail(label + ": " + *reason);
        }
        if (!names.insert(item.name).second) {
            return fail(label + ": duplicate name");
        }
        cases.push_back(std::move(item));
    }
    return cases;
}

std::string normalize_newlines(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t index = 0; index < text.size(); ++index) {
        if (text[index] == '\r' && index + 1 < text.size() && text[index + 1] == '\n') {
            continue;
        }
        out += text[index];
    }
    return out;
}

}  // namespace azri::ai
