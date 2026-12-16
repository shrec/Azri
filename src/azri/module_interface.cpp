#include "azri/module_interface.hpp"

#include <algorithm>
#include <cstddef>
#include <string_view>
#include <utility>
#include <variant>

#include "azri/diag.hpp"
#include "azri/lexer.hpp"
#include "azri/token.hpp"

namespace azri {

namespace {

std::string text(const SourceFile& source, Span span) { return std::string(source.slice(span)); }

void describe(const SourceFile& source, const ast::FnDecl& fn, PubItem& out) {
    out.kind = "fn";
    out.name = fn.name.name;
    out.lines.push_back("signature: " + text(source, fn.header_span));
    if (fn.clauses.effects) {
        std::string effects;
        for (const ast::EffectRef& effect : fn.clauses.effects->effects) {
            effects += effects.empty() ? "" : ", ";
            effects += effect.name;
        }
        out.lines.push_back("effects: " + effects);
    }
    for (const ast::ContractClause& clause : fn.clauses.requires_clauses) {
        if (clause.condition) {
            out.lines.push_back("requires: " + text(source, clause.condition->span));
        }
    }
    for (const ast::ContractClause& clause : fn.clauses.ensures_clauses) {
        if (clause.condition) {
            out.lines.push_back("ensures: " + text(source, clause.condition->span));
        }
    }
}

void describe(const SourceFile& source, const ast::StructDecl& decl, PubItem& out) {
    out.kind = "struct";
    out.name = decl.name.name;
    for (const ast::FieldDecl& field : decl.fields) {
        out.lines.push_back("field: " + field.name.name + ": " + text(source, field.type.span));
    }
}

void describe(const SourceFile& source, const ast::EnumDecl& decl, PubItem& out) {
    out.kind = "enum";
    out.name = decl.name.name;
    for (const ast::VariantDecl& variant : decl.variants) {
        std::string line = "variant: " + variant.name.name;
        if (variant.payload) {
            line += "(" + text(source, variant.payload->span) + ")";
        }
        out.lines.push_back(std::move(line));
    }
}

void describe(const SourceFile& source, const ast::TypeDecl& decl, PubItem& out) {
    out.kind = "type";
    out.name = decl.name.name;
    out.lines.push_back("semantic: " + text(source, decl.base.span));
}

// `entry` and `test` are never `pub` (the parser reports AZ-E0101).
void describe(const SourceFile&, const ast::EntryDecl&, PubItem&) {}
void describe(const SourceFile&, const ast::TestDecl&, PubItem&) {}

bool same_span(Span a, Span b) { return a.start == b.start && a.end == b.end; }

}  // namespace

std::vector<PubItem> pub_items(const SourceFile& source, const ast::File& file) {
    std::vector<PubItem> out;
    for (const ast::Item& item : file.items) {
        if (!item.is_pub) {
            continue;
        }
        PubItem entry;
        entry.item = &item;
        std::visit([&](const auto& node) { describe(source, node, entry); }, item.node);
        if (!entry.kind.empty()) {
            out.push_back(std::move(entry));
        }
    }
    return out;
}

std::string pub_interface_text(const SourceFile& source, const ast::File& file) {
    std::string out = "module " + (file.module_name ? file.module_name->name : std::string()) + "\n";
    for (const PubItem& item : pub_items(source, file)) {
        out += item.kind + " " + item.name + "\n";
        for (const std::string& line : item.lines) {
            out += line + "\n";
        }
    }
    return out;
}

std::string render_pub_view(const SourceFile& source, const ast::File& file,
                            std::span<const OutlineItem> items) {
    std::string out = render_outline(source, std::span<const OutlineItem>());  // the header
    for (const OutlineItem& item : items) {
        if (item.kind == "module") {
            out += outline_line(item) + "\n";
        }
    }
    for (const PubItem& pub : pub_items(source, file)) {
        const auto found = std::find_if(items.begin(), items.end(), [&](const OutlineItem& item) {
            return item.kind != "module" && same_span(item.span, pub.item->span);
        });
        if (found == items.end()) {
            continue;
        }
        out += outline_line(*found) + "\n";
        for (const std::string& line : pub.lines) {
            out += line + "\n";
        }
    }
    return out;
}

std::vector<QualifiedUse> qualified_uses(const SourceFile& source,
                                         std::span<const std::string> modules) {
    DiagnosticSink sink;  // a file that does not lex still gives the tokens it has
    const std::vector<Token> tokens = lex(source, sink);
    std::vector<QualifiedUse> out;
    for (std::size_t at = 0; at + 2 < tokens.size(); ++at) {
        // The item after the dot may be a contextual word (§1.3), as in
        // `Words.semantic()`; the module before it is always an IDENT.
        if (tokens[at].kind != TokenKind::identifier || tokens[at + 1].kind != TokenKind::dot ||
            (tokens[at + 2].kind != TokenKind::identifier && !is_contextual_word(tokens[at + 2].kind)) ||
            (at > 0 && tokens[at - 1].kind == TokenKind::dot)) {
            continue;
        }
        const std::string_view module = source.slice(tokens[at].span);
        if (std::find(modules.begin(), modules.end(), module) == modules.end()) {
            continue;
        }
        out.push_back(QualifiedUse{std::string(module), text(source, tokens[at + 2].span),
                                   source.location(tokens[at].span.start).line});
    }
    return out;
}

}  // namespace azri
