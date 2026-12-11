# AZRI — Manifesto of the Programming Language v0.2

**Status:** v0.2 · living document · 2026-12-07
**Basis:** `Docs/specs/2026-12-07-azri-v0.2-design.md` (design v0.2); the previous version, v0.1, was a draft.
**Names:** CLI `azri`, source file extension `.azr` **[owner]**, annotation file `.azrn` **[proposal]**.

ქართულად: [AZRI_MANIFESTO.md](AZRI_MANIFESTO.md)

The Georgian text is the original and the English text is its translation. A change to one file changes the other in the same commit.

> AZRI is a language whose main author is AI, while the code never leaves human control.

Markers: **[owner]** — a direct decision of the owner. **[proposal]** — a decision of the manager that the owner can change. **[hypothesis]** — an initial option that the P3 benchmark checks against an alternative. Unmarked items were discussed and agreed by both sides.

This is a living document: **[hypothesis]** items are settled by measurement, and in v0.x no decision is final. The language is not implemented yet. The commands and examples are targets of the phases (§13), not existing behavior. The syntax of the examples is conceptual: the exact grammar is the builder's job.

## 1. Preamble

AZRI is a programming language whose main author is AI. **[owner]** In the coming years a human will no longer write code. Languages oriented to humans are not flexible enough for AI — this is visible even today. So the architecture of the language must raise the efficiency of AI coding and reduce defects.

**The role of the human [owner]:** the code does not leave human control. A human does not write or read every line, but when they want to, they must be able to understand the content of any part at any time. AI authorship and human understanding on demand — this is the new form of the v0.1 principle "Human-readable, AI-native".

**The evidence base:** AIWorkHub (AICodingFactory) is the owner's AI coding factory, which runs many projects. Its semantic editor, Source Graph, gates and the lessons from ~1171 NeedFix records are the foundation of the AZRI design.

**The main formula:** what AIWorkHub catches from the outside — with review, gates and tools — becomes a rule of the language and the compiler in AZRI.

## 2. Principles

1. **Decision by measurement [owner].** We choose nothing by taste. Every disputed decision is a hypothesis, and what wins is what is objectively better by measurement, not what someone likes. The winner is the way that gives less headache in practice (complexity, bugs, manual intervention) and more accuracy, without extra overhead.
2. **Readiness to rewrite [owner].** If a better way appears, we do not avoid a rewrite. A rewrite is cheap: every restricting change of the language comes with an automatic migration — ready fixes of the compiler, which the semantic editor applies **[proposal]**.
3. **Before measurement — the stricter option [proposal].** Going from strict to soft does not break existing code, while the opposite does. Where the options do not differ in strictness, the initial option is the one that is expected to be better by the criterion of the first principle.
4. **Ambiguity is not resolved silently [proposal].** Not in operator precedence (§8), not in types and conversions (§7), not in memory (§6). Ambiguity is a compile error with a ready fix.
5. **AZRI is written once, in C++ [owner].** A prototype in another language that is later rewritten in C++ is not made — this is a double cost, double work and a double surface for bugs. For the same reason the alternative arm of a hypothesis is not a separate implementation: it is a rule switched on or off in the same checker **[proposal]**.
6. **AZRI is not a new Python [owner].** Abstractions do not get so heavy that one computer's job needs three; the code of AZRI must equal hand-written C++ in performance and memory. **[proposal]** An abstraction that you do not use costs nothing. Every runtime price (reference counting in `Shared`, overflow and contract checks) is explicit and visible, and is measured against C++ in the P4 benchmark.
7. **Static resolution.** Every name and call is resolved at compile time; the index is complete by construction (§5).
8. **Native semantic editing.** AI changes code only through a semantic edit checked by hash, and the editor is a part of the toolchain of the language (§3).
9. **Honesty of measurement.** A number always comes with what it is compared to and the unit it is measured in. "Skipped" does not count as "passed", and every gate must be able to fail (§14).

**Measurable goals:**

