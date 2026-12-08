#pragma once

#include "azri/diag.hpp"
#include "azri/resolve.hpp"
#include "azri/typecheck.hpp"

// Typed holes (reference §5.2, toolchain §7.4): what a checked program's holes
// become. Both functions need a program whose every earlier stage was clean, so
// each hole of `resolved` has its expected type in `typed`.
namespace azri {

// `azri check`: one AZ-H0001 task per hole (severity `hole`, never an error)
// with the expected type, the names in scope with their types, and the declared
// effects of the enclosing function.
void report_holes(const ResolvedProgram& resolved, const TypedProgram& typed, DiagnosticSink& sink);

// `azri run` and `azri test`: one AZ-E0111 error per hole instead, so nothing
// runs.
void refuse_holes(const ResolvedProgram& resolved, const TypedProgram& typed, DiagnosticSink& sink);

}  // namespace azri
