#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "azri/ast.hpp"
#include "azri/outline.hpp"
#include "azri/source.hpp"

// A module's interface (M1-4, Docs/specs/2026-12-08-azri-modules-m1.md D8, D9 and
// "Incremental checking"). Everything here needs only the parse: it reads a file
// that later stages reject as well, and never reports a diagnostic.
namespace azri {

// One `pub` item and the lines that follow its outline line in the interface
// view, in declaration order:
// - fn: `signature: <header text, from fn to the end of the return type>`, then
//   `effects: <the declared effects, joined by ", ">`, then one `requires: <clause
//   text>` and one `ensures: <clause text>` line per clause;
// - struct: one `field: <name>: <Type>` line per field;
// - enum: one `variant: <Name>` or `variant: <Name>(<Type>)` line per variant;
// - type: `semantic: <base type>`.
// None of these lines holds body text.
struct PubItem {
    const ast::Item* item = nullptr;
    std::string kind;  // fn, struct, enum, type
    std::string name;
    std::vector<std::string> lines;
};

// The `pub` items of `file`, in source order.
std::vector<PubItem> pub_items(const SourceFile& source, const ast::File& file);

// The text the incremental key hashes: `module <name>`, then per `pub` item one
// `<kind> <name>` line and its lines. It holds no line number and no body, so an
// edit inside a body or of a private item leaves it unchanged.
std::string pub_interface_text(const SourceFile& source, const ast::File& file);

// D8, `read` with `view: "pub"`: the outline header, the module line's outline
// line, then each `pub` item's outline line followed by its lines (`items` is
// the outline of `file`). Every line ends in LF.
std::string render_pub_view(const SourceFile& source, const ast::File& file,
                            std::span<const OutlineItem> items);

// One qualified name `M.x` (D2, D7): the module as written, the item after the
// dot, and the 1-based line of `M`.
struct QualifiedUse {
    std::string module;
    std::string name;
    std::uint32_t line = 0;
};

// Every `M.x` of `source` whose `M` is one of `modules`, in source order. It lexes
// only: by D7 an item of another module has this one spelling, so the list is
// every use site of those modules' items (`M.Enum.Variant` names `Enum`).
std::vector<QualifiedUse> qualified_uses(const SourceFile& source,
                                         std::span<const std::string> modules);

}  // namespace azri
