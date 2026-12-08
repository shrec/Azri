# AZRI modules (M1)

Status: proposal, 2026-12-08, awaiting the owner's decision. It is the first prerequisite of the scale chains (`Docs/specs/2026-12-08-azri-scale-chains.md` §2, §5). The manifesto puts modules and packages in P5 (§13); M1 brings modules forward and leaves packages, `azri publish` and search paths in P5.

## 1. Why

- AZ-E0704 caps a file at 800 lines, and a program is one file with no imports (`Docs/reference/azri-mvp.md` §5.1). Today no AZRI program can exceed 800 lines.
- S1 needs programs of about 1,200 lines and more, split into the same modules in every language.
- The rule that every name resolves at compile time (manifesto §6, spec §6.3) must hold across files too, including for the MCP edit gate: an edit may not leave a caller in another file broken.

## 2. Starting point: established module practice

M1 adopts what mature module systems already ship and their style guides or tools enforce. Each row is one practice, where it is established, and the decision of §3 that takes it. §3 then adds what makes modules cheaper for an AI agent, where established practice is silent or leaves a choice open.

| Practice | Established in | M1 |
|---|---|---|
| One file is one module, and its name follows from its path | Python, OCaml, Elm, Gleam, Haskell | D1, D7 |
| Imports are explicit and resolve at compile time | Go, Elm, Gleam, OCaml, Haskell | D1, D5 |
| Items of another module are used qualified | Go (`pkg.Name`), OCaml (`Module.x`), Elm and Gleam (`module.fn`), Haskell (`import qualified`) | D2 |
| Items are private unless exported | Gleam and Zig (`pub`), Elm (`exposing`), Go (capitalised names), Swift (`internal` by default) | D3 |
| An import cycle is an error | Go, Elm, Gleam, OCaml | D4 |
| An unused import is an error | Go | AZ-E0210 |
| The formatter sorts imports | gofmt, isort and ruff, clang-format (`SortIncludes`), dotnet format | D1 |
| No wildcard imports | Google Java Style, PEP 8, Go linters (dot imports) | D2, D7 |
| A module's interface can be read without its bodies | OCaml `.mli`, `go doc`, C# reference assemblies | D8 |
| A changed interface re-checks its dependents only | OCaml (`.cmi`), GHC (interface hashes) | §5 |

## 3. Decisions

D1 to D6 take the practices of §2. Each decision states its reason. Where the reason is a prediction, §7 names the measurement that revisits it.

**D1. A module is one file; `use` names a module.** After the `module Name` line and its blank line come the `use` lines, one per line, sorted by name (`azri fmt` sorts them), then one blank line:

```azri
module Books

use Ledger
use Stock

pub fn sale_entry(sale: Ref<Stock.Sale>) -> Ledger.Entry
effects: none
{
    return Ledger.entry(Ledger.Kind.Income, sale.amount)
}
```

`use Ledger` names the file `ledger.azr` in the directory of the using file: the inverse of the AZ-E0106 stem rule (`WordCount` is `word_count.azr`). There is no search path, subdirectory, alias or wildcard in M1.

**D2. Every item from another module is written qualified: `Ledger.post`, `Ledger.Journal`, `Ledger.Kind.Income`.** There is no `use Ledger.{post}` form.

- It extends a rule AZRI already has: a user variant is written `Enum.Variant` (AZ-E0205).
- An unqualified import would bring names into scope that AZ-E0203 (no shadowing) then forbids for every local, parameter and binder of the file. Qualification adds no shadowing class.
- Each use site names its origin, so an agent reading one function knows which file defines a name without reading the file's header. Locality is the property S1 measures (scale spec §1).

**D3. Items are private by default; `pub` exports one.** `pub` may precede `fn`, `struct`, `enum` and `type`. Every field and variant of a `pub` struct or enum is visible; per-field visibility is left out until a measurement asks for it. `entry main` and `test` blocks are never `pub`.

- A change to a private item cannot break another file. The checker, the MCP edit gate (D6) and an agent all know that the blast radius of a private edit is its own file.

**D4. No cycles.** The `use` graph is acyclic. A cycle is an error, so every program has a dependency order, and checking, testing and incremental re-checking follow it.

**D5. The program is the root file plus every module it reaches.** The command line names one `.azr` file, the root. The program is the root and every file reachable from it through `use`, all in the root's directory. Any file can be a root: `azri check ledger.azr` checks `ledger.azr` and its dependencies.

**D6. The MCP edit gate checks every dependent.** An edit, or a transaction commit, commits only when no file of the workspace that reaches an edited file through `use` has an error. A changed `pub` signature that breaks a caller in another file is refused with that caller's diagnostics.

D7 to D10 are the AI-friendly additions. Each one makes a name, a dependency or a blast radius answerable from one place, without reading or searching other files.

**D7. One spelling per item, and the name gives the file.** Outside its module an item is written one way only, `Module.item`. There is no alias (`use X as Y`), re-export, wildcard or nested path. The module name and the file path determine each other: `Ledger` is `ledger.azr` and `ledger.azr` is `Ledger` (AZ-E0106).

- A literal search for `Ledger.post` finds every use in the program. A rename is a mechanical text change, and a diff names the origin at every changed site.
- A qualified name leads to its defining file with no search path, build file or index.
- Established practice discourages wildcards and aliases (§2); M1 makes them unwritable, the stricter default first.

**D8. A module's interface reads without its bodies.** MCP `read` with `view: "pub"` returns the outline of the module's `pub` items only (`Docs/reference/azri-mcp.md` §4), each followed by what `explain` gives for it: the signature, `effects:`, `requires:` and `ensures:`, and every field and variant of a `pub` type. No body text.

