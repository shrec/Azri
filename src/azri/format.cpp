// The canonical formatter (reference §1.8): items, clauses, statements and
// comment placement. Expressions and types are printed by format_expr.cpp.

#include "azri/format.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace azri {

namespace {

namespace fd = format_detail;

// A `//` comment found in the source text. `text` is already canonical (L10:
// `//` then one space then the words, with no trailing space).
struct Comment {
    std::uint32_t offset = 0;
    std::string text;
    bool own_line = false;  // only blanks before it on its source line
};

constexpr std::uint32_t kNoFlush = 0;
constexpr std::uint32_t kNoTrail = std::numeric_limits<std::uint32_t>::max();
constexpr std::uint32_t kFlushAll = std::numeric_limits<std::uint32_t>::max();

bool is_blank(char c) {
    return c == ' ' || c == '\t' || c == '\r';
}

std::string canonical_comment(std::string_view body) {
    std::size_t begin = 0;
    std::size_t end = body.size();
    while (begin < end && is_blank(body[begin])) {
        ++begin;
    }
    while (end > begin && is_blank(body[end - 1])) {
        --end;
    }
    if (begin == end) {
        return "//";
    }
    return "// " + std::string(body.substr(begin, end - begin));
}

bool only_blanks(std::string_view text, std::size_t begin, std::size_t end) {
    for (std::size_t i = begin; i < end; ++i) {
        if (!is_blank(text[i])) {
            return false;
        }
    }
    return true;
}

// Every `//` comment outside string literals, in source order. A string literal
// never spans lines, so the in-string state resets at each LF.
std::vector<Comment> scan_comments(std::string_view text) {
    std::vector<Comment> out;
    bool in_string = false;
    std::size_t line_start = 0;
    std::size_t i = 0;
    while (i < text.size()) {
        const char c = text[i];
        if (c == '\n') {
            in_string = false;
            line_start = i + 1;
        } else if (in_string) {
            if (c == '\\' && i + 1 < text.size() && text[i + 1] != '\n') {
                ++i;
            } else if (c == '"') {
                in_string = false;
            }
        } else if (c == '"') {
            in_string = true;
        } else if (c == '/' && i + 1 < text.size() && text[i + 1] == '/') {
            std::size_t end = text.find('\n', i);
            if (end == std::string_view::npos) {
                end = text.size();
            }
            Comment comment;
            comment.offset = static_cast<std::uint32_t>(i);
            comment.text = canonical_comment(text.substr(i + 2, end - i - 2));
            comment.own_line = only_blanks(text, line_start, i);
            out.push_back(std::move(comment));
            i = end;
            continue;
        }
        ++i;
    }
    return out;
}

class Formatter {
public:
    explicit Formatter(const SourceFile& file)
        : file_(file), text_(file.text()), comments_(scan_comments(file.text())) {}

    std::string run(const ast::File& tree);

private:
    // Output primitives. `flush_limit`: every pending comment that starts before
    // it is printed on its own line above (L10). `trail_from`: a comment that
    // follows on the same source line is appended after one space.
    void line(int indent, const std::string& content, std::uint32_t flush_limit,
              std::uint32_t trail_from);
    void flush(int indent, std::uint32_t limit);
    std::string take_trailing(std::uint32_t from);
    void trail(std::uint32_t from);
    void separator();
    std::uint32_t after_brace(std::uint32_t from) const;
    std::string expr(const ast::ExprPtr& value) const;

    // Items.
    void use_lines(const std::vector<ast::UseDecl>& uses);
    void item(const ast::Item& it);
    void declaration_tail(const std::string& header, Span header_span, const ast::Clauses& clauses,
                          const ast::Block& body);
    void fn_item(const ast::FnDecl& decl, std::string_view prefix);
    void entry_item(const ast::EntryDecl& decl);
    void test_item(const ast::TestDecl& decl, const ast::Item& it);
    std::string struct_text(const ast::StructDecl& decl) const;
    std::string enum_text(const ast::EnumDecl& decl) const;

    // Statements.
    void stmt(const ast::Stmt& s, int indent);
    void block_body(const ast::Block& block, int indent);
    void if_stmt(const ast::IfStmt& node, const ast::Stmt& s, int indent);
    void while_stmt(const ast::WhileStmt& node, int indent);
    void for_stmt(const ast::ForStmt& node, int indent);
    void match_stmt(const ast::MatchStmt& node, const ast::Stmt& s, int indent);
    void match_arm(const ast::MatchArm& arm, int indent);
    std::string simple_text(const ast::Stmt& s) const;
    static std::string pattern_text(const ast::Pattern& pattern);

