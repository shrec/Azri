#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "azri/ownership_internal.hpp"

// Machine-applicable fixes of the ownership stage (reference §7.2), and the
// statement-moving fix of AZ-E0607/AZ-E0608 (§5.6).
namespace azri::ownership_detail {

namespace {

bool contains(const std::vector<std::uint32_t>& values, std::uint32_t value) {
    for (const std::uint32_t candidate : values) {
        if (candidate == value) {
            return true;
        }
    }
    return false;
}

// The start of the line holding `at`, when only spaces precede it there.
std::optional<std::uint32_t> line_start(std::string_view text, std::uint32_t at) {
    if (at > text.size()) {
        return std::nullopt;
    }
    std::uint32_t k = at;
    while (k > 0 && text[k - 1] != '\n') {
        if (text[k - 1] != ' ') {
            return std::nullopt;
        }
        --k;
    }
    return k;
}

// Just past the line end after `at`, when only spaces or a comment follow.
std::optional<std::uint32_t> line_end(std::string_view text, std::uint32_t at) {
    std::size_t k = at;
    while (k < text.size() && text[k] == ' ') {
        ++k;
    }
    if (k + 1 < text.size() && text[k] == '/' && text[k + 1] == '/') {
        while (k < text.size() && text[k] != '\n') {
            ++k;
        }
    }
    if (k < text.size() && text[k] == '\r') {
        ++k;
    }
    if (k >= text.size() || text[k] != '\n') {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(k + 1);
}

// Moving `list[s]` after `list[lock.last]` must create no new error (§7.2):
// S mentions neither the reference nor one derived from it (§5.6), S shares no
// variable with the statements after it through U (so none of them mentions
// S's root), none of them uses a name S declares, and none of S through U
// returns (S would become unreachable).
bool movable_statement(const Context& ctx, const StmtList& list, std::size_t s,
                       const Lock& lock) {
    const ast::Stmt& moved = *list[s];
    const std::vector<std::uint32_t> own = locals_in(ctx, moved);
    if (contains(own, lock.ref_local) || returns(ctx, moved)) {
        return false;
    }
    for (const std::uint32_t derived : lock.derived) {
        if (contains(own, derived)) {
            return false;
        }
    }
    std::uint32_t declared = none;
    if (const auto* binding = std::get_if<ast::LetStmt>(&moved.node)) {
        declared = declared_local(ctx, *binding);
    }
    for (std::size_t k = s + 1; k <= lock.last; ++k) {
        if (!list[k] || returns(ctx, *list[k])) {
            return false;
        }
        for (const std::uint32_t local : locals_in(ctx, *list[k])) {
            if (local == declared || contains(own, local)) {
                return false;
            }
        }
    }
    return true;
}

// Deletes the lines of `moved` and inserts them after the line of `last`.
std::optional<Fix> line_move(std::string_view text, const ast::Stmt& moved,
                             const ast::Stmt& last) {
    const std::optional<std::uint32_t> start = line_start(text, moved.span.start);
    const std::optional<std::uint32_t> end = line_end(text, moved.span.end);
    const std::optional<std::uint32_t> after = line_end(text, last.span.end);
    if (!start || !end || !after || *end > last.span.start) {
        return std::nullopt;
    }
    Fix fix{"move the statement after the last use", {}};
    fix.edits.push_back(TextEdit{Span{*start, *end}, ""});
    fix.edits.push_back(TextEdit{Span{*after, *after}, std::string(text.substr(*start, *end - *start))});
    return fix;
}

}  // namespace

Fix insert_fix(std::string title, std::vector<std::pair<std::uint32_t, std::string>> inserts) {
    Fix fix{std::move(title), {}};
    for (auto& [at, text] : inserts) {
        fix.edits.push_back(TextEdit{Span{at, at}, std::move(text)});
    }
    return fix;
}

Fix delete_fix(std::string title, Span span) {
    Fix fix{std::move(title), {}};
    fix.edits.push_back(TextEdit{span, ""});
    return fix;
}

// §5.6: S is the innermost statement holding the use, U the statement holding
// the reference's last use; offered when S and U share a block and S precedes
// U, under the conditions of movable_statement.
std::optional<Fix> statement_move_fix(const Context& ctx, const Unit& unit, const Use& use,
                                      const Lock& lock) {
    if (use.stmt == nullptr || lock.list == nullptr) {
        return std::nullopt;
    }
    const auto found = unit.positions.find(use.stmt);
    if (found == unit.positions.end() || found->second.list != lock.list) {
        return std::nullopt;
    }
    const StmtList& list = *lock.list;
    const std::size_t s = found->second.index;
    if (s <= lock.first || s >= lock.last || lock.last >= list.size() || !list[lock.last] ||
        !movable_statement(ctx, list, s, lock)) {
        return std::nullopt;
    }
    return line_move(ctx.source.text(), *list[s], *list[lock.last]);
}

}  // namespace azri::ownership_detail
