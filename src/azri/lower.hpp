#pragma once

#include <string>
#include <string_view>

#include "azri/ast.hpp"
#include "azri/ir.hpp"
#include "azri/resolve.hpp"
#include "azri/source.hpp"
#include "azri/typecheck.hpp"

// Lowering of the checked syntax tree to the typed IR of ir.hpp (reference §6).
//
// The input is a tree that passed lex, parse, resolve and check_types (the
// overload with the SourceFile, which records the literal constants) without
// an error. Lowering never resolves a name or infers a type: every local comes
// from the ResolvedProgram, every type, call signature, converter, field
// access, index dereference, constant and match from the TypedProgram. String
// literal bytes are read from the SourceFile and their escapes decoded (§1.4).
//
// Layout of the module:
// - structs, enums and semantic types in source order; the built-in enums
//   ExitCode and IoError are appended to Module::enums only when `e.name()`
//   needs their variant names;
// - one ir::Function per `fn` and `entry` item, in source order, then one per
//   test `case`, in source order. Module::entry is the `entry main` function;
//   Module::tests holds one TestCase per case: `target` is the tested function
//   name and `label` the decoded case label (without the quotes).
//
// Code shape (reference §6):
// - every block is a scope (scope_begin/scope_end); a function body and a
//   case body are the function scope, destroyed by `ret`;
// - `requires` checks follow the entry; every return site (a `return`, a
//   `try` that propagates, the end of a Unit function) binds the value to the
//   local `result`, runs the `ensures` checks, moves it out and returns;
// - a place read by value is copied (`load_local`, or its address chain then
//   `load`); `move x` and `return x` of a non-copy whole local move it;
// - `ref`/`mut` of a place push its address; on a Ref or Mut variable they
//   reborrow, pushing the address the variable holds;
// - `for` and temporaries whose address is needed use hidden slots written
//   with store_local: they are never live, so they produce no destruction.
//
// A tree that violates these preconditions is an internal compiler error:
// lower throws std::logic_error naming the construct.
namespace azri {

ir::Module lower(const SourceFile& source, const ast::File& file, const ResolvedProgram& resolved,
                 const TypedProgram& typed);

// The value of a STRING token, quotes included in `literal` (§1.4 escapes).
std::string decode_string_literal(std::string_view literal);

}  // namespace azri
