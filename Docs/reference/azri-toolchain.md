# AZRI MVP Toolchain Reference

This file holds the diagnostic catalogs (§7.4, §7.5) and the CLI contract (§8) of the MVP language reference `Docs/reference/azri-mvp.md` (called "the reference"), under the reference's own section numbers, and is normative like it; a card that changes this behavior updates this file in the same card. The reference's tags apply here, and a section cited here but not found here (§1-§7.3, §9) is in the reference.

## 7. Diagnostics

### 7.4 Catalog of MVP checker diagnostics

Codes, one-line meanings and fixes are [proposal]; each underlying rule keeps the tag it has where §1-§6 define it.

| Code | Meaning | Fix |
|---|---|---|
| AZ-E0001 | source is not valid UTF-8, or starts with a BOM | BOM: delete it; otherwise none |
| AZ-E0002 | character not allowed outside strings and comments | `;`: delete it; otherwise none |
| AZ-E0003 | unterminated string literal | none |
| AZ-E0004 | invalid escape sequence | none |
| AZ-E0005 | malformed numeric literal | none |
| AZ-E0006 | keyword or reserved word used as an identifier, or a non-local, non-field declaration named `result` | none |
| AZ-E0007 | layout differs from the canonical formatter output | replace the file with the formatter output |
| AZ-E0101 | unexpected token, used only when no more specific code applies (§2); the message lists the expected tokens; a `let`, `if`, `while`, `for`, `match` or `expect` right after `=>` has its own message ("an arm takes a block, `return`, an assignment or an expression statement; put this `<keyword>` statement in a block") | `--` followed by an operand: replace it with `- -` (§1.6); a statement keyword after `=>`: wrap that statement in a block (`Pattern => {`, the statement lines, `}`, as `azri fmt` lays it out); otherwise none |
| AZ-E0102 | missing `effects:` clause | insert `effects:` with the computed set |
| AZ-E0103 | contract or effects clauses out of order | reorder the clause lines |
| AZ-E0104 | `let` without a type | insert the computed `: T` |
| AZ-E0105 | `try` outside the allowed positions | none |
| AZ-E0106 | module line missing, or not matching the file stem | insert or replace with the expected name |
| AZ-E0107 | positional argument where named ones are required, or the reverse | add parameter names when the count matches, or delete the names |
| AZ-E0108 | named arguments missing, unknown, duplicated or out of order | reorder when the name set matches |
| AZ-E0109 | struct literal fields missing, unknown, duplicated or out of order | reorder when the field set matches |
| AZ-E0110 | `expect` outside a test case, or `return` inside one | none |
| AZ-E0111 | unfilled hole: `azri run` or `azri test` on a program that still has a hole (one per hole) | none |
| AZ-E0112 | `hole` in a `requires:` or `ensures:` clause, or a `hole` statement that is not the last statement of a function body | none |
| AZ-E0201 | unresolved name, field, method or variant | the single candidate within edit distance 2 |
| AZ-E0202 | duplicate declaration, or a redeclared built-in name | none |
| AZ-E0203 | shadowing: a name reuses a visible or top-level name | none |
| AZ-E0204 | identifier violates the naming shape | rename all occurrences, if collision-free |
| AZ-E0205 | user enum variant not qualified | qualify it with its unique enum |
| AZ-E0206 | test target is not a declared function | none |
| AZ-E0301 | type mismatch: expected and found types differ | `ref `, lossless `from`, or semantic `S.from` (§5.2) |
| AZ-E0302 | non-`Bool` condition or logic operand | none |
| AZ-E0303 | operator or method not defined for the operand type; never used for logic operands (AZ-E0302) or for equality and ordering (AZ-E0304, AZ-E0318) | for `-L.m(...)` with a literal `L` (§1.4): `(-L).m(...)`; otherwise none |
| AZ-E0304 | `==`, `!=` or an ordering between different types | none |
| AZ-E0305 | literal out of range for its type | none |
| AZ-E0306 | type of a literal or constructor cannot be determined | none |
| AZ-E0307 | integer literal where `Float64` is expected | decimal literal: append `.0`; hex or binary literal: none |
| AZ-E0308 | wrong number of arguments | none |
| AZ-E0309 | non-exhaustive `match` (the message lists the missing variants) | none |
| AZ-E0310 | duplicate `match` arm | delete the later arm |
| AZ-E0311 | invalid pattern or scrutinee type | `Ref`/`Mut` scrutinee of an enum, `Option` or `Result`: insert `ref `; otherwise none |
| AZ-E0312 | non-`Unit` function can finish without `return` | none |
| AZ-E0313 | unreachable statement | delete the unreachable statements |
| AZ-E0314 | non-`Unit` value discarded | prefix `let _: T = ` |
| AZ-E0315 | `try` error type differs from the function's error type | append `.map_error(Enum.Variant)` when unique |
| AZ-E0316 | `try` operand is not a `Result`/`Option`, or the kind differs from the return type | none |
| AZ-E0317 | unknown type, wrong type-argument count, or broken type-argument rule | none |
| AZ-E0318 | equality or ordering on a type that lacks it | none |
| AZ-E0319 | invalid converter or converter reference | none |
| AZ-E0320 | `result` in `requires`, or in `ensures` of a `Unit` function | none |
| AZ-E0321 | `for` collection is a place whose type is not `Vector<T>`, `Ref<Vector<T>>` or `Mut<Vector<T>>` (a non-place there is AZ-E0101) | none |
| AZ-E0401 | operators of different families mixed without parentheses | parenthesize per §3.3 |
| AZ-E0402 | `*`, `/` or `%` after `/` or `%` without parentheses | parenthesize the left part |
| AZ-E0403 | chained comparison or shift operators | shift: parenthesize the left part; comparison: none |
| AZ-E0404 | different bitwise or logic operators mixed | parenthesize per §3.3 |
| AZ-E0405 | `!` or `~` operand inside another family's operator | parenthesize the prefixed operand |
| AZ-E0501 | effect used but not declared | add the effect |
| AZ-E0502 | effect declared but not used | remove it, or write `none` |
| AZ-E0503 | unknown or duplicate effect, `none` combined, or non-canonical order | delete or reorder |
| AZ-E0504 | contract calls a function that has effects | none |
| AZ-E0601 | use after move | none (a note shows the move) |
| AZ-E0602 | non-copy place used by value without `move` (or a bare `Mut`) | insert `move `, `mut `, or `.clone()` (§5.5) |
| AZ-E0603 | invalid `move` operand | copy type, except a `match ref` binder: delete `move `; otherwise none |
| AZ-E0604 | write to an immutable place | insert `mut ` in the root's `let` |
| AZ-E0605 | write through `Ref` or `Shared` | none |
| AZ-E0606 | `Ref`/`Mut` in a forbidden position | none |
| AZ-E0607 | locked variable changed while a `Ref` from it is live (including a `for` collection) | move the statement after the last use (§5.6) |
| AZ-E0608 | variable used while a `Mut` from it is live | move the statement after the last use (§5.6) |
| AZ-E0609 | `mut x` together with another use of `x` in one call | none |
| AZ-E0610 | `Ref`/`Mut` variable rebound or declared `let mut` | `let mut`: delete `mut `; otherwise none |
| AZ-E0611 | `ref`/`mut`/`move` applied to a non-place | none |
| AZ-E0612 | redundant `ref` on a `Ref` variable | delete `ref `; not reported on a `match` scrutinee |
| AZ-E0701 | no `entry main` for `run`, or more than one entry | none |
| AZ-E0703 | test block without a case, or case without `expect` | none |
| AZ-E0704 | file longer than 800 lines | none |
| AZ-E0705 | function or case body with more than 80 statements | none |
| AZ-H0001 | typed hole: a task with its expected type, the names in scope with their types and the declared effects of the enclosing function (severity `hole`, never an error); a function with a hole does not report AZ-E0502, as the hole may use any declared effect | none |
| AZ-W0001 | function unreachable from `entry` and tests | delete the item |
| AZ-W0002 | file changed outside the edit API since receipt r<N> | none |

