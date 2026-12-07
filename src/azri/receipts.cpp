#include "azri/receipts.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <vector>

#include "azri/hash.hpp"
#include "azri/source.hpp"

namespace azri {

namespace fs = std::filesystem;

namespace {

constexpr std::size_t kContext = 3;

// Lines with their LF kept, so `a` and `a\n` differ.
std::vector<std::string_view> split_keep(std::string_view text) {
    std::vector<std::string_view> lines;
    std::size_t start = 0;
    while (start < text.size()) {
        const std::size_t found = text.find('\n', start);
        const std::size_t end = found == std::string_view::npos ? text.size() : found + 1;
        lines.push_back(text.substr(start, end - start));
        start = end;
    }
    return lines;
}

void emit(std::string& out, char sign, std::string_view line) {
    out += sign;
    out += line;
    if (line.empty() || line.back() != '\n') {
        out += "\n\\ No newline at end of file\n";
    }
}

std::string pad(long value, std::size_t width) {
    std::string digits = std::to_string(value);
    return std::string(width > digits.size() ? width - digits.size() : 0, '0') + digits;
}

std::string utc_now() {
    namespace chrono = std::chrono;
    const auto now = chrono::floor<chrono::seconds>(chrono::system_clock::now());
    const auto day = chrono::floor<chrono::days>(now);
    const chrono::year_month_day date{day};
    const chrono::hh_mm_ss<chrono::seconds> time{now - day};
    return pad(static_cast<int>(date.year()), 4) + "-" +
           pad(static_cast<long>(static_cast<unsigned>(date.month())), 2) + "-" +
           pad(static_cast<long>(static_cast<unsigned>(date.day())), 2) + "T" +
           pad(static_cast<long>(time.hours().count()), 2) + ":" +
           pad(static_cast<long>(time.minutes().count()), 2) + ":" +
           pad(static_cast<long>(time.seconds().count()), 2) + "Z";
}

std::string generic(const fs::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

// The lines of a receipts file: its LFs, plus one for a last line without LF.
struct LineCount {
    std::uint64_t lines = 0;
    bool unterminated = false;
};

LineCount count_lines(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return {};
    }
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    LineCount count;
    count.lines = static_cast<std::uint64_t>(std::count(bytes.begin(), bytes.end(), '\n'));
    count.unterminated = !bytes.empty() && bytes.back() != '\n';
    if (count.unterminated) {
        ++count.lines;
    }
    return count;
}

// The receipts file of the nearest ancestor directory of `file` that has one,
// and `file` relative to that directory.
struct Located {
    fs::path receipts;
    std::string relative;
};

std::optional<Located> locate(const fs::path& file) {
    std::error_code error;
    const fs::path absolute = fs::absolute(file, error).lexically_normal();
    if (error) {
        return std::nullopt;
    }
    fs::path dir = absolute.parent_path();
    while (true) {
        const fs::path candidate = dir / ".azri" / "receipts.jsonl";
        if (fs::is_regular_file(candidate, error)) {
            const std::string relative = generic(absolute.lexically_relative(dir));
            if (relative.empty() || relative.starts_with("..")) {
                return std::nullopt;
            }
            return Located{candidate, relative};
        }
        const fs::path parent = dir.parent_path();
        if (parent.empty() || parent == dir) {
            return std::nullopt;
        }
        dir = parent;
    }
}

// The `after` hash and id of the last receipt listing `relative`.
struct Listing {
    std::string id;
    std::string after;
};

std::optional<Listing> last_listing(const fs::path& receipts, const std::string& relative) {
    std::ifstream in(receipts, std::ios::binary);
    std::optional<Listing> found;
    std::string line;
    while (std::getline(in, line)) {
        if (line.ends_with('\r')) {
            line.pop_back();
        }
        const std::optional<Json> receipt = parse_json(line);
        const Json* files = receipt ? receipt->find("files") : nullptr;
        const Json* id = receipt ? receipt->find("id") : nullptr;
        if (files == nullptr || !files->is_array() || id == nullptr || !id->is_string()) {
            continue;
        }
        for (const Json& entry : files->items()) {
            const Json* path = entry.find("path");
            const Json* after = entry.find("after");
            if (path != nullptr && after != nullptr && path->as_string() == relative &&
                after->is_string()) {
                found = Listing{std::string(*id->as_string()), std::string(*after->as_string())};
            }
        }
    }
    return found;
}

}  // namespace

std::string unified_diff(std::string_view path, std::string_view before, std::string_view after) {
    const std::vector<std::string_view> old_lines = split_keep(before);
    const std::vector<std::string_view> new_lines = split_keep(after);
    std::size_t prefix = 0;
    while (prefix < old_lines.size() && prefix < new_lines.size() &&
           old_lines[prefix] == new_lines[prefix]) {
        ++prefix;
    }
    if (prefix == old_lines.size() && prefix == new_lines.size()) {
        return {};
    }
    std::size_t suffix = 0;
    while (suffix < old_lines.size() - prefix && suffix < new_lines.size() - prefix &&
           old_lines[old_lines.size() - 1 - suffix] == new_lines[new_lines.size() - 1 - suffix]) {
        ++suffix;
    }
    const std::size_t removed = old_lines.size() - prefix - suffix;
    const std::size_t added = new_lines.size() - prefix - suffix;
    const std::size_t before_context = std::min(kContext, prefix);
    const std::size_t after_context = std::min(kContext, suffix);
    const std::size_t old_count = before_context + removed + after_context;
    const std::size_t new_count = before_context + added + after_context;
    const std::size_t first = prefix - before_context;
    std::string out = "--- a/" + std::string(path) + "\n+++ b/" + std::string(path) + "\n@@ -" +
                      std::to_string(old_count == 0 ? 0 : first + 1) + "," +
                      std::to_string(old_count) + " +" +
                      std::to_string(new_count == 0 ? 0 : first + 1) + "," +
                      std::to_string(new_count) + " @@\n";
    for (std::size_t i = first; i < prefix; ++i) {
        emit(out, ' ', old_lines[i]);
    }
    for (std::size_t i = prefix; i < prefix + removed; ++i) {
        emit(out, '-', old_lines[i]);
    }
    for (std::size_t i = prefix; i < prefix + added; ++i) {
        emit(out, '+', new_lines[i]);
    }
    for (std::size_t i = old_lines.size() - suffix; i < old_lines.size() - suffix + after_context;
         ++i) {
        emit(out, ' ', old_lines[i]);
    }
    return out;
}

std::string append_receipt(const fs::path& root, const Json& receipt_without_id) {
    if (!receipt_without_id.is_object()) {
        throw std::invalid_argument("a receipt is a JSON object");
    }
    const fs::path directory = root / ".azri";
    std::error_code error;
    fs::create_directories(directory, error);
    const fs::path file = directory / "receipts.jsonl";
    const LineCount existing = count_lines(file);
    const std::string id = "r" + std::to_string(existing.lines + 1);
    Json::Object members;
    members.emplace_back("id", Json::make_string(id));
    if (receipt_without_id.find("time") == nullptr) {
        members.emplace_back("time", Json::make_string(utc_now()));
    }
    for (const Json::Member& member : receipt_without_id.members()) {
        if (member.first != "id") {
            members.push_back(member);
        }
    }
    // A last line cut short (no LF) keeps its own number; the new receipt starts a line.
    const std::string line = std::string(existing.unterminated ? "\n" : "") +
                             to_json(Json::make_object(std::move(members))) + "\n";
    std::ofstream out(file, std::ios::binary | std::ios::app);
    out.write(line.data(), static_cast<std::streamsize>(line.size()));
    out.flush();
    if (!out) {
        throw std::runtime_error("cannot append to " + generic(file));
    }
    return id;
}

std::optional<Diagnostic> receipt_warning(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::optional<Located> located = locate(file);
    if (!located) {
        return std::nullopt;
    }
    const std::optional<Listing> listing = last_listing(located->receipts, located->relative);
    if (!listing || listing->after == hash16(bytes)) {
        return std::nullopt;
    }
    return Diagnostic{"AZ-W0002",
                      Severity::warning,
                      "file changed outside the edit API since receipt " + listing->id,
                      Span{0, 0},
                      {},
                      std::nullopt};
}

}  // namespace azri
