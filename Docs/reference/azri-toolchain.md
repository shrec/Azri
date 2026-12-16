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
| AZ-E0006 | keyword or reserved word used as an identifier, or a non-local, non-field declaration named `result`, or a local named `expect` inside a test case body; the message names the word and its kind ("`while` is a keyword and cannot be a name", "`loop` is a reserved word and cannot be a name", "`expect` is the keyword of the expect statement in a test case body and cannot be a name"), and `result` keeps its own ("`result` names only locals and fields"); the contextual words `entry`, `test`, `case`, `expect` and `semantic` are names outside their one position (reference §1.3) | none |
| AZ-E0007 | layout differs from the canonical formatter output | replace the file with the formatter output |
| AZ-E0101 | unexpected token, used only when no more specific code applies (§2); the message lists the expected tokens; a keyword where an expression is expected appends that it is no name ("unexpected `while`; expected an expression; `while` is a keyword, not a name"); a `let`, `if`, `while`, `for`, `match` or `expect` statement right after `=>` has its own message ("an arm takes a block, `return`, an assignment or an expression statement; put this `<keyword>` statement in a block") | `--` followed by an operand: replace it with `- -` (§1.6); a statement keyword after `=>`: wrap that statement in a block (`Pattern => {`, the statement lines, `}`, as `azri fmt` lays it out); otherwise none |
| AZ-E0102 | missing `effects:` clause | insert `effects:` with the computed set |
| AZ-E0103 | contract or effects clauses out of order | reorder the clause lines |
| AZ-E0104 | `let` without a type | insert the computed `: T` |
| AZ-E0105 | `try` outside the allowed positions | none |
| AZ-E0106 | module line missing, or not matching the file stem | insert or replace with the expected name |
| AZ-E0107 | positional argument where named ones are required: every call of a function, built-in function or method names its arguments (§2) | add the parameter names when the count matches |
| AZ-E0108 | named arguments missing, unknown, duplicated or out of order | reorder when the name set matches |
| AZ-E0109 | struct literal fields missing, unknown, duplicated or out of order | reorder when the field set matches |
| AZ-E0110 | `expect` outside a test case, or `return` inside one | none |
| AZ-E0111 | unfilled hole: `azri run` or `azri test` on a program that still has a hole (one per hole) | none |
| AZ-E0112 | `hole` in a `requires:` or `ensures:` clause, or a `hole` statement that is not the last statement of a function body | none |
| AZ-E0201 | unresolved name, field, method or variant; in a module of a program also `M.x` naming nothing of the used module `M`, and an unqualified name that only used modules declare; an integer free function called as a method or type-qualified operation of an integer type is AZ-E0322 instead | the single candidate within edit distance 2; an unqualified name that exactly one used module declares `pub`: qualify it (`M.x`) |
| AZ-E0202 | duplicate declaration, or a redeclared built-in name; in a module of a program also a second `use` of one module, and a top-level type named like a used module | none |
| AZ-E0203 | shadowing: a name reuses a visible or top-level name | none |
| AZ-E0204 | identifier violates the naming shape | rename all occurrences, if collision-free |
| AZ-E0205 | user enum variant not qualified | qualify it with its unique enum |
| AZ-E0206 | test target is not a declared function | none |
| AZ-E0207 | `use M` names a module whose file (`m.azr`, the inverse of the AZ-E0106 stem rule) does not exist or cannot be read in the root's directory, or is present there only under another letter case (`M.azr`; the message names the file found), on every platform alike; reported at the module name. The directory is listed once, up to 4096 entries; a larger one offers no fix and no letter-case check | the single module file of the directory within edit distance 2 |
| AZ-E0208 | `M.x` names an item of the used module `M` that is not `pub`; the message gives the definition's `file:line` | none |
| AZ-E0209 | the `use` graph has a cycle (a module using itself included); reported at the `use` line that closes it, the message lists the cycle's modules in order (`Alpha -> Beta -> Alpha`) | none |
| AZ-E0210 | a `use` line whose module no qualified name of the file names | delete the line (the only `use` line with the blank line after it) |
| AZ-E0211 | a `pub` item of a module other than the root names a private type of its module: a `pub` function's parameter or result, a `pub` struct's field, a `pub` enum's payload or a `pub` semantic type's base; the message gives the type's `file:line` | none |
| AZ-E0212 | `entry main` in a module other than the root | none |
| AZ-E0301 | type mismatch: expected and found types differ | `ref `, lossless `from`, or semantic `S.from` (§5.2), written `S.from(x: v)` |
| AZ-E0302 | non-`Bool` condition or logic operand | none |
| AZ-E0303 | operator or method not defined for the operand type, `b[i]` of a `Bytes` used as a place (assigned, `ref`, `mut`) included; never used for logic operands (AZ-E0302) or for equality and ordering (AZ-E0304, AZ-E0318) | for `-L.m(...)` with a literal `L` (§1.4): `(-L).m(...)`; otherwise none |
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
| AZ-E0315 | `try` error type differs from the function's error type | append `.map_error(c: Enum.Variant)` when unique |
| AZ-E0316 | `try` operand is not a `Result`/`Option`, or the kind differs from the return type | none |
| AZ-E0317 | unknown type, wrong type-argument count, or broken type-argument rule | in a module of a program, an unknown type gets the AZ-E0201 fixes: an unqualified `T` that exactly one used module declares `pub`: qualify it (`M.T`); `M.T` that the used module `M` does not declare: the single `pub` type of `M` within edit distance 2; otherwise none |
| AZ-E0318 | equality or ordering on a type that lacks it, including `contains` and `index_of` on a `List<T>` whose `T` has no `==` | none |
| AZ-E0319 | invalid converter or converter reference | none |
| AZ-E0320 | `result` in `requires`, or in `ensures` of a `Unit` function | none |
| AZ-E0321 | `for` collection is a place whose type is not `List<T>` or `Dictionary<K, V>`, or a `Ref` or `Mut` of one (a non-place there is AZ-E0101) | none |
| AZ-E0322 | an integer free function of §4.6 (`checked_add`, `checked_sub`, `checked_mul`, `checked_div`, `checked_rem`, `checked_neg`, `wrapping_add`, `wrapping_sub`, `wrapping_mul`, `wrapping_neg`) called as a method of an `Int32`, `Int64`, `UInt64`, `Int256` or `UInt256` receiver (`x.wrapping_sub(b: y)`, `x.wrapping_sub(y)`) or as a type-qualified operation of one of these types (`Int64.wrapping_add(a: x, b: y)`, `Int64.wrapping_add(x, y)`); the message is "`wrapping_sub` is a free function: write `wrapping_sub(a: ..., b: ...)`" (`(a: ...)` for the `_neg` ones). Any other unresolved method or type-qualified operation stays AZ-E0201 | when the argument count fits (a method: one argument, none for `_neg`; type-qualified: two, one for `_neg`): replace the whole call with the free call, arguments named in order, the receiver's text as `a:` and its argument as `b:`, or the type-qualified arguments as `a:` and `b:` without the type prefix (`wrapping_sub(a: x, b: y)`); none when an argument's label names another place (`Int64.wrapping_sub(b: y, a: x)`, `x.wrapping_sub(a: y)`), whose operands the fix would swap; otherwise none |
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
| AZ-E0602 | non-copy place used by value without `move` (or a bare `Mut`) | insert `move `, `mut `, or `.clone()` on a `String`, `Bytes`, `Shared<T>`, or a `List` or `Dictionary` whose elements hold no `Own` (§5.5) |
| AZ-E0603 | invalid `move` operand | copy type, except a `match ref` binder: delete `move `; otherwise none |
| AZ-E0604 | write to an immutable place | insert `mut ` in the root's `let` |
| AZ-E0605 | write through `Ref` or `Shared` | none |
| AZ-E0606 | `Ref`/`Mut` in a forbidden position | none |
| AZ-E0607 | locked variable changed while a `Ref` from it is live (including a `for` collection) | move the statement after the last use (§5.6) |
| AZ-E0608 | variable used while a `Mut` from it is live | move the statement after the last use (§5.6) |
| AZ-E0609 | `mut x` together with another use of `x` in one call, other than a §5.6 value read; the message writes the root's name for `x`, with a note at the `mut` | none |
| AZ-E0610 | `Ref`/`Mut` variable rebound or declared `let mut` | `let mut`: delete `mut `; otherwise none |
| AZ-E0611 | `ref`/`mut`/`move` applied to a non-place | none |
| AZ-E0612 | redundant `ref` on a `Ref` variable | delete `ref `; not reported on a `match` scrutinee |
| AZ-E0701 | no `entry main` for `run`, or more than one entry | none |
| AZ-E0703 | test block without a case, or case without `expect` | none |
| AZ-E0704 | file longer than 800 lines | none |
| AZ-E0705 | function or case body with more than 80 statements | none |
| AZ-H0001 | typed hole: a task with its expected type, the names in scope with their types and the declared effects of the enclosing function (severity `hole`, never an error), and, for a hole that is the whole body of a `fn`, the skeleton templates that fit it (§8.3); a function with a hole does not report AZ-E0502, as the hole may use any declared effect | none |
| AZ-W0001 | function unreachable from `entry` and tests | delete the item |
| AZ-W0002 | file changed outside the edit API since receipt r<N> | none |

