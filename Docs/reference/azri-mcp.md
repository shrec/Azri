# `azri mcp` Reference

Status: normative contract of the MCP server, implemented in P2a (RM-2026-00003), dated 2026-12-07; M1-4 (2026-12-09) adds modules: the interface view, the edit gate across files, `explain` across files and the incremental check (§9, `Docs/specs/2026-12-08-azri-modules-m1.md` D6, D8, D9, D10). It replaces `Docs/plans/2026-12-07-azri-p2a.md` as the contract; a card that changes this behavior updates this file in the same card. Language rules are in `Docs/reference/azri-mvp.md` (called "the reference"); the diagnostics catalogs (§7.4, §7.5) and the CLI (§8) are in `Docs/reference/azri-toolchain.md`.

Tags as in the reference: `[spec]` is taken from `Docs/specs/2026-12-07-azri-v0.2-design.md` §6.2, §6.3, §12.2; `[proposal]` is a choice made here as the stricter option.

## 1. The server

```text
azri mcp [<dir>]
```

- One process serves one workspace: the directory `<dir>`, by default the current directory [spec §6.2]. An MCP host changes AZRI programs only through its eight tools [spec].
- Transport [MCP stdio]: JSON-RPC 2.0 on stdin and stdout, one JSON message per line. A trailing CR is stripped and empty lines are ignored. Every reply is one line ending in LF, flushed at once. On Windows stdin and stdout are put in binary mode for `mcp` only, so no reply line contains a CR. stdout carries only protocol messages; a tool's diagnostics and its program's output travel inside the tool result.
- The server reads stdin until EOF and then exits 0, after replying to every complete line (also a last line without LF). It exits 1 when stdout fails. A second argument, a `<dir>` that is not a directory, or (Windows) streams that cannot be put in binary mode are a usage error: a reason line and `usage: azri mcp [<dir>]` on stderr, exit 2, before anything is served.

## 2. JSON-RPC

- A line that is not JSON answers `-32700` (`parse error: <detail>`) with `id: null`. A batch (array) answers `-32600` `invalid request: batches are not supported`, any other non-object `invalid request: message must be an object`, both with `id: null`. A missing or wrong `"jsonrpc":"2.0"` answers `-32600` `invalid request: jsonrpc must be 2.0`; a non-string `method` `invalid request: method must be a string`.
- A message without `id` is a notification and never gets a reply.
- `initialize` answers `{"protocolVersion":P,"capabilities":{"tools":{}},"serverInfo":{"name":"azri","version":V}}`. `P` is the client's `protocolVersion` when it is one of `2025-11-25`, `2025-06-18`, `2025-03-26`, `2024-11-05`, else `2025-11-25`; `V` is the exact string `azri --version` prints after `azri `: `<project version>+<commit12>[.dirty]` or `<project version>+unknown` (e.g. `0.0.0+0123456789ab`), so a client can tell which build it talks to. The client's `clientInfo.name`, when not empty, becomes the author of auto-committed edits (§5).
- `ping` answers `{}`. `tools/list` answers `{"tools":[...]}` with the eight tools of §3 in that order, each with `name`, `description` and `inputSchema`.
- `tools/call` takes `{"name":<tool>,"arguments":{...}}`. A missing params object, a non-string `name`, an unknown tool or non-object `arguments` answer `-32602` (`invalid params: object expected`, `invalid params: name must be a string`, `unknown tool: <name>`, `invalid params: arguments must be an object`). Any other method answers `-32601` `method not found: <method>`.
- A tool result is `{"content":[{"type":"text","text":T}],"isError":E}`. `T` is plain compact text whose lines end in LF, never JSON-wrapped source [spec §6.2]. `E` is true for every refusal (a text starting `refused: `, after any `reloaded` lines), for invalid arguments and for a tool failure (`tool failed: <reason>`); a program that runs and fails or panics is a normal result.
- Arguments are checked against the tool's input schema before the tool runs; a violation is the error result `invalid arguments: <reason>` with one of: `missing required argument <key>`, `argument <key> must be a string`, `argument <key> must be an array of strings`, `argument <key> must be one of <a>, <b>, ...`, `unknown argument <key>`.

## 3. Tools

Every input schema is `"type":"object"` with `"additionalProperties":false`; every argument is a string except `args`, an array of strings. Required arguments are in bold; `check` has none.