AZ-W0002 [proposal, spec §12.2] is not found by the check of one source file: the nearest ancestor directory that holds `.azri/receipts.jsonl` has a receipt listing the file, and the file's current hash differs from the `after` hash of the last such receipt. `azri check`, `azri run`, `azri test` and the workspace check report it as a warning with an empty span at 0; it never changes an exit code. Every commit of the edit API appends one such receipt.

### 7.5 Runtime panic codes

| Code | Meaning |
|---|---|
| AZ-P0001 | integer overflow |
| AZ-P0002 | integer division or remainder by zero |
| AZ-P0003 | vector index or string byte index out of bounds |
| AZ-P0004 | `requires` violated |
| AZ-P0005 | `ensures` violated |
| AZ-P0006 | explicit `panic(message)` |
| AZ-P0007 | invalid string slice bounds |
| AZ-P0008 | shift amount of 64 or more |
| AZ-P0009 | call depth limit exceeded |
| AZ-P0010 | step limit exceeded |
| AZ-P0011 | empty separator in `split` |

All rows are [proposal]; panic as an abort is [spec].

AZ-P0010 is reachable only under a step limit, which `azri run` and `azri test` never set: `run` and `test` through `azri mcp` stop a program after 100,000,000 VM instructions (per test case under `test`) with this panic, exit code 4 like every panic (§8.1, `Docs/reference/azri-mcp.md`).