AZ-W0002 [proposal, spec §12.2] is not found by the check of one source file: the nearest ancestor directory that holds `.azri/receipts.jsonl` has a receipt listing the file, and the file's current hash differs from the `after` hash of the last such receipt. `azri check`, `azri run`, `azri test` and the workspace check report it as a warning with an empty span at 0; it never changes an exit code. Every commit of the edit API appends one such receipt.

### 7.5 Runtime panic codes

| Code | Meaning |
|---|---|
| AZ-P0001 | integer overflow; also `b.push(byte: n)` on a `Bytes` with `n` outside 0..255 |
| AZ-P0002 | integer division or remainder by zero |
| AZ-P0003 | list index, string byte index or `Bytes` index `b[i]` out of bounds |
| AZ-P0004 | `requires` violated |
| AZ-P0005 | `ensures` violated |
| AZ-P0006 | explicit `panic(message)` |
| AZ-P0007 | invalid string or `Bytes` slice bounds |
| AZ-P0008 | shift amount of 64 or more |
| AZ-P0009 | call depth limit exceeded |
| AZ-P0010 | step limit exceeded |
| AZ-P0011 | empty separator in `split` |
| AZ-P0012 | `Dictionary.add` of a key that is present |
| AZ-P0013 | `d[key]` read, `ref`, `mut` or field write of a key that is absent (`d[key] = v` inserts instead) |
| AZ-P0014 | `exit(code: c)` with c outside 0..255 |