| Tool | Arguments | Reply |
|---|---|---|
| `read` | **`file`**, `symbol`, `lines` (`"A-B"`), `view` (`pub`) | without `symbol`, `lines` and `view`: the outline (§4); `symbol`: its outline line and its text; `lines`: the header `<file> <hash16> A-B` and those lines; `view`: the interface view (§9.3) |
| `edit` | **`file`**, **`op`** (`create`, `replace`, `insert_after`, `delete`), `symbol`, `hash`, `text` | §5 |
| `transaction` | **`op`** (`begin`, `commit`, `rollback`), `author`, `task` | `begun`, `committed r<N>`, `rolled back`, or a refusal (§6) |
| `check` | `file` | one file: its diagnostics, or `ok`; a file with `use` lines is a root, and the reply holds the diagnostics of every module of its program (§9.1); no file: every `.azr` file under the root outside dot-directories with its diagnostics, then `<n> files, <e> errors, <w> warnings` |
| `test` | **`file`** | `exit <code>`, the stdout of `azri test`, then `--- stderr` and the stderr when it is not empty; each stream keeps at most 16,384 bytes, then `... <n> more bytes not shown` (§8) |
| `run` | **`file`**, `args`, `stdin` | as `test`, for `azri run` with `args` as the program arguments and `stdin` as the program's whole standard input (absent: empty), with the same 16,384-byte bound per stream (§8) |
| `explain` | **`file`**, **`symbol`** | §7, §9.4 |
| `skeleton` | **`file`**, **`function`**, `template` | the bullet `skeleton` below |

- Workspace paths [proposal]: `file` is relative to the root, uses `/`, ends in `.azr`, and has no empty, `.` or `..` segment, no segment ending in `.` or a space, no leading `/`, no `\`, no `:` and no control byte. Anything else is `refused: invalid path: <file>`, and nothing outside the root is read or written. A file the tool needs that does not exist is `refused: no such file: <file>`; a file over 8,388,608 bytes is refused, and so is `check` without a file over more than 10,000 `.azr` files.
- Out-of-band changes: before a tool touches a file it compares the hash of the bytes on disk with its cache and reloads the file on a difference; the reply then starts with `reloaded <file>`. A stale edit hash therefore fails naturally.
- Diagnostics inside a reply are the reference's §7.1 text rendering with the workspace-relative path. A diagnostic with a fix shows its `  fix: <title>` line and then one `    edit <line>:<col>-<line>:<col>: "<replacement>"` line per edit, so a client can apply the fix without guessing (a replacement over 200 bytes shows as `<N bytes>`; `Docs/reference/azri-toolchain.md` §8.3).
- Holes [proposal]: `check` shows each typed hole as its line `hole[AZ-H0001]: <file>:<span>: expected <Type>; in scope: ...; effects: ...` (reference §5.2, `Docs/reference/azri-toolchain.md` §8.3), which is no error, so an `edit` of a file with holes commits; `run` and `test` refuse such a file with `exit 3` and one `error[AZ-E0111]` line per hole in the stderr part, and nothing is executed. A hole that is the whole body of a `fn` whose shape matches templates ends with `; templates: <name>, <name>` (catalog order), exactly as `azri check` prints it (toolchain §8.3); no other hole line changes.
- `skeleton` [proposal, design 2026-12-08 decision 4]: `azri skeleton FILE FN [--template NAME]` (toolchain §8.5) for `file`, `function` and the optional `template`, through the same library entry point and the embedded catalog as the command, never a second implementation. Success stores the file through the path `edit` uses (committed with a receipt, else staged inside a transaction), and its bytes equal what the command writes. The reply is `committed r<N>` or `staged`; `inserted template <name>: <part>, <part>`; the outline line of every new or changed item; `file <path> <hash16>`; then one `hole[AZ-H0001]` line for each hole of the new parts, with the expected type, the names in scope and the effects, as `check` prints it. A refusal is `refused: <reason>` with `isError` true and changes nothing (the file stays byte-identical, nothing is staged): the reason is the command's (`no template matches '<fn>'`, `several templates match '<fn>'; name one with --template`, `template '<t>' does not match '<fn>': ...`, `unknown template '<t>' (...)`, ``the body of '<fn>' is not exactly `hole` ``, `no fn named '<fn>' in the file`, `the file has errors`, ...), then the diagnostics behind it, then one indented `<name>: <shape>` line per candidate template when there are candidates.
- `read` with both `symbol` and `lines` is `refused: give symbol or lines, not both`; `view` with `symbol` or `lines` is `refused: give view without symbol and lines`; a range outside the file is `refused: invalid lines: <range>`.

## 4. Items, addresses and outlines

- Hashes are `hash16`: FNV-1a 64 of the exact bytes as 16 lowercase hex digits [proposal: stale-edit detection, not security].
- Every top-level item of a parsed file has the address `<kind> <name>`: `module Calculator`, `fn evaluate`, `entry main`, `struct Token`, `enum TokenKind`, `type Meters`, `test evaluate` (a test block's name is its target). When an address repeats, the second and later occurrences in source order get `#2`, `#3`, ... (`test evaluate#2`).
- An item's text is exactly the bytes of the item (the module line for `module`); its lines are the 1-based lines of its first and last byte.
- Outline header: `<file> <hash16 of the file> <line count> lines`. Outline line: `<address> <first>-<last> <hash16 of the item text>`, one per item in source order, the module line first. A file that does not parse has the header and then its diagnostics.

