#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "azri/ast.hpp"
#include "azri/outline.hpp"
#include "azri/resolve.hpp"
#include "azri/source.hpp"
#include "azri/typecheck.hpp"

// The symbol index behind `explain` (Docs/plans/2026-12-07-azri-p2a.md,
// "Explain"). It reads the resolver's and the type checker's data and walks the
// tree once per item; it never reports a diagnostic, so it is meant for a file
// that passed check_source.
namespace azri {

// Every list is in source order and has no duplicates. Item addresses are the
// outline addresses.
struct SymbolInfo {
    std::string address;
    // fn and entry items only:
    std::string signature;  // the header text, from `fn` to the end of the return type
    std::string effects;    // the declared effect set, `none` or `io.stdout, ...`
    std::vector<std::string> requires_clauses;  // the text of each condition
    std::vector<std::string> ensures_clauses;
    std::vector<std::string> calls;      // user items it calls (itself when recursive)
    std::vector<std::string> called_by;  // fn, entry and test items that call it
    // struct, enum and type items only:
    std::vector<std::string> used_by;    // other items that name the type
    // fn and entry items: `name: Type`.
    std::vector<std::string> owns;     // parameters and locals of a non-copy type by value
    std::vector<std::string> borrows;  // parameters and locals of a Ref or Mut type
};

struct SymbolIndex {
    // fn, entry, struct, enum and type items in source order (test blocks and
    // the module line have no entry).
    std::vector<SymbolInfo> symbols;

    const SymbolInfo* find(std::string_view address) const;
};

SymbolIndex build_index(const SourceFile& source, const ast::File& file,
                        const ResolvedProgram& resolved, const TypedProgram& typed);

// The outline line, then only the non-empty lines `signature:`, `effects:`,
// `requires:` (one per clause), `ensures:` (one per clause), `calls:`,
// `called by:`, `used by:`, `owns:` and `borrows:`; lists are joined with `, `
// and every line ends in LF.
std::string render_explain(const OutlineItem& item, const SymbolInfo& info);

}  // namespace azri
