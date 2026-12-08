# `azri mcp` Reference

Status: normative contract of the MCP server, implemented in P2a (RM-2026-00003), dated 2026-12-07. It replaces `Docs/plans/2026-12-07-azri-p2a.md` as the contract; a card that changes this behavior updates this file in the same card. Language rules are in `Docs/reference/azri-mvp.md` (called "the reference"); the diagnostics catalogs (§7.4, §7.5) and the CLI (§8) are in `Docs/reference/azri-toolchain.md`.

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
| `read` | **`file`**, `symbol`, `lines` (`"A-B"`) | without `symbol` and `lines`: the outline (§4); `symbol`: its outline line and its text; `lines`: the header `<file> <hash16> A-B` and those lines |
| `edit` | **`file`**, **`op`** (`create`, `replace`, `insert_after`, `delete`), `symbol`, `hash`, `text` | §5 |
| `transaction` | **`op`** (`begin`, `commit`, `rollback`), `author`, `task` | `begun`, `committed r<N>`, `rolled back`, or a refusal (§6) |
| `check` | `file` | one file: its diagnostics, or `ok`; no file: every `.azr` file under the root outside dot-directories with its diagnostics, then `<n> files, <e> errors, <w> warnings` |
| `test` | **`file`** | `exit <code>`, the stdout of `azri test`, then `--- stderr` and the stderr when it is not empty; each stream keeps at most 16,384 bytes, then `... <n> more bytes not shown` (§8) |
| `run` | **`file`**, `args` | as `test`, for `azri run` with `args` as the program arguments, with the same 16,384-byte bound per stream (§8) |
| `explain` | **`file`**, **`symbol`** | §7 |
| `skeleton` | **`file`**, **`function`**, `template` | the bullet `skeleton` below |