## 5. Edits

- `create`: `text` is the whole file; refused with `file exists` when the file exists on disk or is staged.
- `replace`, `insert_after`, `delete`: `symbol` is an address and `hash` its current hash, both required (`symbol required`, `hash required`). An unknown address is `unknown symbol <s>`, plus `; did you mean <a>` when exactly one address is within edit distance 2. A different hash is `stale: <address> changed`, followed by the item's current outline line and text. A file that does not parse cannot be edited by item (`<file> does not parse` plus diagnostics).
- `replace` puts `text` (one or more items) in place of the item; `insert_after` puts it after the item, separated by one blank line; `delete` removes the item.
- The edited file must lex and parse, otherwise the edit is `refused: does not parse` with the diagnostics and nothing changes, also inside a transaction. A file that parses is stored in its canonical layout (`azri fmt`), so layout (AZ-E0007) never fails an edit.
- Outside a transaction the edit commits (§6) only when the file has no error (warnings allowed), otherwise it is `refused: has errors` with the diagnostics and nothing is written; when only a file that reaches the edited file through `use` has an error, it is `refused: breaks <files>` (§9.2). The author of such an auto-committed edit is the client's `clientInfo.name` from `initialize`, else `unknown`. Inside a transaction the edit is staged.
- The diagnostics of a reply are those of the edited file; for a file with `use` lines, as checked in its program (§9.1).
- Reply: first line `committed r<N>` or `staged` (or the refusal); then the outline line of every item that is new or whose text changed; then `file <path> <hash16>`; then the diagnostics, if any.

## 6. Transactions and receipts

- One transaction is open at a time. `begin` takes an optional `author` (default: the author of §5) and `task`; it is `refused: transaction open` when one is open. `commit` and `rollback` without one are `refused: no transaction`; `commit` with nothing staged is `refused: nothing staged`.
- During a transaction `read`, `check` and `explain` see the staged text; `run` and `test` are `refused: commit or roll back first`.
- `commit`, and every auto-committed edit, refuses when a staged file has an error (`refused: errors in <files>` plus diagnostics; for an auto-committed edit `refused: has errors`, §5), when a file that reaches a staged file through `use` has an error (`refused: breaks <files>`, §9.2), or when a staged file changed on disk since it was staged (`refused: changed on disk: <files>`), checked in that order; the transaction stays open and every file and `receipts.jsonl` stay byte-identical. Otherwise it writes every staged file to `<file>.azri-tmp` first and only then renames each over its file, so a write failure leaves every file unchanged (`refused: write failed: <file>`); when a rename fails, the files already renamed get their earlier bytes back (`refused: rename failed: <file>`). The receipt is appended only after the last rename.
- Receipts: `<root>/.azri/receipts.jsonl`, one JSON object per line: `{"id":"r<N>","time":"<UTC ISO 8601, seconds, Z>","author":...,"task":...|null,"files":[{"path":...,"before":<hash16>|null,"after":<hash16>,"added":[addresses],"changed":[...],"removed":[...]}],"diff":"<unified diff>"}`. `N` is the number of lines before the append plus 1. The diff has `--- a/<path>`, `+++ b/<path>` and one hunk `@@ -l,n +l,n @@` per file with 3 lines of context, computed on the lines after trimming the common prefix and suffix. When the files are written but the receipt cannot be, the reply is `committed; receipt not written: <reason>`.
- AZ-W0002 [proposal, spec §12.2]: when the nearest ancestor directory of a file holding `.azri/receipts.jsonl` has a receipt listing the file, and the last such receipt's `after` differs from the file's hash, `check`, `run` and `test` (here and on the command line) report the warning `file changed outside the edit API since receipt r<N>` with an empty span at 0. It never changes an exit code.

## 7. Explain