    const SourceFile& file_;
    std::string_view text_;
    std::vector<Comment> comments_;
    std::size_t next_ = 0;
    std::string out_;
};

void Formatter::line(int indent, const std::string& content, std::uint32_t flush_limit,
                     std::uint32_t trail_from) {
    flush(indent, flush_limit);
    out_.append(static_cast<std::size_t>(indent) * 4, ' ');
    out_ += content;
    trail(trail_from);
    out_ += '\n';
}

void Formatter::flush(int indent, std::uint32_t limit) {
    while (next_ < comments_.size() && comments_[next_].offset < limit) {
        out_.append(static_cast<std::size_t>(indent) * 4, ' ');
        out_ += comments_[next_].text;
        out_ += '\n';
        ++next_;
    }
}

// Takes the next pending comment when it sits on the same source line as
// `from`, after nothing but blanks (and the `:` of a `case` line); empty when
// there is none (a comment's text is never empty).
std::string Formatter::take_trailing(std::uint32_t from) {
    if (from == kNoTrail || next_ >= comments_.size()) {
        return {};
    }
    const Comment& comment = comments_[next_];
    if (comment.own_line || comment.offset < from) {
        return {};
    }
    for (std::size_t i = from; i < comment.offset; ++i) {
        if (!is_blank(text_[i]) && text_[i] != ':') {
            return {};
        }
    }
    ++next_;
    return comment.text;
}

// Appends the trailing comment of the source line ending at `from`, if any.
void Formatter::trail(std::uint32_t from) {
    const std::string comment = take_trailing(from);
    if (!comment.empty()) {
        out_ += ' ';
        out_ += comment;
    }
}

void Formatter::separator() {
    if (!out_.empty()) {
        out_ += '\n';
    }
}

// The offset just after the first `{` at or after `from`.
std::uint32_t Formatter::after_brace(std::uint32_t from) const {
    const std::size_t at = text_.find('{', from);
    return at == std::string_view::npos ? from : static_cast<std::uint32_t>(at + 1);
}

std::string Formatter::expr(const ast::ExprPtr& value) const {
    return value ? fd::format_expr(file_, *value) : std::string();
}

std::string Formatter::run(const ast::File& tree) {
    if (tree.module_name) {
        line(0, "module " + tree.module_name->name, tree.module_span.end, tree.module_span.end);
    }
    use_lines(tree.uses);
    for (const ast::Item& it : tree.items) {
        item(it);
    }
    if (next_ < comments_.size()) {
        separator();
        flush(0, kFlushAll);
    }
    return std::move(out_);
}

// The `use` block (L2): one blank line after the module line, the lines sorted
// bytewise by module name (stable, so a duplicate keeps its order), no blank
// line inside; the blank line after it is the separator of the first item.
// Each line carries the comments of its own source lines, taken in source
// order before the sort: the whole-line comments directly above it move with
// it and a trailing comment stays on its line, so formatting is idempotent.
void Formatter::use_lines(const std::vector<ast::UseDecl>& uses) {
    if (uses.empty()) {
        return;
    }
    struct Entry {
        const ast::UseDecl* use;
        std::vector<std::string> leading;
        std::string trailing;
    };
    std::vector<Entry> entries;
    for (const ast::UseDecl& use : uses) {
        Entry entry{&use, {}, {}};
        while (next_ < comments_.size() && comments_[next_].offset < use.span.end) {
            entry.leading.push_back(comments_[next_].text);
            ++next_;
        }
        entry.trailing = take_trailing(use.span.end);
        entries.push_back(std::move(entry));
    }
    std::stable_sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        return a.use->module.name < b.use->module.name;
    });
    separator();
    for (const Entry& entry : entries) {
        for (const std::string& comment : entry.leading) {
            out_ += comment;
            out_ += '\n';
        }
        out_ += "use " + entry.use->module.name;
        if (!entry.trailing.empty()) {
            out_ += ' ';
            out_ += entry.trailing;
        }
        out_ += '\n';
    }
}

// ---------------------------------------------------------------------------
// Items (L2, L4, L5).

void Formatter::item(const ast::Item& it) {
    separator();
    const std::uint32_t end = it.span.end;
    const std::string_view prefix = it.is_pub ? "pub " : "";
    if (const auto* decl = std::get_if<ast::FnDecl>(&it.node)) {
        fn_item(*decl, prefix);
    } else if (const auto* entry = std::get_if<ast::EntryDecl>(&it.node)) {
        entry_item(*entry);
    } else if (const auto* decl_struct = std::get_if<ast::StructDecl>(&it.node)) {
        line(0, std::string(prefix) + struct_text(*decl_struct), end, end);
    } else if (const auto* decl_enum = std::get_if<ast::EnumDecl>(&it.node)) {
        line(0, std::string(prefix) + enum_text(*decl_enum), end, end);
    } else if (const auto* decl_type = std::get_if<ast::TypeDecl>(&it.node)) {
        line(0,
             std::string(prefix) + "type " + decl_type->name.name + " = semantic " +
                 fd::format_type(decl_type->base),
             end, end);
    } else if (const auto* decl_test = std::get_if<ast::TestDecl>(&it.node)) {
        test_item(*decl_test, it);
    }
}