## 8. CLI contract

### 8.1 Commands

```text
azri check [--json] <file.azr>
azri run   [--json] <file.azr> [program-args...]
azri test  [--json] <file.azr>
azri fmt   <file.azr>
azri mcp   [<dir>]
```

- `check` runs the full static check (lexing, layout, syntax, names, types, effects, ownership and references, policy) without executing anything [spec].
- The check runs in stages: lexing and syntax; names; types, effects, contracts and policy; ownership and references. A stage runs only when every earlier stage reported no error (warnings do not stop it), so a later stage never reports a false error caused by an earlier one [owner decision].
- Layout (AZ-E0007, §1.8) is the last stage: it runs only when every other stage reported no error [proposal]. A layout difference never causes a false error in another stage, so checking it first would only hide real errors behind one that `azri fmt` removes; checked last, it costs at most one extra round. Like every error, AZ-E0007 stops `run` and `test`.
- The run-only AZ-E0701 (no `entry main`) belongs to the types stage of `run` [proposal].
- `run` always performs the full check first and executes only when no error remains [spec]. `program-args` reach the program through `args()` [proposal].
- `test` performs the full check first [spec: no mode skips the check], then runs every case of every test block in source order [proposal].
- A hole is a task for `check` (AZ-H0001, §7.4) and a refusal for `run` and `test` (AZ-E0111) [proposal]. The hole report is the last stage, after layout, and runs only for a program without errors, so `azri fmt` and `check` never block on a hole.
- `fmt` lexes and parses, then rewrites the file in place with the canonical layout only when the bytes differ, printing nothing; on a lexical or syntax error it leaves the file untouched [proposal].
- The source path must end in `.azr` [spec: owner decision].
- `mcp` serves the workspace at `<dir>` (default: the current directory) to an MCP host: JSON-RPC 2.0 over stdin and stdout, one message per line, until stdin ends; then it exits 0 [spec §6.2]. Its seven tools (`read`, `edit`, `transaction`, `check`, `test`, `run`, `explain`) are the only way the host changes a program; `Docs/reference/azri-mcp.md` is their contract. stdout carries only protocol messages. A second argument, or a `<dir>` that is not a directory, is a usage error on stderr (`usage: azri mcp [<dir>]`), exit 2, before anything is served. `run` and `test` through `mcp` stop after 100,000,000 VM instructions with AZ-P0010; the commands above have no such limit [proposal].
- `azri --version` prints `azri <version>` to stdout and exits 0. `<version>` is `<project version>+<commit>`: `<commit>` is the first 12 hex digits of git HEAD of the source tree, captured on every build (not at configure time), with `.dirty` appended when tracked files differ from HEAD; without git or a repository it is `unknown` (`azri 0.0.0+0123456789ab`, `azri 0.0.0+0123456789ab.dirty`, `azri 0.0.0+unknown`). A build where nothing changed rewrites nothing. This lets an agent tell a stale binary from the current source. A missing or unknown command keeps P0's usage error, exit 2; the usage text lists the file commands only [proposal: P0 contract kept].

### 8.2 Exit codes

