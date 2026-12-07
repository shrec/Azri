#include "azri/outline.hpp"

#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <map>
#include <utility>
#include <variant>

#include "azri/hash.hpp"

namespace azri {

namespace {

struct KindName {
    std::string kind;
    std::string name;
};

struct NameOf {
    KindName operator()(const ast::FnDecl& node) const { return {"fn", node.name.name}; }
    KindName operator()(const ast::EntryDecl& node) const { return {"entry", node.name.name}; }
    KindName operator()(const ast::StructDecl& node) const { return {"struct", node.name.name}; }
    KindName operator()(const ast::EnumDecl& node) const { return {"enum", node.name.name}; }
    KindName operator()(const ast::TypeDecl& node) const { return {"type", node.name.name}; }
    KindName operator()(const ast::TestDecl& node) const { return {"test", node.target.name}; }
};

OutlineItem make_item(const SourceFile& source, std::string kind, std::string name, Span span) {
    OutlineItem item;
    item.kind = std::move(kind);
    item.name = std::move(name);
    item.address = item.kind + " " + item.name;
    item.span = span;
    item.first_line = source.location(span.start).line;
    const std::uint32_t last_byte = span.end > span.start ? span.end - 1 : span.start;
    item.last_line = source.location(last_byte).line;
    item.hash = hash16(source.slice(span));
    return item;
}

// The second and later occurrences of one address get `#2`, `#3`, ...
void number_repeats(std::vector<OutlineItem>& items) {
    std::map<std::string, std::uint32_t> seen;
    for (OutlineItem& item : items) {
        const std::uint32_t count = ++seen[item.address];
        if (count > 1) {
            item.address += "#" + std::to_string(count);
        }
    }
}

std::size_t edit_distance(std::string_view a, std::string_view b) {
    std::vector<std::size_t> row(b.size() + 1);
    for (std::size_t j = 0; j <= b.size(); ++j) {
        row[j] = j;
    }
    for (std::size_t i = 1; i <= a.size(); ++i) {
        std::size_t diagonal = row[0];
        row[0] = i;
        for (std::size_t j = 1; j <= b.size(); ++j) {
            const std::size_t above = row[j];
            const std::size_t cost = a[i - 1] == b[j - 1] ? 0 : 1;
            row[j] = std::min({row[j] + 1, row[j - 1] + 1, diagonal + cost});
            diagonal = above;
        }
    }
    return row[b.size()];
}

// Lines end at LF; a last line without LF still counts.
std::size_t count_lines(std::string_view text) {
    if (text.empty()) {
        return 0;
    }
    const std::size_t breaks = static_cast<std::size_t>(std::count(text.begin(), text.end(), '\n'));
    return breaks + (text.back() == '\n' ? 0 : 1);
}

}  // namespace

std::vector<OutlineItem> outline(const SourceFile& source, const ast::File& file) {
    std::vector<OutlineItem> items;
    items.reserve(file.items.size() + 1);
    if (file.module_name.has_value()) {
        items.push_back(make_item(source, "module", file.module_name->name, file.module_span));
    }
    for (const ast::Item& item : file.items) {
        KindName described = std::visit(NameOf{}, item.node);
        items.push_back(
            make_item(source, std::move(described.kind), std::move(described.name), item.span));
    }
    number_repeats(items);
    return items;
}

std::string outline_line(const OutlineItem& item) {
    return item.address + " " + std::to_string(item.first_line) + "-" +
           std::to_string(item.last_line) + " " + item.hash;
}

std::string render_outline(const SourceFile& source, std::span<const OutlineItem> items) {
    std::string text = source.path() + " " + hash16(source.text()) + " " +
                       std::to_string(count_lines(source.text())) + " lines\n";
    for (const OutlineItem& item : items) {
        text += outline_line(item);
        text += '\n';
    }
    return text;
}

const OutlineItem* find_item(std::span<const OutlineItem> items, std::string_view address) {
    for (const OutlineItem& item : items) {
        if (item.address == address) {
            return &item;
        }
    }
    return nullptr;
}

std::optional<std::string> suggest_address(std::span<const OutlineItem> items,
                                           std::string_view address) {
    const OutlineItem* found = nullptr;
    for (const OutlineItem& item : items) {
        if (edit_distance(item.address, address) > 2) {
            continue;
        }
        if (found != nullptr) {
            return std::nullopt;
        }
        found = &item;
    }
    if (found == nullptr) {
        return std::nullopt;
    }
    return found->address;
}

}  // namespace azri