All rows are [proposal]; panic as an abort is [spec].

AZ-P0010 is reachable only under a step limit, which `azri run` and `azri test` never set: `run` and `test` through `azri mcp` stop a program after 100,000,000 VM instructions (per test case under `test`) with this panic, exit code 4 like every panic (§8.1, `Docs/reference/azri-mcp.md`).

## 8. CLI contract

### 8.1 Commands

```text
azri check [--json] <file.azr>
azri run   [--json] <file.azr> [program-args...]
azri test  [--json] <file.azr>
azri fmt   <file.azr>
azri fix   [--json] <file.azr>
azri skeleton [--json] <file.azr> <fn> [--template <name>]
azri skeleton --list
azri skeleton --show <name>
azri mcp   [<dir>]
```

- `check` runs the full static check (lexing, layout, syntax, names, types, effects, ownership and references, policy) without executing anything [spec].
- The check runs in stages: lexing and syntax; names; types, effects, contracts and policy; ownership and references. A stage runs only when every earlier stage reported no error (warnings do not stop it), so a later stage never reports a false error caused by an earlier one [owner decision].
- Layout (AZ-E0007, §1.8) is the last stage: it runs only when every other stage reported no error [proposal]. A layout difference never causes a false error in another stage, so checking it first would only hide real errors behind one that `azri fmt` removes; checked last, it costs at most one extra round. Like every error, AZ-E0007 stops `run` and `test`.
- The run-only AZ-E0701 (no `entry main`) belongs to the types stage of `run` [proposal].
- `run` always performs the full check first and executes only when no error remains [spec]. `program-args` reach the program through `args()` [proposal], and its standard input through `read_stdin()`, which reads it only when the program calls it, in binary mode on Windows (reference §4.6) [proposal].
- `test` performs the full check first [spec: no mode skips the check], then runs every case of every test block in source order [proposal]; in a program of several modules, module by module in dependency order (below).
- A hole is a task for `check` (AZ-H0001, §7.4) and a refusal for `run` and `test` (AZ-E0111) [proposal]. The hole report is the last stage, after layout, and runs only for a program without errors, so `azri fmt` and `check` never block on a hole.
- The file a command names is the root of a program: the root plus every module it reaches through `use` lines, all in the root's directory (`use Ledger` names `ledger.azr`; modules, `Docs/specs/2026-12-08-azri-modules-m1.md` D1, D5) [proposal]. Each module is read and parsed once; loading belongs to the syntax stage (AZ-E0207, AZ-E0209). Every later stage runs over every module, dependencies first, and only when no module had an error in an earlier stage. Diagnostics are printed in one rendering per file, the root's first, so every line names its file; a diagnostic about an item of another module also gives the definition's `file:line` (D10). A root without `use` lines reads no other file and gives exactly the output of a one-file program. `run` and `test` check the program the same way.
- `run` and `test` then link every module of a clean program into one image (modules M1-3) [proposal]: `M.f(...)` calls `f` of the module `M`, and a struct or enum of another module is the same type at run time, so its values compare, match and move as within one file. Loading a module runs nothing (D11): a module holds only items, so no code runs before `entry main` or a test case. `run` starts the root's `entry main`; no other module may hold one (AZ-E0212). A panic report gives, for the panic and for every frame of its call stack, the `file:line` in the module file that holds that code, and the frame of a function of another module is named `M.f` (a test case's frame keeps its one-file name, `test f "label"`, and its `file:line` names its module); under `--json` each frame's note spans its own file. `test` runs the cases of every module, dependencies first (the dependency order of the `use` graph, depth first along the `use` lines, the root last), each module's cases in source order; zero executed is still not a pass.
- `fmt` lexes and parses, then rewrites the file in place with the canonical layout only when the bytes differ, printing nothing; on a lexical or syntax error it leaves the file untouched [proposal].
- `fix` checks the program the file roots exactly as `check` does, applies the machine-applicable fixes (§7.2) of its error diagnostics and checks again, round after round, until a round applies nothing or 64 rounds ran; then it prints the remaining diagnostics to stderr as `check` does (text or `--json`) and exits with `check`'s code. It never runs the program, never creates a file and uses no cache (§8.6) [proposal]. Rules: (1) only the fix of an error, never a warning's (AZ-W0001 deletes a function) or a hole's; (2) never a guess: the fixes of AZ-E0201, AZ-E0207 and AZ-E0317, which pick a name within edit distance 2 and can change what the program means; (3) a round applies, per file in source order, every fix whose edits overlap no earlier selected fix of that file (two edits that start at one offset overlap); (4) when the check after a round reports more errors in the whole program than the check before it, the round is undone and its fixes are applied one at a time, each kept only when the next check reports fewer errors; (5) the rounds run on the texts in memory, and at the end a file is written only when its bytes changed, its LF kept; a file that cannot be written is a usage error, as for `fmt`, and neither it nor a later one is written. stdout gets one line per applied fix of a written file, `path:line:column: fixed AZ-Exxxx (<fix title>)`, at the fix's diagnostic in the file before that round; under `--json` one object per line with the keys `file`, `line`, `column`, `code` and `title`.
- The source path must end in `.azr` [spec: owner decision].
- `skeleton` inserts the structure of a tested template into a function whose body is `hole`, deterministically; §8.5 is its contract [proposal].
- `mcp` serves the workspace at `<dir>` (default: the current directory) to an MCP host: JSON-RPC 2.0 over stdin and stdout, one message per line, until stdin ends; then it exits 0 [spec §6.2]. Its eight tools (`read`, `edit`, `transaction`, `check`, `test`, `run`, `explain`, `skeleton`) are the only way the host changes a program; `Docs/reference/azri-mcp.md` is their contract. stdout carries only protocol messages. A second argument, or a `<dir>` that is not a directory, is a usage error on stderr (`usage: azri mcp [<dir>]`), exit 2, before anything is served. `run` and `test` through `mcp` stop after 100,000,000 VM instructions with AZ-P0010; the commands above have no such limit [proposal].
- `azri --version` prints `azri <version>` to stdout and exits 0. `<version>` is `<project version>+<commit>`: `<commit>` is the first 12 hex digits of git HEAD of the source tree, captured on every build (not at configure time), with `.dirty` appended when tracked files differ from HEAD; without git or a repository it is `unknown` (`azri 0.0.0+0123456789ab`, `azri 0.0.0+0123456789ab.dirty`, `azri 0.0.0+unknown`). A build where nothing changed rewrites nothing. This lets an agent tell a stale binary from the current source. A missing or unknown command keeps P0's usage error, exit 2; the usage text lists the file commands only [proposal: P0 contract kept].

