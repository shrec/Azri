#pragma once

#include <vector>

#include "azri/diag.hpp"
#include "azri/source.hpp"
#include "azri/token.hpp"

namespace azri {

// Lexes `file` per reference §1 and reports AZ-E0001 to AZ-E0006 to `sink`.
// The result always ends with TokenKind::end_of_file. Comments, spaces and tabs
// produce no token; a line end produces one `newline` token (§1.7).
std::vector<Token> lex(const SourceFile& file, DiagnosticSink& sink);

}  // namespace azri