`explain` needs a file without errors (else `refused: explain needs a file without errors` plus diagnostics; for a file with `use` lines, a program without errors, §9.1). The reply is the item's outline line, then only the non-empty lines of `signature: <fn header text>`, `effects: <declared set>`, `requires: <clause text>` (one line each), `ensures: <clause text>` (one line each), `calls: <addresses of user items called>`, `called by: <addresses of fn, entry and test items calling it>`, `used by: <addresses of items naming this type>`, `owns: <name: Type>` (parameters and locals of a non-copy type held by value) and `borrows: <name: Type>` (`Ref` and `Mut` parameters and locals). Lists are comma-separated in source order. A test block and the module line give the outline line only. A file that is a module of a program ends the reply of a `fn`, `entry`, `struct`, `enum` or `type` item with its `used:` lines, and `symbol` may name an item of a used module (§9.4).

## 8. Run and test

- `run` and `test` execute the file on disk exactly like `azri run <file> [args...]` and `azri test <file>` (reference §8): the full check first, then the VM; the same stdout, stderr and exit code, with the workspace-relative path in every report.
- Standard input: the server's own stdin carries the protocol, so a program never reads it. Under `run`, `read_stdin()` (reference §4.6) reads exactly the bytes of the `stdin` argument, and an empty input when it is absent; under `test` no case may call it (reference §5.3).
- Run limits [proposal]: through `azri mcp` the VM executes at most 100,000,000 instructions per `run`, and per test case under `test`; the next one panics with AZ-P0010 `step limit exceeded`, exit code 4 like every panic (reference §7.5). The command line has no limit.
- Output bound [proposal]: through `azri mcp` each of stdout and stderr keeps at most 16,384 bytes. Bytes beyond that are counted but not stored; the program keeps running and its exit code is unchanged. The kept prefix is cut back to a UTF-8 sequence boundary, so it never ends inside a multi-byte sequence. A stream that overflowed is followed by the line `... <n> more bytes not shown`, where `n` counts every byte of that stream not shown (a cut partial sequence included); when the kept prefix does not end in LF, an LF (not counted in `n`) precedes that line. The command line is not bounded.
- Reply: `exit <code>`, then the stdout, then `--- stderr` and the stderr when it is not empty, each bounded as above. A panic report and the diagnostics (AZ-W0002 included) are on stderr:

```text
exit 4
--- stderr
panic[AZ-P0010]: spin.azr:<line>:<column>-<line>:<column>: step limit exceeded
  at main spin.azr:<line>:<column>
```

- `run` and `test` take the root file of a program (§9.1); how a program of several modules runs is the command line's (`Docs/specs/2026-12-08-azri-modules-m1.md` §5, M1-3).

## 9. Modules

M1-4 (`Docs/specs/2026-12-08-azri-modules-m1.md` D6, D8, D9, D10, "Incremental checking"). A file with `use` lines is a root: its program is the file plus every file of its directory it reaches through `use` (D1, D5). The program is loaded from the workspace view, so staged text and the text of a pending edit are what is checked, and every path stays workspace-relative. A workspace without `use` lines behaves exactly as before M1: each file is checked on its own.

### 9.1 Checking a program

- `check` with a file that has `use` lines replies the diagnostics of every module of its program, module by module, dependencies first and the root last, each with its own file path; AZ-W0002 is added for the root file only; `ok` when there is none.
- `check` without a file checks every file that has `use` lines as the root of its program and lists each diagnostic once, under the file of its module.

### 9.2 The edit gate (D6, D10)

- An `edit` outside a transaction and a `commit` take the edited (staged) files and every file of their directories that reaches one through `use`: the affected files. Each affected file that no affected file uses is checked as the root of its program, with the edited text in place of the disk and staged text. A file another affected file uses is checked as a module of that program; its errors there include those it has as a root (AZ-E0211 and AZ-E0212 are errors of a used module only). An affected file that no such program reaches (a `use` cycle) is checked as a root too.
- An error in an edited file, or in a module of a checked program that reaches no edited file (an error the edit did not cause), refuses as §5 and §6 say (`has errors`, `errors in <files>`). Otherwise an error in any other affected file refuses with `refused: breaks <files>` (sorted, comma-separated), then each such file's diagnostics. Each file is followed by D10 lines, per error line in line order. The diagnostic gives the use site's `file:line`; these lines give the definition's:
  - a line that names items of a used edited module gets one line per item: `  at <file>:<line>: <M>.<x> is defined at <definition file>:<line>`, or `  at <file>:<line>: <M>.<x> is not declared in <definition file>` when the edit removed the item;
  - any other error line (a transitive break, or an error away from the `M.x` token) gets one line per edited file the file reaches, by path: `  at <file>:<line>: reaches <edited file> through <file> -> ... -> <edited file>` (a shortest `use` chain), then, when the edit changed `pub` items of it, `; ` and those items comma-separated in source order: `<M>.<x> is defined at <edited file>:<line>` for one that is new or whose §9.3 lines changed, then `<M>.<x> is no longer pub in <edited file>` for one removed or made private.
