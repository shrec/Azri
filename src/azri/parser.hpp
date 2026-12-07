#pragma once

#include <span>

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/source.hpp"
#include "azri/token.hpp"

namespace azri {

// Parses the tokens of `file` (from `lex`) per reference §2 and assigns every
// operator chain its §3 structure. Each token sequence that does not match the
// grammar gets exactly one diagnostic, by the §2 code precedence; the parser
// then resumes at the next statement or item, so later errors are still
// reported. ast.hpp lists which grammar codes the parser reports itself and
// which forms it records for the later stages. A `--` token is AZ-E0101 and is
// read as two `-` tokens (§1.6). The result is always a complete tree; when
// `sink` received an error it covers the parts that parsed.
ast::File parse(const SourceFile& file, std::span<const Token> tokens, DiagnosticSink& sink);

}  // namespace azri