- An agent that calls a module needs its contract, not its implementation.
- The view is derived from the code, never written by hand, so it cannot drift from it. It is the same interface whose hash keys incremental checking (§5).

**D9. `explain` lists the dependents of a `pub` item.** For a `pub` item, `explain` adds one `used: <file>:<line>` line per use site in the program. For a private item it adds `used: this file only`.

- The list is exact, because every name resolves at compile time and has one spelling (D2, D7). An agent sees the blast radius of a signature change before it edits; D6 enforces the same set after.

**D10. A diagnostic across modules names both sides.** When a diagnostic involves an item of another module (AZ-E0208, AZ-E0211, a type mismatch against a `pub` signature, a D6 refusal), it gives the use site's `file:line` and the definition's `file:line`. Its fix applies to one named file.

- The agent reading the diagnostic does not open or search a second file to find the other side.

## 4. Diagnostics

The names group of the catalog (`Docs/reference/azri-toolchain.md`) ends at AZ-E0206. M1 adds:

| Code | Meaning | Fix |
|---|---|---|
| AZ-E0207 | `use` names a module whose file does not exist in the directory | the single module within edit distance 2 |
| AZ-E0208 | `M.x` names an item of `M` that is not `pub` | none |
| AZ-E0209 | the `use` graph has a cycle (a module using itself included); reported at the `use` line that closes it, with the cycle's modules in order | none |
| AZ-E0210 | a `use` whose module is never named in the file | delete the line |
| AZ-E0211 | a `pub` item's signature or a `pub` struct's field names a private type | none |
| AZ-E0212 | `entry main` in a module other than the root of `azri run` | none |

Also:

- An unqualified name that only a used module declares stays AZ-E0201, with the fix "qualify it", when exactly one used module declares it `pub`.
- A top-level type named like a used module, or the same module used twice, is AZ-E0202.
- `pub` before `entry`, `test` or a local is a syntax error (AZ-E0101).

AZ-E0210 is an error, not a warning: the stricter default first (decide by measurement).

## 5. Commands

| Command | M1 contract |
|---|---|
| `check <root>` | Checks every module of the program. Each stage of `Docs/reference/azri-toolchain.md` §8.1 runs over the whole program and only when no module had an error in an earlier stage. Each diagnostic names its file. |
| `run <root> [args]` | As before. The root holds `entry main`; no other module may hold one (AZ-E0212). |
| `test <root>` | Runs the test blocks of every module, dependencies first, then each module's source order. Zero executed is still not a pass. |
| `fmt <file>` | One file, as before, and sorts its `use` lines. |
| `skeleton <file> <fn>` | As before. The result is checked as the program rooted at `<file>`. |
| `mcp [<dir>]` | `check`, `test` and `run` take a root file. `read`, `edit` and `explain` work on one file; `read` has the interface view (D8), and `explain` follows `M.x` into another file and lists the dependents of a `pub` item (D9). Transactions already span files (`Docs/reference/azri-mcp.md` §6); the edit gate is D6. |

- The limits stay per file: AZ-E0704 (800 lines) and AZ-E0705 (80 statements per body).
- A panic report and every diagnostic give `file:line`.

**Incremental checking.** A module's result is keyed by its text hash and the hashes of the `pub` interfaces of its dependencies.

- An edit inside a private body re-checks only its module.
- An edit to a `pub` signature re-checks the module's dependents.

The MVP target of under 100 ms per edit check on a 10k-line project (manifesto §13) applies to a 10k-line program of several modules.

## 6. Cards

Each card declares `git diff --check` as its validation. The repository quality checks are the build and test gate. Docs travel with code.

| Card | Scope | Done when |
|---|---|---|
| M1-1 | lexer, parser and fmt: `use` lines, `pub`; the grammar in `azri-mvp.md` §2 and the layout rule L2 | `use` and `pub` parse and format; fmt sorts `use` lines; the syntax errors of §4 |
| M1-2 | the program loader and resolver: files, the `use` graph, qualified names, visibility; typing across modules; diagnostics that name both sides (D10) | AZ-E0207 to AZ-E0212 each have a failing and a passing test; a three-module program checks clean; a cross-module diagnostic gives both `file:line` |
| M1-3 | lowering and the VM link every module; `run` and `test` over the program; the CLI and toolchain §8 | a multi-file example in `examples/` runs and tests green on Windows and Linux |
| M1-4 | MCP: the D6 edit gate, `explain` across files with the dependents of a `pub` item (D9), the interface view (D8), the incremental key | an edit breaking a caller in another file is refused with that caller's diagnostic; `explain` on a `pub` item lists exactly its use sites; the interface view holds no body text; the edit-check benchmark is measured on a multi-module program |
| M1-5 | `Docs/reference/azri-compact.md`: one module section the AZRI arms read | every example in it checks |

M1-2 depends on M1-1; M1-3 and M1-4 depend on M1-2; M1-5 can run beside M1-3.

## 7. Measurement

- D2 is a prediction: qualified names cost tokens and buy locality. In `scale-1`, if AZ-E0201 qualification errors plus AZ-E0207 to AZ-E0212 are more than a quarter of the AZRI arms' checker rejections, D2 is revisited with an explicit import form as the alternative.
- D3 is revisited if private-by-default causes more than a quarter of those rejections (AZ-E0208, AZ-E0211).
- D8 and D9 are predictions about what an agent reads. `scale-1` reports, per AZRI step, how often the interface view and `explain` are called and the bytes of source read. A tool no arm calls is a candidate for removal, not for a place in the reference.
- None of these thresholds changes H-LH1–6 or their verdict.