| # | Goal | How it is measured |
|---|---|---|
| G1 | First-pass correctness of AI | first-pass compile rate, test success, repair iterations |
| G2 | Local reasoning | types, effects and errors are mandatory in a public signature |
| G3 | One canonical way | canonical formatter; there are no extra syntactic alternatives |
| G4 | The compiler as a teacher | structured diagnostics and, where possible, a fix that a machine can apply |
| G5 | Native semantic editing | AI changes code only through an edit checked by hash |
| G6 | 100% static resolution | every name and call is resolved at compile time |
| G7 | Human understanding on demand | explain API and side annotations |
| G8 | Memory safety without GC | smart pointers and RAII, without lifetime annotations |
| G9 | One source — script, native and JIT **[owner]** | one semantics, one conformance suite |
| G10 | Fast incremental check | a change of one function < 100 ms on a 10k-line project **[proposal]** |
| G11 | Learnability from context | the language reference and the schemas of the MCP tools together ≤ 20k tokens **[proposal]** |

The reason for G10: in AIWorkHub, writing code is no longer the bottleneck — the median of a worker is 139 s, and of validation 195 s.

## 3. Native semantic editing and `azri mcp`

In AIWorkHub the semantic editor is an external tool; in AZRI it is a part of the toolchain of the language. The model writes only the needed fragment and reads only the needed symbol or a window of lines. In the practice of AIWorkHub, one edit writes ~60x or more fewer bytes than rewriting the whole file, and this ratio grows with the size of the file. The effect on the tokens of a whole task will be measured by the AZRI benchmark.

- **The only way of writing for AI.** Writing a whole file is allowed only when creating a new file. (In AIWorkHub the edit was only advice: in a sample, 4 of 17 files were rewritten directly, NF-2026-00658.)
- **The address — a symbol or a node, not a line number.** Models count lines off by 1–2 (NF-2026-01533); a range of lines remains an auxiliary address for a human and an editor.
- **Check by hash.** An edit carries the base hash of the target node. If the node has changed, the edit is rejected and the response returns the new context; a change without a hash is rejected.
- **Edit and check in one step.** After every edit, parse and incremental type check run only on the changed node and its dependencies; the diagnostics return in the same response.
- **Transactions.** Several edits as one change. Inside, an intermediate invalid state is allowed; a commit — only of a valid one.
- **Audit.** Every commit has a receipt: before/after hash, author (model or human), task id, semantic and text diff.
- **Compact responses.** The API does not wrap the source in heavy JSON (in AIWorkHub a 30-line window is 2553 bytes for 1164 bytes of source, NF-2026-02509).

```text
begin -> edit(symbol, base_hash, fragment) -> ... -> verify -> commit | rollback
```

**The compiler is itself an MCP server [owner].** `azri` works over MCP (stdio) from the very first version, without an adapter: symbol, edit, hole, skeleton, diagnostics and explain are MCP tools. Any MCP host, AIWorkHub included, connects to an AZRI project directly. The C ABI — in P5, together with embeddability.