### 8.2 Exit codes

| Code | Meaning | Tag |
|---|---|---|
| 0 | check: no errors. run: `main` returned `ExitCode.Success`. test: no failed case and at least one executed. fmt: done. fix: no error remains. `--version`. mcp: stdin ended. skeleton: inserted, or `--list` or `--show` printed | [proposal] |
| 1 | run: `main` returned `ExitCode.Failure`. test: a case failed, or zero cases executed. mcp: stdout failed. skeleton: refused, nothing changed | [proposal]; "zero executed is not a pass" [spec §6.8] |
| 2 | usage error: missing or unknown command, wrong arguments, a file that is missing or unreadable, or the wrong extension (P0's `exit_usage`); for mcp also a `<dir>` that is not a directory, or (Windows) stdin and stdout that cannot be put in binary mode; for skeleton also a template name that is not in the catalog | [proposal] |
| 3 | at least one error diagnostic; nothing was executed | [proposal] |
| 4 | runtime panic | [proposal] |
| 0..255 | run: the program called `exit(code: c)` (reference §6.1) and exits with c, after its output; a c of 0 to 4 is indistinguishable from the rows above, as for any program. The `run` tool of `azri mcp` replies the same `exit <code>` | [proposal] |

### 8.3 Streams

- stdout carries only program output (`print`), the `test` report, the `skeleton` result (§8.5), the `fix` lines (§8.1) and `--version`; stderr carries diagnostics, panic reports, usage errors (a reason line followed by the usage text, as in P0) and `print_error` output [proposal]. Under `azri mcp`, stdout carries only protocol messages: a tool's diagnostics and its program's stdout and stderr travel inside the tool result (`Docs/reference/azri-mcp.md`), and only a usage error before serving goes to stderr.
- A text diagnostic with a fix prints, after its `  fix: <title>` line, one line per edit of that fix, in order [proposal]: `    edit <line>:<col>-<line>:<col>: <replacement>`, the span as in the diagnostic line and the replacement as a JSON string literal (quotes, backslashes and control characters escaped, as in `--json`). An empty replacement is a deletion; an empty span is an insertion. A replacement longer than 200 bytes prints as `<N bytes>` instead, so AZ-E0007, which replaces the whole file, stays one short line. `--json` output is unchanged: it always carries the whole replacement. Example, the fix of AZ-E0101 for `Some(v) => expect v == 5` in a test case (the second edit closes the block):

```text
error[AZ-E0101]: calc.azr:12:24-12:30: an arm takes a block, `return`, an assignment or an expression statement; put this `expect` statement in a block
  fix: put the statement in a block
    edit 12:24-12:24: "{\u000a                "
    edit 12:37-12:37: "\u000a            }"
```

- On success, `check` and `fmt` print nothing, hole lines aside [proposal].
- A hole (reference §5.2) is one `check` line, `hole[AZ-H0001]: <file>:<span>: expected <Type>; in scope: <name>: <Type>, ...; effects: <effects>` [proposal], followed by `; templates: <name>, <name>` when the hole is the whole body of a `fn` (its only statement) whose shape matches templates (below). The names are the parameters and locals visible at the hole, in declaration order, the innermost binding of a name only; `effects` are the declared effects of the enclosing function in canonical order. Either list is `none` when empty. A hole line has no `note` or `fix` lines. With `--json` it is the §7.3 object with severity `hole`, an empty `notes` and three more fields: `expected` (the type text), `scope` (`[{"name":"a","type":"Int64"}]`, same order) and `effects` (names, `[]` for `none`), then a fourth, `templates` (an array of template names), only when the text form has `; templates:`. Hole lines never change an exit code: `check` exits 0 when no error remains. `run` and `test` print `error[AZ-E0111]: <file>:<span>: unfilled hole: expected <Type>; ...` for each hole instead and exit 3 without executing anything.
- The template hint of a hole [proposal, design 2026-12-08 decision 4]: it lists, in catalog order (`azri skeleton --list`), the names of the templates whose shape the enclosing `fn` matches by the rules of §8.5, so the catalog stays out of the reader's context until one fits. It appears only when the hole is the entire body of a `fn` (the body's only statement, as `azri skeleton` requires) and at least one template matches; every other hole, and a whole-body hole that matches nothing, prints and serializes exactly as without this rule. Example, for `fn load(source: Ref<String>) -> Result<List<Entry>, String>` with `effects: none` and the body `hole`: `hole[AZ-H0001]: prog.azr:8:5-8:9: expected Result<List<Entry>, String>; in scope: source: Ref<String>; effects: none; templates: parse_lines`, and in `--json` `"effects":[],"templates":["parse_lines"]`. `azri mcp` shows the same line in `check` (`Docs/reference/azri-mcp.md`).
- The `test` report gives one line per case in execution order, then a summary line [proposal]:

```text
pass calculate "precedence"
fail calculate "division by zero" at calc.azr:41:9
test result: 1 passed, 1 failed, 2 executed
```

- In a program of several modules (§8.1) the report names each case's file [proposal]: a failed case keeps ` at <file>:<line>:<column>` of its `expect`, in its own module file, and every other line ends with ` in <file>`. A module's file is spelled as it was read, the root's directory as the command wrote it followed by the file name. A program of one module prints exactly the lines above. Example, `azri test shop/main.azr` where `shop/gauge.azr` holds the cases:

```text
pass double "right" in shop/gauge.azr
fail double "wrong" at shop/gauge.azr:13:9
test result: 1 passed, 1 failed, 2 executed
```

### 8.4 Reference program: `examples/calculator.azr`

A tokenizer plus a recursive-descent evaluator for integer expressions. It uses `struct`; `enum` with payloads; `match`; `Result` with explicit `map_error` conversion; `List`; typed `let`s; `effects: io.stdout`; `Ref` and `Mut` parameters with reborrows; a `requires` contract; `move`; and a read-only `for`.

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

`examples/bookshop/main.azr` is the reference program of several modules (§8.1): the root `Main` uses `Catalog`, `Pricing` and `Stock`, and `Catalog` uses `Pricing`. Across modules it calls `pub` functions, builds and matches `pub` structs and enums (`Catalog.Book`, `Pricing.Tier.Member`, `Stock.Outcome.Sold`) and lends a `Dictionary<Int64, Int64>` to another module's functions; each module has a test block. `azri check examples/bookshop/main.azr` prints nothing and exits 0. `azri run examples/bookshop/main.azr` exits 0 with empty stderr and prints exactly:

```text
novel 1080 sold
poetry 800 sold
poetry 720 out of stock
no book 7
copies of book 1 left: 1
```

`azri test examples/bookshop/main.azr` exits 0 and prints, the dependencies first:

```text
pass price_for "regular pays the list price" in examples/bookshop/pricing.azr
pass price_for "a member saves ten percent" in examples/bookshop/pricing.azr
pass book_by_id "an unknown id finds nothing" in examples/bookshop/catalog.azr
pass sale_price "a member pays less" in examples/bookshop/catalog.azr
pass sell "the last copy sells once" in examples/bookshop/stock.azr
pass on_hand "an unknown id has none" in examples/bookshop/stock.azr
pass outcome_text "names a sale" in examples/bookshop/main.azr
test result: 7 passed, 0 failed, 7 executed
```

### 8.5 `azri skeleton`: the template store

```text
azri skeleton [--json] <file.azr> <fn> [--template <name>]
azri skeleton --list
azri skeleton --show <name>
```

A function whose body is `hole` gets a tested structure, and the AI writes only the logic of the parts [proposal; owner rules of manifesto §11: the template fixes the structure, selection and insertion are deterministic, the catalog stays out of the model's context].

- **The store.** The templates are the files `templates/*.azr` of the source tree, one template per file, named like the file without `.azr`. The build embeds them in `azri` (adding a file and rebuilding adds a template; `azri` reads no template file at run time). A template is an ordinary AZRI module that `azri check` passes with holes only: its first `fn` is the anchor (signature = the template's shape, body = the structure); every other `fn` is a part named `<anchor>_<suffix>` whose body is exactly `hole`, the logic the AI writes; at most one `struct Item` is the placeholder for one user struct or enum and is never inserted.
- **Matching.** `<fn>` must be a `fn` of the file whose body is exactly `hole` (no other statement, no comment), and the file must check with no errors. A template matches when the parameter types of `<fn>` in order and its return type equal the anchor's, with `Item` standing for one user-declared struct or enum throughout, and `<fn>` declares every effect the anchor declares (it may declare more). Parameter names do not matter. Exactly one match is inserted. None, or several, is a refusal that lists candidates, one `name: shape` line each (all templates when none matches, the matching ones when several do): the command never chooses silently. `--template <name>` names one template, which must still match, else the refusal says why (`its parameter types or return type differ from <shape>`, or `the function does not declare <effects>`).
- **Insertion.** The `hole` body of `<fn>` becomes the anchor body with the anchor's parameter names renamed to `<fn>`'s, `Item` to the bound type, and each part name `<anchor>_<suffix>` to `<fn>_<suffix>`. Each part is inserted right after `<fn>` (template order) with `<fn>`'s effects, the template's parameter and return types and the body `hole`. The file is then formatted and written through the same path as `azri fmt`. The structure is copied as ordinary visible code, not called: the MVP has no user generics or function values (reference §9). Filling a part means declaring exactly the effects its body uses, so the part's `effects:` line is edited with its body (AZ-E0502 names the extras, with a fix).
- **Refusals** change nothing: FILE with an error (its diagnostics are printed first), `<fn>` missing or its body not exactly `hole` (so a second run on the same `<fn>` refuses), no template or several matching, `--template` naming a template that does not match, a part name `<fn>_<suffix>` already declared, a parameter of `<fn>` named like a local of the anchor body (`let` names, `for` variables, `match` binders), and a result that would not parse or check with no error.
- **Output.** Success prints to stdout `inserted template <name>: <part>, <part>` (`{"inserted":true,"template":"<name>","parts":["<part>"]}` under `--json`). A refusal prints to stderr, after any diagnostics, `azri: skeleton refused: <cause>` and one indented candidate line each (`{"refused":"<cause>","candidates":["<name>: <shape>"]}` under `--json`, diagnostics as in §7.3).
- **Exit codes.** 0 inserted (or `--list`, `--show` printed); 1 refused, the file untouched; 2 usage error, with the reason line and the usage text of the three forms above on stderr: a missing, unknown or extra argument, a file that is missing, unreadable or without `.azr`, or a template name that is not in the catalog (`--template` and `--show`: an unknown name is a wrong argument, not a refusal; a known name that does not match is a refusal, exit 1). The main usage text of §8.1 lists the file commands only, as for `mcp`.
- **`--list`** prints one line per template in name order: `<name>: (<parameter types>) -> <return type>; effects: <effects>` (`none` when empty), `Item` shown as written. **`--show <name>`** prints that template's source byte for byte, so a human can always open a template.
- **Template hint.** The matching above also gives the `templates` part of the AZ-H0001 task (§8.3): for a hole that is the whole body of a `fn`, `azri check` and the `check` tool of `azri mcp` name every template that matches that function, each one `azri skeleton FILE FN --template NAME` would accept (without `--template` only when exactly one matches), so a template is learned of only where one fits. It is the same library matcher, not a second implementation.
- **Over MCP.** The `skeleton` tool of `azri mcp` (`Docs/reference/azri-mcp.md` §3) calls the same library entry point with the embedded catalog and writes the file the way `edit` does, so the bytes equal what the command writes for the same input. Its refusals carry the reason text above and the candidate lines, and change nothing.

Catalog v1, from the measured shapes of `Docs/specs/2026-12-08-azri-e2-design.md` §2:

| name | shape | structure | part |
|---|---|---|---|
| `parse_lines` | `(Ref<String>) -> Result<List<Item>, String>`, `effects: none` | split on LF; number the lines from 1; skip a line that trims to empty (CRLF included); `try` the part on the trimmed line, which adds the record to the list; return `Ok` of the records in order | `<fn>_record(records: Mut<List<Item>>, line: Ref<String>, number: Int64) -> Result<Unit, String>` |
| `read_file` | `(String) -> ExitCode`, `effects: io.stderr, io.fs` | read the file; on an error print `<path>: <error name>` to stderr and return `ExitCode.Failure`; else return the part's result for the text | `<fn>_text(text: Ref<String>) -> ExitCode` |
| `report` | `(Ref<List<Item>>) -> ExitCode`, `effects: io.stdout` | print the part's line for each item in order; return `ExitCode.Success` | `<fn>_line(item: Ref<Item>) -> String` |

The catalog grows by measurement: a template is added when its structure recurs in accepted code, and removed when unused or a source of errors.

### 8.6 The module graph cache

The command line's `check`, `run` and `test` reuse the work of an earlier run of an unchanged program (modules, `Docs/specs/2026-12-08-azri-modules-m1.md` D12) [proposal]. This section is the one statement of the contract; `azri mcp` keeps its own in-memory results (`Docs/reference/azri-mcp.md`) and `azri fmt`, `azri fix` and `azri skeleton` use no cache. The cache changes how fast a run starts, never what it does: the diagnostics, the program's output and the exit code are the same with a cache, without one, or with a damaged one.

- **Location.** `.azri/cache/` in the root's directory (the directory part of the path as written; the current directory when it has none). `azri` creates it, and a `.azri/.gitignore` holding `*`, on a first clean run. Two files: `graph`, a text file, and `image`, a binary one.
- **`graph`.** The identity of the build that wrote it, the root's file name, the hash of `image`, whether the program has `entry main`, the dependency order, and one line per module: its name, its file name, the hash of its text, the hash of its `pub` interface (`pub_interface_text` of `src/azri/module_interface.hpp`, the text the MCP workspace keys on), its key, and its `use` list as module numbers. A hash is FNV-1a 64 as 16 hex digits (`src/azri/hash.hpp`); the last line is the hash of every line before it.
- **`image`.** The linked and lowered code of the whole program (§8.1): its declarations, functions, `entry main` and test cases. The source texts are not in it: a run reads every module file anyway to hash it, and the texts it reads fill the locations of panics and failed cases. Lowering links every module into one image, so the artifact is one file for the program, not one per module.
- **Keys.** The *build identity* is one id per build of `azri`, not per release: it hashes the toolchain, the build type, the version header and every source file of `src/azri`, so no other build reads a cache. The *key of a module* is the hash of its text and of the `pub` interface hashes of every module it reaches through `use`, directly or not (a `pub` signature may name a type of a module it uses, and a user of it may read that type's fields).
- **When it is written.** After a check of the whole program that reported no diagnostic of any severity (no error, no warning, no hole). `check` lowers such a program to write the image. A program with a diagnostic writes nothing and leaves the cache it found as it was, so fixing the edit that caused the diagnostic finds the earlier cache again.
- **Nothing changed.** The run reads the root and every module file, finds each hash and file name as the graph has it (the directory is listed and every module file must be present under exactly that letter case, as AZ-E0207 requires; for `run` the image must hold `entry main`), loads `image`, and starts. No module is lexed, parsed, resolved, checked or lowered. Only what depends on the run itself is recomputed: the receipt warning AZ-W0002 of the root file.
- **Something changed.** Every module is parsed and the later stages run as without a cache, except that a module whose text and key equal the graph's is only resolved and typed (its dependents and the lowering need its types) and gets no ownership, layout or hole stage and no diagnostic of its own: its verdict is the cached one. A module is therefore checked in full when its own text changed, and also when the `pub` interface of a module it reaches changed. An edit inside a private body checks only its module; an edit to a `pub` signature checks that module and every module that reaches it. The program is then lowered as a whole and the cache is written again. The parse is not saved on this path.
- **Fall back.** Each of these runs the full check, parsing and checking every module, and gives the output and exit code of a run without a cache: a missing, unreadable or empty `graph` or `image`; a file over 256 MiB or a graph of over 4096 modules; a `graph` whose last-line hash, header or module lines are not exactly as written, or whose numbers are not consistent; an `image` whose hash is not the graph's, that does not decode, that fails the structural check of the IR, or that disagrees with the graph (its source file count or its entry); a cache of another build; a cache written for another root file of the directory; a directory that cannot be created or written (nothing is reported, the run goes on without a cache). A damaged cache is replaced by the full run's.
- **Concurrent runs.** Each file is written beside its name and renamed into place, `image` first, so a run reads a whole old file or a whole new one; a `graph` and an `image` of two different writes disagree by hash and are ignored.
- **Counters.** The library entry point (`src/azri/graph_cache.hpp`) fills `CacheStats`: modules parsed, checked in full, only resolved and typed, and lowered, and whether the image was loaded. The tests (`tests/graph_cache_test.cpp`) read them; the command line does not print them.
- **Benchmark.** `azri_startup_bench` (`bench/startup/`) generates a program of 10 modules and about 5,000 lines whose `entry main` returns at once, in AZRI and in Python, and prints the median of N runs (`--runs N`) of `azri run` cold (no cache), `azri run` warm, `azri run (partial, one private body edited)`, and `python main.py` warm (with its `__pycache__`), each from the command to its exit. Ahead of each partial run one private function body of one module is flipped between two texts of the same behaviour, so the run re-checks that module and lowers the program again. The benchmark gives a number only for runs that prove what they measure: every azri run must exit 0 and write nothing to stderr; after every warm run the files under `.azri/cache` must be as before (bytes and time of writing), after every partial run they must have changed; otherwise it fails with the reason and prints no table. `ctest` registers one run with N = 1 that only checks the four rows are printed.