| Code | Meaning | Tag |
|---|---|---|
| 0 | check: no errors. run: `main` returned `ExitCode.Success`. test: no failed case and at least one executed. fmt: done. `--version`. mcp: stdin ended | [proposal] |
| 1 | run: `main` returned `ExitCode.Failure`. test: a case failed, or zero cases executed. mcp: stdout failed | [proposal]; "zero executed is not a pass" [spec §6.8] |
| 2 | usage error: missing or unknown command, wrong arguments, a file that is missing or unreadable, or the wrong extension (P0's `exit_usage`); for mcp also a `<dir>` that is not a directory, or (Windows) stdin and stdout that cannot be put in binary mode | [proposal] |
| 3 | at least one error diagnostic; nothing was executed | [proposal] |
| 4 | runtime panic | [proposal] |

### 8.3 Streams

- stdout carries only program output (`print`), the `test` report and `--version`; stderr carries diagnostics, panic reports, usage errors (a reason line followed by the usage text, as in P0) and `print_error` output [proposal]. Under `azri mcp`, stdout carries only protocol messages: a tool's diagnostics and its program's stdout and stderr travel inside the tool result (`Docs/reference/azri-mcp.md`), and only a usage error before serving goes to stderr.
- A text diagnostic with a fix prints, after its `  fix: <title>` line, one line per edit of that fix, in order [proposal]: `    edit <line>:<col>-<line>:<col>: <replacement>`, the span as in the diagnostic line and the replacement as a JSON string literal (quotes, backslashes and control characters escaped, as in `--json`). An empty replacement is a deletion; an empty span is an insertion. A replacement longer than 200 bytes prints as `<N bytes>` instead, so AZ-E0007, which replaces the whole file, stays one short line. `--json` output is unchanged: it always carries the whole replacement. Example, the fix of AZ-E0101 for `Some(v) => expect v == 5` in a test case (the second edit closes the block):

```text
error[AZ-E0101]: calc.azr:12:24-12:30: an arm takes a block, `return`, an assignment or an expression statement; put this `expect` statement in a block
  fix: put the statement in a block
    edit 12:24-12:24: "{\u000a                "
    edit 12:37-12:37: "\u000a            }"
```

- On success, `check` and `fmt` print nothing, hole lines aside [proposal].
- A hole (reference §5.2) is one `check` line, `hole[AZ-H0001]: <file>:<span>: expected <Type>; in scope: <name>: <Type>, ...; effects: <effects>` [proposal]. The names are the parameters and locals visible at the hole, in declaration order, the innermost binding of a name only; `effects` are the declared effects of the enclosing function in canonical order. Either list is `none` when empty. A hole line has no `note` or `fix` lines. With `--json` it is the §7.3 object with severity `hole`, an empty `notes` and three more fields: `expected` (the type text), `scope` (`[{"name":"a","type":"Int64"}]`, same order) and `effects` (names, `[]` for `none`). Hole lines never change an exit code: `check` exits 0 when no error remains. `run` and `test` print `error[AZ-E0111]: <file>:<span>: unfilled hole: expected <Type>; ...` for each hole instead and exit 3 without executing anything.
- The `test` report gives one line per case in execution order, then a summary line [proposal]:

```text
pass calculate "precedence"
fail calculate "division by zero" at calc.azr:41:9
test result: 1 passed, 1 failed, 2 executed
```

### 8.4 Reference program: `examples/calculator.azr`

A tokenizer plus a recursive-descent evaluator for integer expressions. It uses `struct`; `enum` with payloads; `match`; `Result` with explicit `map_error` conversion; `Vector`; typed `let`s; `effects: io.stdout`; `Ref` and `Mut` parameters with reborrows; a `requires` contract; `move`; and a read-only `for`.

`azri check examples/calculator.azr` prints nothing and exits 0. `azri run examples/calculator.azr` exits 0 with empty stderr and prints exactly this stdout:

```text
2 * (3 + 4) = 14
1 + 2 * 3 = 7
(8 - 2) / 3 = 2
-5 + 12 = 7
17 / 5 = 3
7 / (2 - 2) -> error: division by zero
4 + -> error: unexpected end of input
3 $ 4 -> error: unexpected character at byte 2
4 × 2 -> error: unexpected character at byte 2
2 * * 3 -> error: unexpected token at index 2
(1 + 2) 3 -> error: trailing input at token 5
9223372036854775807 + 1 -> error: overflow
99999999999999999999 -> error: number too large at byte 0
```

`azri test examples/calculator.azr` exits 0 and prints:

```text
pass calculate "precedence"
pass calculate "division by zero"
test result: 2 passed, 0 failed, 2 executed
```
