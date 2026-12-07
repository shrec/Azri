// Claude stream-json events (stream.hpp).

#include "stream.hpp"

#include <cstddef>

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
    std::size_t begin = 0;
    while (begin < text.size()) {
        std::size_t end = text.find('\n', begin);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        const StreamLine line = read_stream_line(text.substr(begin, end - begin));
        if (line.result) {
            summary.results.push_back(*line.result);
        }
        for (const std::string& tool_text : line.tool_texts) {
            count_diagnostics(tool_text, summary.diagnostics);
        }
        begin = end + 1;
    }
    return summary;
}

}  // namespace azri::ai