- Workspace paths [proposal]: `file` is relative to the root, uses `/`, ends in `.azr`, and has no empty, `.` or `..` segment, no segment ending in `.` or a space, no leading `/`, no `\`, no `:` and no control byte. Anything else is `refused: invalid path: <file>`, and nothing outside the root is read or written. A file the tool needs that does not exist is `refused: no such file: <file>`; a file over 8,388,608 bytes is refused, and so is `check` without a file over more than 10,000 `.azr` files.
- Out-of-band changes: before a tool touches a file it compares the hash of the bytes on disk with its cache and reloads the file on a difference; the reply then starts with `reloaded <file>`. A stale edit hash therefore fails naturally.
- Diagnostics inside a reply are the reference's §7.1 text rendering with the workspace-relative path. A diagnostic with a fix shows its `  fix: <title>` line and then one `    edit <line>:<col>-<line>:<col>: "<replacement>"` line per edit, so a client can apply the fix without guessing (a replacement over 200 bytes shows as `<N bytes>`; `Docs/reference/azri-toolchain.md` §8.3).
- Holes [proposal]: `check` shows each typed hole as its line `hole[AZ-H0001]: <file>:<span>: expected <Type>; in scope: ...; effects: ...` (reference §5.2, `Docs/reference/azri-toolchain.md` §8.3), which is no error, so an `edit` of a file with holes commits; `run` and `test` refuse such a file with `exit 3` and one `error[AZ-E0111]` line per hole in the stderr part, and nothing is executed. A hole that is the whole body of a `fn` whose shape matches templates ends with `; templates: <name>, <name>` (catalog order), exactly as `azri check` prints it (toolchain §8.3); no other hole line changes.
- `skeleton` [proposal, design 2026-12-08 decision 4]: `azri skeleton FILE FN [--template NAME]` (toolchain §8.5) for `file`, `function` and the optional `template`, through the same library entry point and the embedded catalog as the command, never a second implementation. Success stores the file through the path `edit` uses (committed with a receipt, else staged inside a transaction), and its bytes equal what the command writes. The reply is `committed r<N>` or `staged`; `inserted template <name>: <part>, <part>`; the outline line of every new or changed item; `file <path> <hash16>`; then one `hole[AZ-H0001]` line for each hole of the new parts, with the expected type, the names in scope and the effects, as `check` prints it. A refusal is `refused: <reason>` with `isError` true and changes nothing (the file stays byte-identical, nothing is staged): the reason is the command's (`no template matches '<fn>'`, `several templates match '<fn>'; name one with --template`, `template '<t>' does not match '<fn>': ...`, `unknown template '<t>' (...)`, ``the body of '<fn>' is not exactly `hole` ``, `no fn named '<fn>' in the file`, `the file has errors`, ...), then the diagnostics behind it, then one indented `<name>: <shape>` line per candidate template when there are candidates.
- `read` with both `symbol` and `lines` is `refused: give symbol or lines, not both`; a range outside the file is `refused: invalid lines: <range>`.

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
- Outside a transaction the edit commits (§6) only when the file has no error (warnings allowed), otherwise it is `refused: has errors` with the diagnostics and nothing is written. The author of such an auto-committed edit is the client's `clientInfo.name` from `initialize`, else `unknown`. Inside a transaction the edit is staged.
- Reply: first line `committed r<N>` or `staged` (or the refusal); then the outline line of every item that is new or whose text changed; then `file <path> <hash16>`; then the diagnostics, if any.

## 6. Transactions and receipts

- One transaction is open at a time. `begin` takes an optional `author` (default: the author of §5) and `task`; it is `refused: transaction open` when one is open. `commit` and `rollback` without one are `refused: no transaction`; `commit` with nothing staged is `refused: nothing staged`.
- During a transaction `read`, `check` and `explain` see the staged text; `run` and `test` are `refused: commit or roll back first`.
- `commit`, and every auto-committed edit, refuses when a staged file has an error (`refused: errors in <files>` plus diagnostics) or changed on disk since it was staged (`refused: changed on disk: <files>`); the transaction stays open and every file and `receipts.jsonl` stay byte-identical. Otherwise it writes every staged file to `<file>.azri-tmp` first and only then renames each over its file, so a write failure leaves every file unchanged (`refused: write failed: <file>`); when a rename fails, the files already renamed get their earlier bytes back (`refused: rename failed: <file>`). The receipt is appended only after the last rename.
- Receipts: `<root>/.azri/receipts.jsonl`, one JSON object per line: `{"id":"r<N>","time":"<UTC ISO 8601, seconds, Z>","author":...,"task":...|null,"files":[{"path":...,"before":<hash16>|null,"after":<hash16>,"added":[addresses],"changed":[...],"removed":[...]}],"diff":"<unified diff>"}`. `N` is the number of lines before the append plus 1. The diff has `--- a/<path>`, `+++ b/<path>` and one hunk `@@ -l,n +l,n @@` per file with 3 lines of context, computed on the lines after trimming the common prefix and suffix. When the files are written but the receipt cannot be, the reply is `committed; receipt not written: <reason>`.
- AZ-W0002 [proposal, spec §12.2]: when the nearest ancestor directory of a file holding `.azri/receipts.jsonl` has a receipt listing the file, and the last such receipt's `after` differs from the file's hash, `check`, `run` and `test` (here and on the command line) report the warning `file changed outside the edit API since receipt r<N>` with an empty span at 0. It never changes an exit code.

## 7. Explain

`explain` needs a file without errors (else `refused: explain needs a file without errors` plus diagnostics). The reply is the item's outline line, then only the non-empty lines of `signature: <fn header text>`, `effects: <declared set>`, `requires: <clause text>` (one line each), `ensures: <clause text>` (one line each), `calls: <addresses of user items called>`, `called by: <addresses of fn, entry and test items calling it>`, `used by: <addresses of items naming this type>`, `owns: <name: Type>` (parameters and locals of a non-copy type held by value) and `borrows: <name: Type>` (`Ref` and `Mut` parameters and locals). Lists are comma-separated in source order. A test block and the module line give the outline line only.

## 8. Run and test

- `run` and `test` execute the file on disk exactly like `azri run <file> [args...]` and `azri test <file>` (reference §8): the full check first, then the VM; the same stdout, stderr and exit code, with the workspace-relative path in every report.
- Run limits [proposal]: through `azri mcp` the VM executes at most 100,000,000 instructions per `run`, and per test case under `test`; the next one panics with AZ-P0010 `step limit exceeded`, exit code 4 like every panic (reference §7.5). The command line has no limit.
- Output bound [proposal]: through `azri mcp` each of stdout and stderr keeps at most 16,384 bytes. Bytes beyond that are counted but not stored; the program keeps running and its exit code is unchanged. The kept prefix is cut back to a UTF-8 sequence boundary, so it never ends inside a multi-byte sequence. A stream that overflowed is followed by the line `... <n> more bytes not shown`, where `n` counts every byte of that stream not shown (a cut partial sequence included); when the kept prefix does not end in LF, an LF (not counted in `n`) precedes that line. The command line is not bounded.
- Reply: `exit <code>`, then the stdout, then `--- stderr` and the stderr when it is not empty, each bounded as above. A panic report and the diagnostics (AZ-W0002 included) are on stderr:

```text
exit 4
--- stderr
panic[AZ-P0010]: spin.azr:<line>:<column>-<line>:<column>: step limit exceeded
  at main spin.azr:<line>:<column>
```
