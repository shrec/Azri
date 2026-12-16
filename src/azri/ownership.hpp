#pragma once

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/resolve.hpp"
#include "azri/source.hpp"
#include "azri/typecheck.hpp"

// The ownership and reference checker of reference §5.5 and §5.6. It reads the
// accepted tree, its ResolvedProgram (locals, scopes) and its TypedProgram
// (expression and local types, call signatures); it never resolves a name or
// infers a type itself. The SourceFile supplies the bytes the statement-moving
// fix of AZ-E0607/AZ-E0608 copies.
//
// Division of the AZ-E06xx codes. This stage reports AZ-E0601 to AZ-E0610 and
// AZ-E0612, the match scrutinee's AZ-E0602 included. AZ-E0611 (`ref`/`mut`/
// `move` on a non-place) is the parser's (ast.hpp): this stage skips such an
// operand and never reports it again. AZ-E0321 and the AZ-E0301 of a `for`
// variable belong to the type checker.
//
// Method. Each fn, entry and test case is one unit: a control-flow graph built
// in the evaluation order of §6.1 (the contract clauses form a second entry).
// Use after move (AZ-E0601) is a forward data-flow pass over that graph: marks
// merge at joins and loops iterate to a fixed point. Every `let`, whole
// assignment, binder and `for` variable re-initializes its variable, so no mark
// survives into a fresh one. Live references (§5.6) are events of the same
// graph. Blocks after `return` or `panic(...)` (AZ-E0313) are not checked, and
// a node whose type is the error type is skipped.
//
// Interpretations fixed here, where the reference leaves the detail open:
// - One code per error: every occurrence of a variable (and every `let`, every
//   type expression) is one site. When several codes hold at one site the
//   lowest is reported, as §2 orders grammar codes, and its fix is offered only
//   when no other code holds there.
// - "Local" follows §5.1, where locals, parameters and pattern binders are
//   distinct: `move` needs a `let` local, a by-value parameter or a whole
//   binder of non-reference type (a binder of `match move x` or of a temporary
//   owns its payload), so `move` of a `for` variable, of a `match ref` binder
//   (`Ref<P>`, no fix) or of a copy binder (delete fix) is AZ-E0603, and
//   `return` of such a local, parameter or owned binder moves implicitly. In
//   a `match` scrutinee `ref r` on a `Ref<U>` variable selects the match mode
//   and is not AZ-E0612.
// - `try p` is evaluated in its statement's slot, so `let x: T = try p`
//   consumes the place `p`. Writing part of a maybe-moved variable is a use
//   (AZ-E0601).
// - An unbound reference (a `ref`/`mut` argument, or the implicit `Mut` a
//   mutating method takes on its receiver) lives until its call returns,
//   because no call result holds a reference (AZ-E0606): one in an `if` or
//   `while` condition or a `match` scrutinee ends before the bodies. A `for`
//   collection's `Ref` and `match ref x`/`match mut x` hold for the whole
//   statement.
// - Derived references (§5.6): a `let`-bound reference `r` lives to the last
//   statement of its block that mentions `r` or a `let` of that block derived
//   from it (`let s = r`, `let s = ref r.a`, `mut r`), transitively; one derived
//   inside a nested block lives within a statement that mentions `r` already.
//   Those uses only extend the range; they are never a use of `r`'s root. A
//   `let` reference forming a whole `match` arm lives to the end of that arm.
// - Same-call exclusivity is one AZ-E0609 per call and root, at the first other
//   mention that is not a §5.6 value read (a by-value copy-type read, or a read
//   or `ref` inside a nested call), named after the root, with a note at the
//   `mut`; a reference created by another argument or the receiver of that
//   same call never adds AZ-E0607 or AZ-E0608.
// - AZ-E0606: the only allowed positions are parameter, `let` and `for`
//   variable types, so the base of `type S = semantic B` is forbidden too; a
//   forbidden reference type is reported once, its own arguments not again.
// - Fixes are offered only when applying them creates no new error (§7.2):
//   AZ-E0602 inserts `move ` when the move is valid, no reference on the
//   variable is live and the flow pass, rerun with that move, reports no new
//   AZ-E0601 (a consuming receiver becomes `(move x)`); else it appends
//   `.clone()` for `String`, `Bytes`, `Shared<T>`, and (STD-5) a `List` or
//   `Dictionary` whose element types hold no `Own` (held_own, typecheck.hpp), when
//   no `Mut` on the variable is live; a bare `Mut` gets `mut ` when nothing else in
//   its statement (or its
//   new live range) mentions it. AZ-E0607/AZ-E0608 move the statement S holding
//   the offending use after U, the last use of a `let`-bound reference or of
//   one derived from it, when S and U share a block, S precedes U, the
//   reference is the only one live on the root, S mentions neither the
//   reference nor one derived from it, S shares no variable with the
//   statements after it through U (so none mentions S's root), and none of
//   those statements returns.
namespace azri {

void check_ownership(const SourceFile& source, const ast::File& file,
                     const ResolvedProgram& program, const TypedProgram& typed,
                     DiagnosticSink& sink);

}  // namespace azri
