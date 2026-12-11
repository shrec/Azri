// The sanitizer mode of the AI benchmark (sanitize.hpp): the `--sanitize` list, the
// build flags, the reading of a sanitizer report and the record fields. The report
// section is bench/ai/report_sanitize.cpp.

#include "sanitize.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

#include "driver.hpp"

namespace azri::ai {

namespace {

constexpr std::string_view summary_prefix = "SUMMARY: ";
constexpr std::string_view sanitizer_reason = "sanitizer: ";

// The elements of a comma list, empty elements included.
std::vector<std::string_view> split_commas(std::string_view text) {
    std::vector<std::string_view> items;
    std::size_t begin = 0;
    while (true) {
        const std::size_t end = text.find(',', begin);
        if (end == std::string_view::npos) {
            items.push_back(text.substr(begin));
            return items;
        }
        items.push_back(text.substr(begin, end - begin));
        begin = end + 1;
    }
}

Json string_array(const std::vector<std::string>& names) {
    Json array = Json::make_array();
    for (const std::string& name : names) {
        array.push_back(Json::make_string(name));
    }
    return array;
}

}  // namespace

std::optional<std::string> sanitize_list_error(std::string_view list) {
    std::vector<std::string_view> seen;
    for (const std::string_view name : split_commas(list)) {
        if (name.empty()) {
            return "--sanitize '" + std::string(list) + "' has an empty element";
        }
        if (std::find(sanitizer_names.begin(), sanitizer_names.end(), name) ==
            sanitizer_names.end()) {
            return "unknown sanitizer '" + std::string(name) +
                   "' (--sanitize takes address and undefined)";
        }
        if (std::find(seen.begin(), seen.end(), name) != seen.end()) {
            return "sanitizer '" + std::string(name) + "' is given twice in --sanitize";
        }
        seen.push_back(name);
    }
    return std::nullopt;
}

std::vector<std::string> parse_sanitize_list(std::string_view list) {
    std::vector<std::string> names;
    if (list.empty()) {
        return names;
    }
    for (const std::string_view name : split_commas(list)) {
        names.emplace_back(name);
    }
    return names;
}

std::string sanitize_list_text(const std::vector<std::string>& names) {
    std::string text;
    for (const std::string& name : names) {
        text += (text.empty() ? "" : ",") + name;
    }
    return text;
}

std::vector<std::string> sanitizer_flags(const std::vector<std::string>& names) {
    if (names.empty()) {
        return {};
    }
    return {"-fsanitize=" + sanitize_list_text(names), "-fno-sanitize-recover=all",
            "-fno-omit-frame-pointer", "-g"};
}

std::string sanitize_argument(const std::vector<std::string>& names) {
    return names.empty() ? std::string() : " --sanitize " + sanitize_list_text(names);
}

std::optional<std::string> sanitizer_summary(std::string_view stderr_text) {
    std::size_t begin = 0;
    while (begin < stderr_text.size()) {
        std::size_t end = stderr_text.find('\n', begin);
        if (end == std::string_view::npos) {
            end = stderr_text.size();
        }
        std::string_view line = stderr_text.substr(begin, end - begin);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        if (line.starts_with(summary_prefix) && line.find("Sanitizer") != std::string_view::npos) {
            return std::string(line.substr(summary_prefix.size()));
        }
        begin = end + 1;
    }
    return std::nullopt;
}

void append_sanitizer_report(std::string& out, const CaseResult& result) {
    if (result.sanitizer.empty()) {
        return;
    }
    out += "  sanitizer report:\n";
    out += result.sanitizer;
    if (result.sanitizer.back() != '\n') {
        out += '\n';
    }
}

std::vector<std::string> sanitizer_failed_names(const std::vector<CaseResult>& results) {
    std::vector<std::string> names;
    for (const CaseResult& result : results) {
        if (result.reason.starts_with(sanitizer_reason)) {
            names.push_back(result.name);
        }
    }
    return names;
}

std::string sanitized_record_json(const RunRecord& record) {
    std::string line = record_json(record);
    if (record.sanitize.empty()) {
        return line;
    }
    // record.cpp writes the line; its fields are copied in order (a number keeps its
    // text), and the sanitizer fields are appended.
    const std::optional<Json> parsed = parse_json(line);
    if (!parsed || !parsed->is_object()) {
        throw std::logic_error("record_json did not write one JSON object");
    }
    Json::Object members;
    for (const Json::Member& member : parsed->members()) {
        if (member.first != "rounds") {
            members.push_back(member);
            continue;
        }
        Json rounds = Json::make_array();
        std::size_t index = 0;
        for (const Json& round : member.second.items()) {
            Json::Object fields = round.members();
            const std::vector<std::string> none;
            fields.emplace_back("sanitizer_failed",
                                string_array(index < record.rounds.size()
                                                 ? record.rounds[index].sanitizer_failed
                                                 : none));
            rounds.push_back(Json::make_object(std::move(fields)));
            ++index;
        }
        members.emplace_back("rounds", std::move(rounds));
    }
    members.emplace_back("sanitize", Json::make_string(record.sanitize));
    return to_json(Json::make_object(std::move(members)));
}

bool read_sanitize_fields(const Json& record, std::string& error) {
    if (const Json* sanitize = record.find("sanitize")) {
        const std::optional<std::string_view> list = sanitize->as_string();
        if (!list || sanitize_list_error(*list)) {
            error = "field 'sanitize' must be a --sanitize list of address and undefined";
            return false;
        }
    }
    const Json* rounds = record.find("rounds");
    if (rounds == nullptr) {
        return true;
    }
    for (const Json& round : rounds->items()) {
        const Json* failed = round.find("sanitizer_failed");
        if (failed == nullptr) {
            continue;
        }
        const bool strings =
            failed->is_array() && std::all_of(failed->items().begin(), failed->items().end(),
                                              [](const Json& item) { return item.is_string(); });
        if (!strings) {
            error = "field 'sanitizer_failed' must be an array of strings";
            return false;
        }
    }
    return true;
}

}  // namespace azri::ai