std::string Formatter::struct_text(const ast::StructDecl& decl) const {
    if (decl.fields.empty()) {
        return "struct " + decl.name.name + " {}";
    }
    std::string out = "struct " + decl.name.name + " { ";
    for (std::size_t i = 0; i < decl.fields.size(); ++i) {
        if (i > 0) {
            out += ", ";
        }
        out += decl.fields[i].name.name + ": " + fd::format_type(decl.fields[i].type);
    }
    out += " }";
    return out;
}

std::string Formatter::enum_text(const ast::EnumDecl& decl) const {
    if (decl.variants.empty()) {
        return "enum " + decl.name.name + " {}";
    }
    std::string out = "enum " + decl.name.name + " { ";
    for (std::size_t i = 0; i < decl.variants.size(); ++i) {
        if (i > 0) {
            out += ", ";
        }
        out += decl.variants[i].name.name;
        if (decl.variants[i].payload) {
            out += "(" + fd::format_type(*decl.variants[i].payload) + ")";
        }
    }
    out += " }";
    return out;
}

// The header line, the clause lines, `{` alone, the body and `}` alone (L4).
void Formatter::declaration_tail(const std::string& header, Span header_span,
                                 const ast::Clauses& clauses, const ast::Block& body) {
    line(0, header, header_span.end, header_span.end);
    for (const ast::ContractClause& clause : clauses.requires_clauses) {
        line(0, "requires: " + expr(clause.condition), clause.span.end, clause.span.end);
    }
    for (const ast::ContractClause& clause : clauses.ensures_clauses) {
        line(0, "ensures: " + expr(clause.condition), clause.span.end, clause.span.end);
    }
    if (clauses.effects) {
        std::string content = "effects: ";
        for (std::size_t i = 0; i < clauses.effects->effects.size(); ++i) {
            if (i > 0) {
                content += ", ";
            }
            content += clauses.effects->effects[i].name;
        }
        line(0, content, clauses.effects->span.end, clauses.effects->span.end);
    }
    line(0, "{", body.span.start, body.span.start + 1);
    block_body(body, 0);
    line(0, "}", kNoFlush, body.span.end);
}

void Formatter::fn_item(const ast::FnDecl& decl, std::string_view prefix) {
    std::string header = std::string(prefix) + "fn " + decl.name.name + "(";
    for (std::size_t i = 0; i < decl.params.size(); ++i) {
        if (i > 0) {
            header += ", ";
        }
        header += decl.params[i].name.name + ": " + fd::format_type(decl.params[i].type);
    }
    header += ") -> " + fd::format_type(decl.return_type);
    declaration_tail(header, decl.header_span, decl.clauses, decl.body);
}

void Formatter::entry_item(const ast::EntryDecl& decl) {
    const std::string header =
        "entry " + decl.name.name + "() -> " + fd::format_type(decl.return_type);
    declaration_tail(header, decl.header_span, decl.clauses, decl.body);
}

// `test name {`, each `case "label":` one level in, its statements two levels in.
void Formatter::test_item(const ast::TestDecl& decl, const ast::Item& it) {
    const std::uint32_t head_end = decl.target.span.end;
    line(0, "test " + decl.target.name + " {", head_end, after_brace(head_end));
    for (const ast::TestCase& test_case : decl.cases) {
        line(1, "case " + std::string(file_.slice(test_case.label)) + ":", test_case.span.start,
             test_case.label.end);
        for (const ast::StmtPtr& body : test_case.body) {
            if (body) {
                stmt(*body, 2);
            }
        }
    }
    flush(1, it.span.end > 0 ? it.span.end - 1 : 0);
    line(0, "}", kNoFlush, it.span.end);
}

// ---------------------------------------------------------------------------
// Statements (L3, L6, L7, L9).

std::string Formatter::simple_text(const ast::Stmt& s) const {
    if (const auto* let = std::get_if<ast::LetStmt>(&s.node)) {
        std::string out = "let ";
        if (let->is_mut) {
            out += "mut ";
        }
        out += let->name ? let->name->name : std::string("_");
        if (let->type) {
            out += ": " + fd::format_type(*let->type);
        }
        out += " = " + expr(let->value);
        return out;
    }
    if (const auto* assign = std::get_if<ast::AssignStmt>(&s.node)) {
        return expr(assign->target) + " = " + expr(assign->value);
    }
    if (const auto* ret = std::get_if<ast::ReturnStmt>(&s.node)) {
        return ret->value ? "return " + expr(ret->value) : std::string("return");
    }
    if (const auto* expect = std::get_if<ast::ExpectStmt>(&s.node)) {
        return "expect " + expr(expect->condition);
    }
    if (const auto* expression = std::get_if<ast::ExprStmt>(&s.node)) {
        return expr(expression->expr);
    }
    return {};
}