- The directories of the edited files are listed only when the edit can affect another file: an edited file declares a `pub` item, declared one before the edit, or has `use` lines, or a cached or staged file of such a directory has `use` lines. Otherwise nothing is listed and only the edited files are checked, as before M1. A listed directory is read up to 4096 entries; one that cannot be listed to its end refuses with `refused: cannot list <dir> to its end (more than 4096 entries, or an error)`. A listed `.azr` file that cannot be read refuses with `refused: cannot read <file>`, one larger than 8,388,608 bytes with `refused: <file> is larger than 8388608 bytes`: a file that cannot be checked may use an edited one, so the gate fails closed. A directory not on disk yet (its first file is created or staged) has only its staged and edited files. Reading the `use` lines of the other files of a directory never reloads their cache entries, so it adds no `reloaded` line.

### 9.3 The interface view (D8)

`read` with `view: "pub"` replies the outline header (§4), the module line's outline line, then for each `pub` item in source order its outline line followed by:

- `fn`: `signature: <header text from fn to the end of the return type>`, `effects: <the declared effects, joined by ", ">`, then one `requires: <clause text>` and one `ensures: <clause text>` line per clause;
- `struct`: one `field: <name>: <Type>` line per field;
- `enum`: one `variant: <Name>` or `variant: <Name>(<Type>)` line per variant;
- `type`: `semantic: <base type>`.

It holds no body text and no `calls`, `called by`, `owns` or `borrows` line. A file that does not parse gives the header and its diagnostics. For `tests/modules/three/ledger.azr`:

```text
ledger.azr <hash16> 23 lines
module Ledger 1-1 <hash16>
type Amount 3-3 <hash16>
semantic: Int64
enum Kind 5-5 <hash16>
variant: Income
variant: Expense
struct Entry 7-7 <hash16>
field: kind: Kind
field: amount: Amount
fn make_entry 9-13 <hash16>
signature: fn make_entry(kind: Kind, amount: Amount) -> Entry
effects: none
fn signed 15-23 <hash16>
signature: fn signed(item: Entry) -> Int64
effects: none
```

### 9.4 Explain across files (D9)

- A file is a module of a program when it has `use` lines, declares a `pub` item, or a file of its directory uses it. The explain reply (§7) of its `fn`, `entry`, `struct`, `enum` or `type` item then ends with:
  - for a `pub` item, one `used: <file>:<line>` line per line of another file of the directory that names it as `M.x` (`M.Enum.Variant` names `Enum`), sorted by file and then line; a line that names it twice is listed once; a `pub` item no other file names has no `used:` line; uses inside its own file are its `called by` and `used by` lines; when the directory cannot be listed to its end or a `.azr` file of it cannot be read, a last line `used: unknown: <reason>` (worded as the edit gate's refusal) says a use site may be missing;
  - for a private item, `used: this file only`.
- `symbol` `<kind> M.x` in a file with `use M` explains the item `<kind> x` of M's file: the reply is the `reloaded` lines of that explain, if any (only `reloaded` lines precede a reply), then the line `file <path>`, then the rest of that file's explain reply. In a file without `use M` it is ``refused: unknown symbol <symbol>; <file> has no `use M` ``. A private item of M is not reachable as `M.x` (D3): it is refused with the AZ-E0208 message, ``refused: `M.x` is not `pub`: module `M` keeps `x` private; it is declared at <path>:<line>``, and no part of it is shown.

### 9.5 Incremental checking

- Each module's check result is kept in memory, at most one per file and role (the root of its program, or a module another one uses); a file that disappears drops its results. The key is FNV-1a 64 (`src/azri/hash.hpp`) of the module's text hash, its role, its name and, for every module it reaches, that module's path and the hash16 of its `pub` interface. The interface is the module name and, per `pub` item, its kind, its name and its lines of §9.3: no line number and no body, so an edit inside a body or of a private item leaves it unchanged.
- A program check reuses each module whose key matches a result kept from a program without errors; the stages after parsing (resolve, types, ownership, layout, holes) run on the others only. An edit inside a body therefore re-checks its own module only, and an edit of a `pub` signature also every module that reaches it. A kept module whose types refer to an earlier result of a module it reaches is checked again when a module after it in the program is checked, so no check mixes two parses of one file.
- `Workspace::module_checks()` counts the modules the stages after parsing started on, for tests and `azri_bench --modules 1`; a file without `use` lines checked on its own does not count. The edit-check measurement is in `Docs/measurements/2026-12-09-m1-4-edit-check.md`.