**One binary, one process per workspace [owner].** `azri mcp` is a subcommand of the same `azri` binary; all tools run in one process. Details **[proposal]**: in MCP mode the process lives for the whole session and keeps the semantic graph in memory — this gives G10, because the project is not parsed again on every request. External changes (git, a human's editor) are found by hashes, and the graph is partly updated. The CLI commands call the same core, and the results are identical. A shared daemon will come only when a need is measured.

**Compactness [proposal]:** the descriptions of the tools are loaded into the context of the model, so their number and schemas are minimal and are counted in the budget of G11. The semantic API of the MVP:

```text
azri mcp                       stdio MCP server, same binary as the CLI
symbol.search                  symbol.get_source       symbol.get_signature
symbol.get_callers             symbol.get_dependencies explain
edit.* (transactions)          diagnostics             hole.list / hole.get
skeleton.match                 skeleton.insert         skeleton.get
```

**The enforcement boundary in the MVP [proposal]:** the author in a receipt is unverified metadata. `azri` stores the hash of the last receipt and detects a change made around the API: `azri check` shows it, but in the MVP does not block. Proving the author is the job of the harness (the HMAC receipts of AIWorkHub); signed receipts and `--require-receipts` — P5.

## 4. Annotations and human understanding

- **[owner]** Annotations are stored separately, outside the source file, and are visible on the screen next to the line. The compiler does not read them during a build; the editor shows them on demand.
- **The split:** what changes semantics (types, effects, contracts) is in the source. Explanatory information — why it was written this way, from which task, by which model, alternatives, review notes — is in the `.azrn` file. There are no more walls of comments in the source.
- **The binding key [hypothesis]:** (a) a line number in the file, or (b) the qualified name of a symbol (`Module.fn_name`, `Struct.field`) and an offset inside the symbol. The initial option is (b) **[proposal]**, because a change of other symbols and the formatter do not affect it; the risk of (a) is noisy diffs and merge conflicts.
- On a change outside the editor (Git merge, an external tool) the annotation stores the hash of the code it is bound to: it either binds again to a unique match or is marked as stale.
- **Policy [proposal]:** before a commit, the annotations of the changed nodes must be updated or explicitly marked as stale. `.azrn` — one text file per source file, diff/merge-able in Git.
- **Explain API:** the compiler answers on any fragment: what it calls, who calls it, what effects it has, what resource it owns, what contract it has.

## 5. Static resolution and the index

- **Every name and call is resolved at compile time.** There is no call by string, runtime import by name or monkeypatch. (In the Source Graph of AIWorkHub only ~28% of the call edges of Python are resolved, NF-2026-00862.)
- **Dynamic dispatch only through an interface**, whose set of implementations is known to the compiler within the build **[proposal]**.
- **The index is built by the compiler:** symbols, callers, callees, dependencies, effects, resource ownership. For AZRI code an external Source Graph is not needed.
- **Dead code:** an unreachable non-exported symbol is a diagnostic (with the CI policy — an error).
- **"Did you mean"** — only from the real index and never with an invented name.

## 6. Memory: smart pointers, RAII and `Ref`/`Mut`

**[owner]** Memory and resources are managed by smart pointers and RAII built into the language. There is no separate ownership/borrow system and no lifetime annotations. There is no GC.

| Type | Semantics | Runtime price |
|---|---|---|
| `T` | Value type (default) | none |
| `Own<T>` | Exclusive ownership on the heap | no reference counting |
| `Shared<T>` | Shared ownership | reference counting |
| `Weak<T>` | A non-owning long-lived link | a liveness check |
| `Ref<T>` | A temporary readable reference | none |
| `Mut<T>` | A temporary mutable reference | none |
| `Raw<T>` | A low-level address | only inside an `unsafe` boundary |

**The rules of `Ref`/`Mut` [proposal — presented to the owner, there was no rejection]:**
1. `Ref<T>` and `Mut<T>` may be only a function parameter or a local variable. Storing them in a struct, returning them from a function or capturing them in an outgoing closure is a compile error.
2. For a long-lived non-owning link — `Weak<T>`.
3. Using a variable after `move` is a compile error (simple flow analysis, without annotations).
4. In one call, `Mut` and another reference to the same object are not passed at the same time; the exact rule — in the specification.

```azri
fn make_processor() -> Own<ImageProcessor>
effects: none
{
    let image: Own<Image> = Own<Image>.create()
    let processor: Own<ImageProcessor> = Own<ImageProcessor>.create(image: move image)
    // using `image` here is a compile error: it was moved
    return processor
}
```

**Inside a function [hypothesis]:** a reference can become stale inside a function too — `add` may move the memory of an array. The initial option (the stricter one) is a local rule: while a reference taken from `x` is used, changing or moving `x` is a compile error, with a ready fix. `Shared<T>` is read-only; a change is made through `Shared<Mutex<T>>`.

```azri
fn first_then_add(values: Mut<List<Int32>>, extra: Int32) -> Int32
requires: values.length() > 0
effects: none
{
    let first: Ref<Int32> = ref values[0]
    values.add(item: extra) // error: `values` is locked while `first` is in use
    return first.value
}
```

The rule stays minimal, so that AI does not have to "fight" it **[proposal]**: the lock is on the whole variable (`ref s.a` locks the whole `s`); reassigning a `Ref`/`Mut` variable is forbidden; `for` only reads the collection, and a change is made by index or by a separate pass. The alternative arm — a check at run time with a panic; the variant without a check silently corrupts memory and is not a measured arm.

**The rest:** value semantics is the default, `Shared` — only on purpose. RAII covers all managed resources (memory, file, socket, mutex, DB connection); the order of destruction is the reverse of declaration **[proposal]**. Cycles of `Shared` — with `Weak`; there is no cycle collector. Sharing between threads — together with the concurrency specification (P5). The VM and native use the same ownership and destruction semantics.

## 7. Types, errors, effects, contracts

- **Strict static typing [owner]:** every value has one type known at compile time. There is no `any`/dynamic type and no change of type at run time.
- **A type is mandatory everywhere [hypothesis]:** in a signature, in the fields of a struct and in every `let`. There is no inference of the type of a variable; if a type is missing, the compiler offers the computed type as a ready fix. The alternative arm — local inference.
- **There is no implicit conversion [proposal]:** `Int32` → `Int64`, `Int` → `Float`, number → string only explicitly. `if`/`while` accept only `Bool`; `==` compares only values of one type.
- **Semantic types** — in the MVP. Refinement types (`where value > 0`) — with a runtime check, later.
- **There are no null and sentinel values.** Absence — `Option<T>`. "Unknown is a value", not 0.
- **Errors:** `Result<T, E>` with typed errors, without implicit conversion between error types. `try` propagates an error only when `E` matches or the conversion is explicitly declared and visible **[proposal]**.
- **Arithmetic [proposal]:** by default overflow causes a panic, the same in all modes; there are explicit `wrapping_*`/`checked_*` operations. A release build does not switch the check off.
- **Panic [proposal]:** in the MVP panic = termination of the process with a structured report, without unwinding. The RAII guarantee covers the normal paths and the error paths of `Result`, not a panic and a forced termination.
- **Effects [hypothesis]:** mandatory in the signature of every function, public and private; the alternative arm — inference on private functions, visible through the explain API. The effects of the MVP: `none`, `io.stdout`, `io.stderr`, `io.fs`, `process`. An undeclared effect is a compile error. In the MVP effects are only compile-time marks; there are no runtime handlers **[proposal]**.
- **Contracts:** `requires`/`ensures` — in the MVP at run time, the same in all modes. An unproven precondition is never silently counted as true.
- **Generics:** the MVP needs generic `Option<T>` and `Result<T, E>`. In native — monomorphization; in the VM the implementation is free, the semantics is identical **[proposal]**. Interfaces — P5.
- **Strings:** UTF-8. Identifiers in the MVP are only ASCII **[proposal]**; string literals — full Unicode. Concurrency/async is not in the MVP; the decision — P5.

```azri
type UserId = semantic UInt64
type ProductId = semantic UInt64

enum AppError { Io(IoError), Empty }

fn file_size(path: Path) -> Result<UInt64, AppError>
effects: io.fs
{
    // size comes from metadata; the file content is never read
    let info: FileInfo = try fs.metadata(path).map_error(c: AppError.Io)
    return Ok(info.size)
}

fn percent(part: Int64, whole: Int64) -> Int64
requires: whole > 0
effects: none
{
    let scaled: Int64 = part * 100
    return scaled / whole
}

fn widen(count: Int32) -> Int64
effects: none
{
    let wide: Int64 = Int64.from(x: count)
    return wide
}
```

`UserId` and `ProductId` cannot be mixed up. `try fs.metadata(path)` without `.map_error` would be a compile error, because `IoError` and `AppError` are different types.

## 8. Syntax and operators

- **Text is canonical [hypothesis].** The semantic graph is produced from the text and cached; Git merge and diff work as usual. The alternative — AST as the canonical form (Edict); in v0.x this is a non-goal and will be reconsidered if measurement shows otherwise.
- **A mandatory canonical formatter [proposal]:** the only acceptable layout is the output of the formatter; graph → text = the formatter.
- **A familiar surface syntax:** C-family curly braces, `fn`, `let`, `match`, `enum`. A syntax that is familiar to AI is a feature, not a compromise: the advantage comes from the feedback loop (check → diagnose → fix).
- **Syntax from different languages [owner]:** constructs may be taken from different languages if they complement each other. Every borrowed construct is a hypothesis and is measured in P3. The condition: one action has one form (G3).
- **Operators: rejection, not guessing [hypothesis]:** `* /` bind tighter than `+ -`. Operators of different families (arithmetic, bitwise, shift, comparison, logic) are incomparable with each other: mixing them without parentheses is a compile error with a ready fix. A `*` or `/` after `/` without parentheses is also an error.

```text
flags & MASK == 0       error -> fix: (flags & MASK) == 0
total / count * 100     error -> fix: (total / count) * 100
(b != 0) && (a > 1)     accepted
```

Source: ParseAtlas 0052 — a full precedence table, in 56 484 of 119 280 cases, silently chooses one reading where the grammars disagree; the incomparable pairs reject exactly these cases, at the price of 2.407 additional pairs of parentheses on average. ParseAtlas measures only `+ - * /`; the extension to bitwise/comparison/logic is ours, and its effect on the errors of AI is measured in P3.

An example of a structured diagnostic (G4):

```text
{
  "code": "SEMANTIC_TYPE_MISMATCH",
  "expected": "UserId",
  "received": "ProductId",
  "allowed_repairs": ["replace_argument"]
}
```

## 9. One source — three execution modes

- **One source, three modes [owner]:** the same source runs as a script (`azri run`), is built as a native application (`azri build --native`) or is executed by a JIT. The semantics is identical in all three modes.
- **Check before any run [owner]:** a script goes through the same full check as a native build — syntax, types, effects, memory rules; `azri check` does this without running. Code with an error does not run in any mode.
- **Without double work [proposal]:** everything up to the IR and the runtime library is written once and shared by all three modes. One conformance suite runs on all three modes (differential testing).
- **Order [proposal]:** script (typed IR → bytecode VM) — MVP; native — P4; JIT — P5, because it is the most expensive. The order may change if measurement shows otherwise.
- **Native (P4) [proposal]:** IR → C code generation → the system C compiler (clang/gcc; on Windows llvm-mingw, MSVC is not used **[owner]**). LLVM or an own emitter — only when a need is measured.
- **The cost of native is measured on the generated code** (instructions and time), not by counting the operations of the IR: according to ParseAtlas 0053/0056 the operation model is exact at `-O0` and wrong at `-O2`.
- **Flags that change semantics are forbidden** (of the type `-ffast-math`). The source of speed is partial evaluation (monomorphization, computing constants at compile time), not syntax conventions.

```azri
module Calculator

enum Operation { Add, Subtract, Multiply, Divide }
enum CalcError { DivisionByZero, Overflow }

fn calculate(left: Int64, right: Int64, op: Operation) -> Result<Int64, CalcError>
effects: none
{
    match op {
        Operation.Add => return checked_add(a: left, b: right).ok_or(e: CalcError.Overflow)
        Operation.Subtract => return checked_sub(a: left, b: right).ok_or(e: CalcError.Overflow)
        Operation.Multiply => return checked_mul(a: left, b: right).ok_or(e: CalcError.Overflow)
        Operation.Divide => {
            if right == 0 {
                return Error(CalcError.DivisionByZero)
            }
            return checked_div(a: left, b: right).ok_or(e: CalcError.Overflow)
        }
    }
}

test calculate {
    case "addition":
        expect calculate(left: 10, right: 5, op: Operation.Add) == Ok(15)
    case "zero division":
        expect calculate(left: 10, right: 0, op: Operation.Divide) == Error(CalcError.DivisionByZero)
}

entry main() -> ExitCode
effects: io.stdout, io.stderr
{
    let result: Result<Int64, CalcError> = calculate(left: 25, right: 5, op: Operation.Divide)
    match result {
        Ok(value) => {
            print(text: value.to_string())
            return ExitCode.Success
        }
        Error(error) => {
            print_error(text: error.name())
            return ExitCode.Failure
        }
    }
}
```

`checked_*` returns `Option<Int64>`, and `.ok_or` explicitly turns it into a `Result`. The target commands of the phases:

```text
azri check calculator.azr            full check without running (P1)
azri run calculator.azr              typed IR -> bytecode VM (P1)
azri test calculator.azr             test blocks (P1)
azri fmt calculator.azr              canonical formatter (P1)
azri build --native calculator.azr   C code generation (P4)
```

## 10. Lessons of AIWorkHub, hygiene and releases

- **Size limits:** a file ≤ 800 lines, a function ≤ 80 statements — a configurable policy of the compiler (giant files block parallel work, NF-2026-00666).
- **Honesty of the test runner:** passed requires executed > 0; skipped ≠ passed; deleting or weakening a test or a contract is a separately marked change, by policy with the consent of a human.
- **Mock only explicitly** — by replacing an effect or an interface; patching by name is impossible.
- **Incremental by default:** results by content digest; cache miss → full check. **Multicore by default:** a parallel result is identical to a sequential one.
- **Repository hygiene is paramount [owner]:** all build output is created only in one folder in the root — `out/` (`out/<preset>/`); the root and the rest of the tree are not filled with build folders. Nothing is created outside the repository; temporary files are only in `.scratch/<session>/` and are deleted at the end of the step.
- **Documentation in parallel with code [owner]:** a card that changes behavior, commands or structure updates the matching documentation (README, specification, plan) in the same card — documentation debt does not accumulate.
- **The language of the materials [proposal]:** the language reference, diagnostics, keywords and API — in English (Georgian text spends several times more tokens and would squeeze G11). The documents meant for humans — in Georgian.

**Dependencies and releases [proposal]** (the owner's experience with Python: test suites that run for hours, dependency hell, fixing everything again on every release):
- `azri` is distributed as one self-contained binary, without an external runtime (Python, Node, JVM) and without system packages.
- The third-party C++ dependencies of the toolchain are minimal, pinned by version and hash; the build does not depend on libraries installed in the system.
- The speed of tests is a requirement: the time of the full suite is measured on every CI run and its growth is visible.
- A release is cut only when the conformance and test suites are green on Windows and Linux, with an install check on a clean machine.
- The package system of AZRI (P5): a lockfile with hashes, a hermetic and repeatable build, without global installation.

## 11. Templates and typed holes [hypothesis]

**[owner]** Ready-made code templates for AI: a template defines the structure in advance — what is created where, who owns it, when it is released and what happens on an error; AI writes only the logic. AI makes mistakes most often exactly in the structure.

- **A template lives in a library and is not copied into the source [proposal]:** a template is written once as ordinary AZRI code and is tested; in the source remain its use and a hole. A template is always expandable for a human; there is no hidden generated code.
- **A typed hole (`hole`):** for each hole the compiler returns the expected type, the available variables with their types and the allowed effects, and checks a filled hole with this contract. With an unfilled hole `azri check` passes and shows the holes as tasks; `run` and `build` refuse.
- **Without closures in the MVP [proposal]:** inserting a template creates a call and a separate body function whose body is a `hole`.
- **The choice and insertion of a template is deterministic and is not the job of AI [owner]:** this is a wizard without a window — `azri skeleton`. AI fills only the holes that are already inserted. The catalog does not enter the context of the model.
- **The source of the choice [proposal]:** the signature of the function (types and effects) or the name of a template that is resolved statically. If several templates fit equally, the wizard does not choose silently — it returns a list.
- **The catalog grows by measurement [proposal]:** a template is added when a structure repeats in accepted code; an unused or faulty one is removed.

```azri
fn sum_csv(path: Path) -> Result<Int64, AppError>
effects: io.fs
{
    // inserted by `azri skeleton`: open, process, close
    let total: Int64 = try with_open_file(path, sum_csv_body)
    return Ok(total)
}

fn sum_csv_body(file: Ref<File>) -> Result<Int64, AppError>
effects: io.fs
{
    hole
}
```

The measurement in P3: the same tasks with a template and a hole and without a template — first-pass compile rate, ownership and resource errors, output tokens.

## 12. Non-goals and anti-goals

**Non-goals (not included in v0.x):**
- JIT in the MVP — one of the three modes of one source **[owner]**, but the most expensive, and is added in P5.
- Static proof of contracts (SMT) and static checking of refinement types — later, opt-in.
- A package manager and `azri publish` — later.
- GPU, bare-metal, inline assembly, SIMD intrinsics — after P5.
- Self-hosting — not a goal.
- The graph as the source of truth / a projectional editor — text is canonical.
- The full standard library of v0.1 — in the MVP only the minimal part of IO/Process.
- **A prototype in Python [owner]** — rejected. Python is allowed only for auxiliary tools: scrapers, benchmark charts, dashboards.

**Anti-goals (a failure, even if it works technically):**
- A language in which AI writes effectively only after special training or fine-tuning.
- Hidden behavior — executable logic that a human cannot see or the compiler cannot explain.
- Gates that the code under check can weaken; a "skipped" that counts as "passed".
- Months of specification without working code.
- Numbers without a basis of comparison and a unit (byte, token, time).
- Lifetime annotations or a separate ownership/borrow system that AI has to "fight".

## 13. Phases P0–P7

| Phase | Content | Result |
|---|---|---|
| P0 | Manifesto v0.2, the skeleton of the repository: CMake + Ninja, without C++23 modules **[proposal]**, test framework, CI (Windows + Linux), quality gates | An approved manifesto, a green empty build |
| P1 | lexer, parser, formatter, name resolver, type checker, ownership/move rules, IR, bytecode VM, diagnostics, CLI | calculator.azr works with `azri run` |
| P2a | index, explain, edit + transactions + audit, incremental check, `azri mcp` **[proposal]** | AI changes a program only through MCP |
| P2b | `.azrn` annotations, typed holes, the catalog of templates and the wizard | Work with holes and templates |
| P3 | AI benchmark and the first measurement; correction of the language by the results | Measured G1/G11 |
| P4 | Native: C code generation, differential testing, performance benchmarks against C++ | `azri build --native` |
| P5 | interfaces, modules/packages, concurrency, stdlib, C ABI/embedding, static proof of contracts, JIT | — |
| P6 | Validation with real projects: the recipes of AIWorkHub, the bit operations of BitNN, the kernels of secp256k1 | — |
| P7 | BitNN learns AZRI, if the measurements of P3/P6 justify AZRI | BitNN writes code in AZRI |

The research of P6: a search for representations that preserve equivalence, as a compiler pass. In the secp256k1 case study of ParseAtlas, co-Z sped up the kernel by 34.91% (the author's measurement, not run again); the pass needs a decode relation, a Region IR and a cost at the level of a region — all three are open questions. The learning material of P7 **[proposal]**: the language reference, a corpus of examples checked by the compiler and the catalog of diagnostics, versioned and in a machine-readable format.

**The acceptance criteria of the MVP:** all MVP programs pass `check/run/test` on Windows and Linux; the check of an edit of one function < 100 ms on a synthetic project of 10k lines; the reference and the MCP schemas together ≤ 20k tokens; the first measurement of the benchmark is done and documented — the result can be anything, it decides the next steps.

## 14. The benchmark method

- **Tasks:** ≥ 30 tasks **[proposal]**, so that the rule of ≥ 30 pairs per model is met separately; brownfield tasks are mandatory (bugfix, refactoring, adding a function to an existing project of 500–2000 lines). Greenfield tasks are counted separately.
- **Four arms [proposal]:** Python and C++ — ordinary editing of files with feedback from the compiler and tests; AZRI with text; AZRI with the semantic API (`azri mcp`). This separates the effect of the language from the effect of the tools.
- **Models [proposal]:** one strong (Opus-class) and one cheap (Sonnet-class), with an equal budget for each. The run uses an independent, repeatable harness; the AZRI arm connects to `azri` directly over MCP.
- **Metrics:** first-pass test pass rate (the main one), first-pass compile rate (only among compiled languages), repair iterations and the total output/input tokens until the tests are green, time. The frequency of every diagnostic code is logged.
- **The stopping rule [proposal]:** if AZRI (over the MCP of `azri`) does not beat Python in first-pass test pass rate and in the total tokens and repair iterations until the tests are green, work stops before P4 for a correction of the language. P4–P6 are conditional on this result.
- **A public claim only after ≥ 30 pairs**, randomized, with equal caps (the 2-pair pilot of AIWorkHub was `public_claim_eligible: false`).
- **Hypotheses:** every decision marked with the **[hypothesis]** marker is a question of the benchmark. The initial option is measured first; the alternative arm (a flag of the checker) is implemented when its turn comes.

**The methodology (from ParseAtlas):**
- Levels of evidence: observation / symbolic justification / numeric check / hypothesis / measurement; a measurement that cannot be run again is a separate level.
- Correctness is checked before time is measured; the time of a wrong result is not counted.
- Every gate must be able to fail; a control covers the same scope as the claim.
- A rate is not published on fewer than 20 records and is published with a Wilson interval.
- A negative result comes with its scope: what did not appear in the measured cases is not declared absent in general.
- In documents only what was counted is written as a number; what was not counted — in words.

## 15. Lessons of prior art

We do not declare AZRI the "first compiler-MCP": the Dart SDK has `dart mcp-server` built in; the compiler of ll-lang provides MCP with `lllc mcp`; the canonical form of Edict is a JSON AST, with effects, contracts and MCP tools; there are also many LSP→MCP bridges. The difference of AZRI, as far as their descriptions show: native performance without GC, an edit checked by hash as the only way of writing, typed holes and a deterministic wizard, a design based on measurement.

A study of Edict and ll-lang (2026-12-07, reading only, no code was run):
- Neither measured the success of an LLM (first-pass, repair iterations, tokens per task); in both, the documentation drifted away from the code.
- Both moved the types of `let` to inference without a measurement — this is a choice, not evidence; our hypothesis is measured in P3.
- In both, an edit is made by sending the whole program or file, without a check by hash and without an incremental check.

**We take [proposal]:** a catalog of stable error codes with a fix recipe and `explain`; a corpus of wrong examples with the expected error codes; a coverage report of the checks, where the skipped is always visible; an agent bootstrap in one call in `azri mcp`.

**We avoid:** documentation that describes a function that does not exist in the code; `ok: true` on a failure; multiplying tools without an evaluation; silent normalization of the input of an agent; an edit without a hash; an MCP server that reads stdin until EOF.

## 16. Open hypotheses and open questions

Hypotheses to be settled by measurement:
- **The `.azrn` binding key** — a line number vs the qualified name of a symbol (§4).
- **A type in every `let`** — a mandatory type vs local inference (§7).
- **Effects in every function** — mandatory vs inference on private functions (§7).
- **Text is canonical** — text vs AST as the canonical form (§8).
- **Operator families** — incomparable families vs a full precedence table (§8).
- **Borrowed syntax** — every borrowed construct is a separate hypothesis (§8).
- **Templates and typed holes** — with templates vs without templates (§11).
- **The local reference rule** — a compile error vs a check at run time with a panic (§6).

Left to the builder: the exact grammar (EBNF) and the list of keywords; the format of the IR and the bytecode; the exact rule of the exclusivity of `Mut`; the syntax of the `.azrn` file; the schema of the MCP tools of `azri`; the concrete list of the benchmark tasks. Open until P5: concurrency and async (a candidate: async as an effect + structured concurrency), interfaces, the mechanism of an explicit mock.

---

**The goal of AZRI is a language in which AI writes, the compiler checks, and a human can understand any part at any time — while every disputed decision is settled by measurement and not by taste.**