std::string Formatter::pattern_text(const ast::Pattern& pattern) {
    std::string out;
    if (pattern.enum_name) {
        out += pattern.enum_name->name + ".";
    }
    out += pattern.variant.name;
    if (pattern.binder) {
        out += "(" + (pattern.binder->name ? pattern.binder->name->name : std::string("_")) + ")";
    }
    return out;
}

void Formatter::stmt(const ast::Stmt& s, int indent) {
    if (const auto* node = std::get_if<ast::IfStmt>(&s.node)) {
        if_stmt(*node, s, indent);
    } else if (const auto* loop = std::get_if<ast::WhileStmt>(&s.node)) {
        while_stmt(*loop, indent);
    } else if (const auto* each = std::get_if<ast::ForStmt>(&s.node)) {
        for_stmt(*each, indent);
    } else if (const auto* match = std::get_if<ast::MatchStmt>(&s.node)) {
        match_stmt(*match, s, indent);
    } else {
        line(indent, simple_text(s), s.span.end, s.span.end);
    }
}

// The statements one level in, then the comments that precede the closing `}`.
void Formatter::block_body(const ast::Block& block, int indent) {
    for (const ast::StmtPtr& s : block.stmts) {
        if (s) {
            stmt(*s, indent + 1);
        }
    }
    flush(indent + 1, block.span.end > 0 ? block.span.end - 1 : 0);
}

// `if c {`, then `} else if c {` and `} else {` joined on one line (L6).
void Formatter::if_stmt(const ast::IfStmt& node, const ast::Stmt& s, int indent) {
    const ast::IfStmt* current = &node;
    std::string head = "if ";
    while (true) {
        const std::uint32_t open = current->then_block.span.start;
        line(indent, head + expr(current->condition) + " {", open, open + 1);
        block_body(current->then_block, indent);
        const ast::IfStmt* next =
            current->else_if ? std::get_if<ast::IfStmt>(&current->else_if->node) : nullptr;
        if (next != nullptr) {
            head = "} else if ";
            current = next;
            continue;
        }
        if (current->else_block) {
            const std::uint32_t else_open = current->else_block->span.start;
            line(indent, "} else {", else_open, else_open + 1);
            block_body(*current->else_block, indent);
        }
        break;
    }
    line(indent, "}", kNoFlush, s.span.end);
}

void Formatter::while_stmt(const ast::WhileStmt& node, int indent) {
    const std::uint32_t open = node.body.span.start;
    line(indent, "while " + expr(node.condition) + " {", open, open + 1);
    block_body(node.body, indent);
    line(indent, "}", kNoFlush, node.body.span.end);
}

void Formatter::for_stmt(const ast::ForStmt& node, int indent) {
    const std::uint32_t open = node.body.span.start;
    line(indent,
         "for " + node.variable.name + ": " + fd::format_type(node.type) + " in " +
             expr(node.collection) + " {",
         open, open + 1);
    block_body(node.body, indent);
    line(indent, "}", kNoFlush, node.body.span.end);
}

void Formatter::match_stmt(const ast::MatchStmt& node, const ast::Stmt& s, int indent) {
    const std::uint32_t head_end = node.scrutinee ? node.scrutinee->span.end : s.span.start;
    line(indent, "match " + expr(node.scrutinee) + " {", head_end, after_brace(head_end));
    for (const ast::MatchArm& arm : node.arms) {
        match_arm(arm, indent + 1);
    }
    flush(indent + 1, s.span.end > 0 ? s.span.end - 1 : 0);
    line(indent, "}", kNoFlush, s.span.end);
}

// `Pattern => statement` or `Pattern => {` with the block lines and `}` (L7).
void Formatter::match_arm(const ast::MatchArm& arm, int indent) {
    const std::string head = pattern_text(arm.pattern) + " =>";
    if (const auto* block = std::get_if<ast::Block>(&arm.body)) {
        line(indent, head + " {", block->span.start, block->span.start + 1);
        block_body(*block, indent);
        line(indent, "}", kNoFlush, block->span.end);
        return;
    }
    const ast::StmtPtr& body = std::get<ast::StmtPtr>(arm.body);
    const std::string text = body ? simple_text(*body) : std::string();
    line(indent, head + " " + text, arm.span.end, arm.span.end);
}

}  // namespace

std::string format_file(const SourceFile& file, const ast::File& tree) {
    return Formatter(file).run(tree);
}

}  // namespace azri
