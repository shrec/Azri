#pragma once

#include <string>

#include "azri/ast.hpp"
#include "azri/source.hpp"

namespace azri {

// The canonical layout of reference §1.8, produced from the accepted AST of
// `file`. The output uses LF line endings whatever the input used and ends with
// exactly one LF. Comments are not AST nodes: they are re-read from the source
// text of `file` and placed by their offsets (L10). The AST of a file the parser
// rejected is formatted as far as it exists; `azri fmt` must not call this on a
// file with a syntax error.
std::string format_file(const SourceFile& file, const ast::File& tree);

// Printing helpers shared by format.cpp and format_expr.cpp. Not a public API.
namespace format_detail {

// `Name` or `Name<A, B>` (L8: no space around `<` `>`, one after `,`).
std::string format_type(const ast::TypeExpr& type);

// One expression on one line. Literals are copied from the bytes of `file`;
// every ParenExpr keeps its parentheses; a prefix `-` before another prefix `-`
// prints as `-(-x)` (§1.6).
std::string format_expr(const SourceFile& file, const ast::Expr& expr);

}  // namespace format_detail

}  // namespace azri
