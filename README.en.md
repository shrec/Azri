<img src="Docs/assets/azri-logo.svg" width="96" height="96" alt="The AZRI logo: the Georgian letter ა">

# Azri

ქართულად: [README.md](README.md)

The Georgian text is the original and the English text is its translation. A change to one file changes the other in the same commit.

Azri is a programming language (source files use the extension `.azr`) and its command-line tool `azri`, which is written in C++23.
The project is currently in phase P2a: `azri` runs the commands `check`, `run`, `test`, `fmt`, `mcp` and `--version` (see "Commands" and "MCP server" below).

## Documentation

- [Manifesto](Docs/AZRI_MANIFESTO.en.md)
- [Design specification v0.2](Docs/specs/2026-12-07-azri-v0.2-design.en.md)
- [Language reference (MVP)](Docs/reference/azri-mvp.md)
- [Diagnostic catalogs and the command-line contract](Docs/reference/azri-toolchain.md)
- [The contract of `azri mcp`](Docs/reference/azri-mcp.md)
- [P3 measurement: the method of the AI benchmark (`azri_ai_bench validate` and `test`)](Docs/measurements/2026-12-07-p3.md)

## Build and test

CMake 3.25 or newer and Ninja are required. All build output goes only to the folder `out/<preset>/`.

The only command for building and testing on every platform is:

```
cmake --workflow --preset gnu
```

This command runs configuration, build and tests (`ctest`) together.

The toolchain by platform:

- On Windows: llvm-mingw (clang and libc++, used through its `g++` driver). Its `bin` folder must be in `PATH`.
- On Linux: GCC 14 or newer.

Local CI: there is no hosted CI. On Windows, run the command above on the host. For Linux, run `tools/ci/linux.sh` (needs Docker; Ubuntu 24.04, GCC 14), which runs the same workflow in a throw-away container.

## Commands

```text
azri check [--json] <file.azr>
azri run   [--json] <file.azr> [program-args...]
azri test  [--json] <file.azr>
azri fmt   <file.azr>
azri mcp   [<dir>]
azri --version
```

- `check` runs the full static check and executes nothing. The stages run in order: lexing and syntax, names, types (effects, contracts), ownership and references, and last of all layout. A stage runs only when the earlier stages reported no error (a warning does not stop a stage).
- Layout is the last stage. If the bytes of the file differ from the output of `fmt`, `check` reports AZ-E0007 (one diagnostic for the whole file; the fix replaces the file with the output of `fmt`). It is checked only when all other stages are clean, so wrong layout does not hide real errors. `run` and `test` also stop on this error: nothing is executed and the exit code is 3. `fmt` fixes the layout.
- `run` first does the full check (and requires `entry main`). If there is no error, it executes the program. Every word after `<file.azr>` is passed to the program (`args()`), including `--json`.
- `test` first does the full check. Then it executes every `case` of every `test` block in source order.
- `fmt` reads and parses the file. Then it replaces the file in place with the canonical format, only when the bytes differ. On success it prints nothing. On a lexical or syntax error the file stays unchanged. `fmt` does not accept `--json`.
- `--json` prints diagnostics as one JSON object per line instead of text. It must be written before the file path. `run --json` and `test --json` also write the runtime panic report to stderr as one JSON object (one line), with the same panic diagnostic (`AZ-P....`, severity `panic`, without `fix`). The call stack is `notes` in the object, starting from the innermost frame: one note `at <function>` per frame, with exactly the same frames as in the text report. Without `--json` the report is text.
- The file path must end with `.azr`. A file larger than 4294967295 bytes counts as unreadable (exit code 2), because positions are 32-bit.

### Exit codes

| Code | Meaning |
|---|---|
| 0 | `check`: no error. `run`: `main` returned `ExitCode.Success`. `test`: no case failed and at least one was executed. `fmt`: finished. `--version` |
| 1 | `run`: `main` returned `ExitCode.Failure`. `test`: a case failed or no case was executed |
| 2 | Usage error: the command is missing or unknown, the arguments are wrong, the file does not exist or cannot be read, or the extension is not `.azr` |
| 3 | At least one error diagnostic; nothing was executed |
| 4 | Runtime panic |

### Streams

- Only the output of the program (`print`), the report of `test` and `--version` go to stdout.
- The diagnostics, the panic report, the usage errors (a line with the reason, then the usage text) and the output of `print_error` go to stderr.
- On success `check` and `fmt` print nothing.
- The report of `test` has one line per case in execution order, then a summary line:

```text
pass calculate "precedence"
fail calculate "division by zero" at calc.azr:41:9
test result: 1 passed, 1 failed, 2 executed
```

Example: `azri run examples/calculator.azr` and `azri test examples/calculator.azr`.

## MCP server: `azri mcp`

`azri mcp [<dir>]` serves an MCP host (for example, an AI agent) with the folder `<dir>` (by default the current folder). It speaks JSON-RPC 2.0 on stdin and stdout, one message per line, until stdin ends. Then the exit code is 0. Only protocol messages go to stdout.

- Seven tools: `read`, `edit`, `transaction`, `check`, `test`, `run`, `explain`. The host changes the program only through them.
- `edit` changes a file by items (`fn name`, `struct Name`, `test name`, ...) and requires the current hash of the item from `read`. An edit with a stale hash is rejected. Outside a transaction, an edit is written only when the file has no error.
- Every commit appends one receipt to the file `<dir>/.azri/receipts.jsonl`.
- `run` and `test` work like `azri run` and `azri test`, but stop with the panic AZ-P0010 after 100 000 000 VM instructions. They are rejected while a transaction is open.
- The full contract: [Docs/reference/azri-mcp.md](Docs/reference/azri-mcp.md).

An example of the host configuration (for example, the `.mcp.json` of a project):

```json
{
  "mcpServers": {
    "azri": {
      "command": "azri",
      "args": ["mcp", "/path/to/project"]
    }
  }
}
```
