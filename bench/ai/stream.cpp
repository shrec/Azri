// Claude stream-json events (stream.hpp).

#include "stream.hpp"

#include <array>
#include <cstddef>
#include <optional>
#include <string>

#include "azri/json.hpp"

namespace azri::ai {

namespace {

constexpr std::string_view code_prefix = "AZ-";
constexpr std::size_t code_length = 8;  // AZ-E0301

std::int64_t count_of(const Json* object, std::string_view key) {
    if (object == nullptr) {
        return 0;
    }
    const Json* value = object->find(key);
    if (value == nullptr) {
        return 0;
    }
    return value->as_int64().value_or(0);
}

bool has_type(const Json& value, std::string_view type) {
    const Json* field = value.find("type");
    return field != nullptr && field->is_string() && *field->as_string() == type;
}

// The text of every tool_result block of a `user` event.
void collect_tool_texts(const Json& event, std::vector<std::string>& texts) {
    const Json* message = event.find("message");
    const Json* content = message == nullptr ? nullptr : message->find("content");
    if (content == nullptr) {
        return;
    }
    for (const Json& block : content->items()) {
        const Json* inner = has_type(block, "tool_result") ? block.find("content") : nullptr;
        if (inner == nullptr) {
            continue;
        }
        if (inner->is_string()) {
            texts.emplace_back(*inner->as_string());
        }
        for (const Json& part : inner->items()) {
            const Json* text = part.find("text");
            if (text != nullptr && text->is_string()) {
                texts.emplace_back(*text->as_string());
            }
        }
    }
}

bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

// True when `text` holds AZ-[EWP][0-9]{4} at `at`.
bool code_at(std::string_view text, std::size_t at) {
    if (at + code_length > text.size()) {
        return false;
    }
    const char kind = text[at + code_prefix.size()];
    if (kind != 'E' && kind != 'W' && kind != 'P') {
        return false;
    }
    for (std::size_t index = code_prefix.size() + 1; index < code_length; ++index) {
        if (!is_digit(text[at + index])) {
            return false;
        }
    }
    return true;
}

bool has_subtype(const Json& value, std::string_view subtype) {
    const Json* field = value.find("subtype");
    return field != nullptr && field->is_string() && *field->as_string() == subtype;
}

std::string_view trimmed(std::string_view text) {
    constexpr std::string_view blanks = " \t\r\n";
    const std::size_t first = text.find_first_not_of(blanks);
    if (first == std::string_view::npos) {
        return {};
    }
    return text.substr(first, text.find_last_not_of(blanks) - first + 1);
}

// True for a tool_use block that runs the visible tests: Bash with the command
// `bash test.sh` (trimmed), or the azri test tool.
bool is_self_test(const Json& block) {
    if (!has_type(block, "tool_use")) {
        return false;
    }
    const Json* name = block.find("name");
    if (name == nullptr || !name->is_string()) {
        return false;
    }
    if (*name->as_string() == "mcp__azri__test") {
        return true;
    }
    if (*name->as_string() != "Bash") {
        return false;
    }
    const Json* input = block.find("input");
    const Json* command = input == nullptr ? nullptr : input->find("command");
    return command != nullptr && command->is_string() &&
           trimmed(*command->as_string()) == "bash test.sh";
}

// The self-test tool_use blocks of an `assistant` event.
std::int64_t count_self_tests(const Json& event) {
    const Json* message = event.find("message");
    const Json* content = message == nullptr ? nullptr : message->find("content");
    std::int64_t count = 0;
    if (content != nullptr) {
        for (const Json& block : content->items()) {
            if (is_self_test(block)) {
                ++count;
            }
        }
    }
    return count;
}

}  // namespace

StreamLine read_stream_line(std::string_view line) {
    StreamLine out;
    if (!line.empty() && line.back() == '\r') {
        line.remove_suffix(1);
    }
    const std::optional<Json> event = parse_json(line);
    if (!event || !event->is_object()) {
        return out;
    }
    if (has_type(*event, "result")) {
        ResultEvent result;
        const Json* usage = event->find("usage");
        result.usage.input = count_of(usage, "input_tokens");
        result.usage.cache_creation = count_of(usage, "cache_creation_input_tokens");
        result.usage.cache_read = count_of(usage, "cache_read_input_tokens");
        result.usage.output = count_of(usage, "output_tokens");
        result.usage.turns = count_of(&*event, "num_turns");
        const Json* is_error = event->find("is_error");
        result.is_error = is_error != nullptr && is_error->as_bool().value_or(false);
        out.result = result;
    } else if (has_type(*event, "user")) {
        collect_tool_texts(*event, out.tool_texts);
    } else if (has_type(*event, "assistant")) {
        out.self_tests = count_self_tests(*event);
    } else if (has_type(*event, "system") && has_subtype(*event, "permission_denied")) {
        out.denials = 1;
    }
    return out;
}

void count_diagnostics(std::string_view text, DiagnosticCounts& counts) {
    std::size_t at = text.find(code_prefix);
    while (at != std::string_view::npos) {
        if (code_at(text, at)) {
            ++counts[std::string(text.substr(at, code_length))];
            at = text.find(code_prefix, at + code_length);
        } else {
            at = text.find(code_prefix, at + 1);
        }
    }
}

StreamSummary summarize_stream(std::string_view text) {
    StreamSummary summary;
    RoundCounts open;  // the round whose result event has not come yet
    std::size_t begin = 0;
    while (begin < text.size()) {
        std::size_t end = text.find('\n', begin);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        const StreamLine line = read_stream_line(text.substr(begin, end - begin));
        open.self_tests += line.self_tests;
        open.denials += line.denials;
        if (line.result) {
            summary.results.push_back(*line.result);
            summary.rounds.push_back(open);
            open = RoundCounts{};
        }
        for (const std::string& tool_text : line.tool_texts) {
            count_diagnostics(tool_text, summary.diagnostics);
        }
        begin = end + 1;
    }
    return summary;
}

namespace {

std::optional<std::string_view> string_field(const Json* object, std::string_view key) {
    const Json* value = object == nullptr ? nullptr : object->find(key);
    return value == nullptr ? std::nullopt : value->as_string();
}

// The AZ-code texts and the self-test and denial marks of one tool_use part.
void read_tool_use(const Json& part, OpencodeLine& out) {
    const Json* state = part.find("state");
    if (state == nullptr) {
        return;
    }
    for (const std::string_view key : std::array<std::string_view, 2>{"output", "error"}) {
        if (const std::optional<std::string_view> text = string_field(state, key)) {
            out.tool_texts.emplace_back(*text);
        }
    }
    const std::optional<std::string_view> tool = string_field(&part, "tool");
    const Json* input = state->find("input");
    if (tool == "shell") {
        const std::optional<std::string_view> command = string_field(input, "command");
        if (command && trimmed(*command) == "bash test.sh") {
            ++out.self_tests;
        }
    } else if (tool == "execute") {
        const std::optional<std::string_view> code = string_field(input, "code");
        if (code && code->find("azri.test(") != std::string_view::npos) {
            ++out.self_tests;
        }
    }
    const std::optional<std::string_view> error = string_field(state, "error");
    if (string_field(state, "status") == "error" && error &&
        error->starts_with("Permission denied")) {
        ++out.denials;
    }
}

}  // namespace

OpencodeLine read_opencode_line(std::string_view line) {
    OpencodeLine out;
    if (!line.empty() && line.back() == '\r') {
        line.remove_suffix(1);
    }
    const std::optional<Json> event = parse_json(line);
    if (!event || !event->is_object()) {
        return out;
    }
    out.json = true;
    if (const std::optional<std::string_view> id = string_field(&*event, "sessionID")) {
        out.session_id = std::string(*id);
    }
    if (has_type(*event, "step_start")) {
        out.step_start = true;
    } else if (has_type(*event, "error")) {
        out.is_error = true;
    } else if (has_type(*event, "tool_use")) {
        const Json* part = event->find("part");
        if (part != nullptr && part->is_object()) {
            read_tool_use(*part, out);
        }
    }
    return out;
}

}  // namespace azri::ai
