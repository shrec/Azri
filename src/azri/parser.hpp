#pragma once

#include <span>
#include <string>
#include <string_view>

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
//
// Modules (M1): after the `use` lines, `M.x`, `M.T` and `M.E.V` where `M` names
// one of them parse as one qualified identifier spelled `M.x` (a call or value
// name, a type name, the enum of a variant or pattern), with a span covering
// both parts. A file without `use` lines parses exactly as before.
ast::File parse(const SourceFile& file, std::span<const Token> tokens, DiagnosticSink& sink);

// The module name a file path must declare (AZ-E0106, §5.1): the file stem with
// each `_`-separated part capitalized, `word_count.azr` is `WordCount`.
std::string module_name_for_path(std::string_view path);

}  // namespace azri
