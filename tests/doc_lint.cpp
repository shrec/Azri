#include "doc_lint.hpp"

#include <cstddef>

namespace azri::test {
namespace {

constexpr std::string_view kBom = "\xEF\xBB\xBF";
constexpr std::string_view kFence = "```";
constexpr std::string_view kVersion = "v0.2";
constexpr std::size_t kVersionLines = 10;

bool is_ascii_alnum(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

char lower_ascii(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

// True when the ASCII word "rust" (any case) occurs bounded by non-alphanumerics.
bool mentions_rust(std::string_view line) {
    constexpr std::string_view word = "rust";
    for (std::size_t i = 0; i + word.size() <= line.size(); ++i) {
        bool match = true;
        for (std::size_t k = 0; k < word.size(); ++k) {
            if (lower_ascii(line[i + k]) != word[k]) {
                match = false;
                break;
            }
        }
        if (!match) {
            continue;
        }
        const std::size_t end = i + word.size();
        const bool left_ok = i == 0 || !is_ascii_alnum(line[i - 1]);
        const bool right_ok = end == line.size() || !is_ascii_alnum(line[end]);
        if (left_ok && right_ok) {
            return true;
        }
    }
    return false;
}

std::string_view trim_blanks(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) {
        s.remove_suffix(1);
    }
    return s;
}

std::string line_message(std::size_t line_no, std::string_view what) {
    std::string message = "line ";
    message += std::to_string(line_no);
    message += ": ";
    message += what;
    return message;
}

}  // namespace

std::vector<std::string> lint_manifesto(std::string_view text) {
    if (text.starts_with(kBom)) {
        text.remove_prefix(kBom.size());
    }
    std::vector<std::string> problems;
    std::size_t fence_line = 0;  // 0 = no fence open, otherwise the opener's line
    bool version_found = false;
    std::size_t line_no = 0;
    while (!text.empty()) {
        ++line_no;
        const std::size_t newline = text.find('\n');
        std::string_view line = text.substr(0, newline);
        text.remove_prefix(newline == std::string_view::npos ? text.size() : newline + 1);
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        if (line_no <= kVersionLines && line.find(kVersion) != std::string_view::npos) {
            version_found = true;
        }
        if (line.starts_with(kFence)) {
            if (fence_line != 0) {
                fence_line = 0;
            } else {
                fence_line = line_no;
                const std::string_view info = trim_blanks(line.substr(kFence.size()));
                if (info != "azri" && info != "text") {
                    problems.push_back(line_message(line_no, "code fence must be azri or text"));
                }
            }
        }
        if (mentions_rust(line)) {
            problems.push_back(line_message(line_no, "mentions Rust"));
        }
    }
    if (fence_line != 0) {
        problems.push_back(line_message(fence_line, "unclosed code fence"));
    }
    if (!version_found) {
        problems.emplace_back("manifesto version must be v0.2");
    }
    return problems;
}

}  // namespace azri::test
