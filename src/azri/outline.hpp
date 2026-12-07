#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "azri/ast.hpp"
#include "azri/source.hpp"

// The item outline of a parsed file (Docs/plans/2026-12-07-azri-p2a.md,
// "Item addresses" and "Outline line"). It needs only lex and parse; the file
// need not have passed the checker.
namespace azri {

struct OutlineItem {
    std::string address;  // `<kind> <name>`, `#2`, `#3`, ... on a repeated address
    std::string kind;     // module, fn, entry, struct, enum, type, test
    std::string name;     // a test block's name is its target
    Span span{};          // ast::Item::span (module_span for the module line)
    std::uint32_t first_line = 0;  // 1-based line of the first byte
    std::uint32_t last_line = 0;   // 1-based line of the last byte
    std::string hash;     // hash16 of the item text
};

// The module line first (when the file has one), then every top-level item in
// source order.
std::vector<OutlineItem> outline(const SourceFile& source, const ast::File& file);

// `<file> <hash16 of file> <line count> lines`, then one outline_line per item;
// every line ends in LF.
std::string render_outline(const SourceFile& source, std::span<const OutlineItem> items);

// `<address> <first>-<last> <hash>`, without a line terminator.
std::string outline_line(const OutlineItem& item);

// The item with exactly this address, or null.
const OutlineItem* find_item(std::span<const OutlineItem> items, std::string_view address);

// The only address within edit distance 2 of `address`; nothing when there is
// none or several.
std::optional<std::string> suggest_address(std::span<const OutlineItem> items,
                                           std::string_view address);

}  // namespace azri
