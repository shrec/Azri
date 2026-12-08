# AZRI E2: string built-ins, typed holes, templates

Status: design of wave E2, dated 2026-12-08. Sources: the owner's direction of 2026-12-08, `Docs/AZRI_MANIFESTO.md` §11, the interim first-1 benchmark data below, and five owner-run evaluation sessions (Copilot, GLM 5.4, Kimi 3.1, Qwen 4 and the bench models).

## 1. Owner direction

Do not simplify the syntax or weaken a safety rule because of today's token numbers. First make the template store and the essential standard library work, then measure again.

## 2. Measurements (first-1, interim, 222 of 376 runs)

Correctness: every arm is at first-pass parity (26/27 to 34/34 per model and arm).

Cost per run, median of the provider-reported `total_cost_usd` (price-weighted, so cache reads count at their real price):

| model | python | cpp | azri-text | azri-mcp |
|---|---|---|---|---|
| claude-haiku-5-5 | 0.0038 | 0.0048 | 0.0137 | 0.0164 |
| claude-sonnet-5-5 | 0.0563 | 0.0695 | 0.1638 | 0.1679 |

Where the gap comes from (claude-sonnet-5-5, azri-text minus python, medians of the token parts): the first call's context is 26.0k tokens against 7.4k, so the reference adds about 18.6k tokens to every run. Priced at the provider's rates, cache creation adds about 22.3k tokens (≈75% of the gap), cache reads about 70.9k (≈19%), output about 0.9k (≈12%). The parts are medians, so they do not sum exactly.

Conclusion: the reference loaded into context, not syntax verbosity, is most of today's cost. Output tokens, where verbosity lives, are about one eighth of the gap.

Diagnostics in the AZRI transcripts, counted once per run: AZ-E0603 `invalid move operand` 17, AZ-E0602 (a non-copy place used by value) 12, everything else at most 4.

Helpers the models wrote themselves (once per run, 115 AZRI runs against 62 Python runs): a `split_*` function in about 15 AZRI runs and no Python run; `is_digit` 13 against 2; `contains` 2 against 0; `pad` 2 against 0. AZ-E0602 hits most often where a `String` local goes to a built-in that only reads it (`print(text: x)`, `a.concat(other: b)`).

The source line behind each ownership diagnostic (181 AZRI runs, replayed from the transcripts): most AZ-E0603 hits are `print(move msg)` or `a.concat(move b)` on a `for` variable or `match ref` binder, the second step of the cycle AZ-E0602, add `move`, AZ-E0603 at a built-in that only reads. E2-01 removes that cycle. The rest are `v.push(move x)` and helper calls inside loops (`rows.push(move fields)`, `names.push(move nm)`): structure, which templates fix.

Helpers still missing after E2-01 (181 AZRI runs): an ASCII test on a `byte_at` value, `is_digit(b: Int64) -> Bool` in 16 runs, `is_space` in 5, `is_letter` in 4, and `all_digits`, `is_number`, `digits_value` in 11 more, where Python has `str.isdigit()`. Money formatting (`format_cents` and kin, about 17 AZRI runs and 12 Python runs) is task domain, not library.

Signature shapes with structure around the logic (once per run, user types as `T`): `(Ref<Vector<String>>, Int64) -> Result<T, String>`, one record from its fields and line number, 13 runs; `(Ref<Vector<T>>) -> ExitCode`, a report, 15; `(String) -> ExitCode`, read a file and process it, 11. The most frequent shapes, `(Int64) -> String` 39 and `(Int64) -> Bool` 30, are logic without structure.

## 3. Decisions

1. **E2-01 string built-ins and read-only built-in arguments.** Add `split`, `join`, `contains`, `starts_with`, `ends_with`, `find` and `trim` (exact rules in the card). A `String` argument that a built-in only reads takes a place without `move` or `clone` and never consumes it. This removes the AZ-E0602 class at built-in calls without weakening any rule: the built-in never keeps the value.
2. **E2-02 typed holes.** `hole` becomes an expression and a statement. `check` passes with holes and lists each one as a task: its expected type, the names in scope with their types, and the allowed effects. `run` and `test` refuse a program that still has a hole. This is the base the templates need (manifesto §11).
3. **E2-03 template store and `azri skeleton`**, designed in §4.
4. **E2-04 templates over MCP.** An `azri mcp` tool `skeleton` with the CLI's arguments and outcomes, returning the new holes with the facts `check` gives; and the AZ-H0001 task of a function whose whole body is `hole` names the templates that match it (`templates` in JSON, `; templates: a, b` in text, absent when none). The model learns of a template only where one fits, so the catalog stays out of its context.
5. **E2-05 ASCII byte classifiers.** `is_ascii_digit(byte: Int64)`, `is_ascii_letter(byte: Int64)`, `is_ascii_space(byte: Int64)` give `Bool`: `0`-`9`; `A`-`Z` and `a`-`z`; space, tab, CR and LF (the set `trim` removes). Any other value, including one outside 0..255, is `false`; no panic.
6. **Reference budget.** The `azri-mvp.md` guard rose from 43,000 to 44,500 bytes for E2-01 and E2-02, then to 44,800, the G11 ceiling, for E2-05. E2-01 may add at most 900 bytes, E2-02 600, E2-05 250. The skeleton is documented in `azri-toolchain.md` and `azri-mcp.md`; in `azri-mvp.md` only §9 changes. A rewording that merges sentences with different tags promotes a [proposal] to [spec], which E1-02 showed. Any growth past E2 needs a removal or the compact reference.
7. **Measured next lever, not part of this wave.** A compact reference loaded in place of the full one, as its own bench arm, measured against the full reference. It changes no rule, only what the model reads first.

## 4. E2-03: template store and `azri skeleton`

**Store.** `templates/*.azr` in the repository, one template per file. Each file is an ordinary AZRI module that `azri check` passes with holes only; a test proves it for every file. The build embeds the files in `azri`, which reads no template file at run time. `azri skeleton --list` prints each template's name and shape; `azri skeleton --show NAME` prints its source, so a human can always open a template.

**A template file.** Its first `fn` is the anchor: its signature is the template's shape, its body the structure. Every other `fn` is a part, named `<anchor>_<suffix>`, whose body is exactly `hole`: the logic the AI writes. A template may declare one placeholder type, `struct Item`, standing for one user-declared struct or enum; it is never inserted.

**Matching.** `azri skeleton FILE FN`. FN must be a `fn` of FILE whose body is exactly `hole`, and FILE must check with no errors. A template matches when FN's parameter types in order and its return type equal the anchor's, with `Item` bound to one user type throughout, and FN declares every effect the anchor declares; parameter names do not matter. Exactly one match is inserted. None, or several, is a refusal that lists the candidates: the skeleton never chooses silently (manifesto §11). `--template NAME` names one, which must still match.

**Insertion.** FN's `hole` body becomes the anchor body, with the anchor's parameter names renamed to FN's, `Item` replaced by the bound type, and each part name `<anchor>_<suffix>` renamed `<FN>_<suffix>`. Each part is inserted right after FN with the same renames, FN's effects and its `hole` body. The file is then formatted. A refusal changes nothing: no match, several, a part name already declared, an FN parameter named like a local of the anchor body, or a result that would not check with holes only. Exit codes as for the other commands: 0 inserted, 1 refused, 2 usage.

**Copied, not called.** Manifesto §11's [proposal] keeps a template in a library, with only its call in the source. The MVP has no user generics and no function values beyond the `map_error` converter, so a library function cannot take the user's type or a part as an argument. The skeleton therefore inserts the structure as ordinary visible code (no hidden generated code, as §11 requires) plus the parts with holes; the library call form waits for generics and function values (P5). The [owner] rules hold: the template fixes the structure, the AI writes only the parts, `azri skeleton` chooses and inserts deterministically, and the catalog is not in the model's context.

**Catalog v1**, from the measured shapes of §2:

| name | anchor | structure | part |
|---|---|---|---|
| `read_file` | `(path: String) -> ExitCode`, `effects: io.fs, io.stderr` | read the file; on an error print a line naming the path and the error to stderr and return `ExitCode.Failure`; else return the part's result for the text | `read_file_text(text: Ref<String>) -> ExitCode` |
| `parse_lines` | `(text: Ref<String>) -> Result<Vector<Item>, String>`, `effects: none` | split on LF; number the lines from 1; skip a line that trims to empty; `try` the part on the trimmed line; return `Ok` of the records | `parse_lines_record(records: Mut<Vector<Item>>, line: Ref<String>, number: Int64) -> Result<Unit, String>`: the part pushes the record itself, so the structure never moves an `Item`, whether or not the bound type is a copy type |
| `report` | `(items: Ref<Vector<Item>>) -> ExitCode`, `effects: io.stdout` | print the part's line for each item in order; return `ExitCode.Success` | `report_line(item: Ref<Item>) -> String` |

As built (E2-03; the contract is Docs/reference/azri-toolchain.md §8.5): a part keeps FN's effects while its body is `hole`, which suppresses AZ-E0502; filling it means declaring exactly the effects its body uses, and AZ-E0502 names any extra. A catalog entry is a template, not a program, so the module-name rule AZ-E0106 does not apply to it. E2-04 lists the matching templates in the AZ-H0001 task of a whole-body hole and adds the `azri mcp` tool `skeleton`.

The catalog grows by measurement: a template is added when its structure recurs in accepted code, and removed when unused or a source of errors.

## 5. Measuring again

After E2-01..05: rebuild release, run the AZRI arms on the same tasks and seed, and report first-pass, AZ-E0602/E0603 counts, helper functions written, output tokens and cost per run against first-1. Templates get their own arm (with and without `azri skeleton`), as manifesto §11 asks.

As measured (e2-1, 282 runs; the numbers are in `Docs/measurements/2026-12-07-p3.md`, section "Results: e2-1"): first-pass stayed at the ceiling (47/47 in every model and arm but one, Sonnet azri-skel 46/47). AZ-E0603 went from 51 times in 29 runs to none, and AZ-E0602 from 43 in 20 to 10 in 7. The helpers E2-01 and E2-05 replaced are mostly no longer written (`split_*` 18 → 6 runs, `is_digit` 17 → 2). Tokens per green run fell 7-18%, except Haiku azri-mcp (+1%). Output tokens fell 7% for Sonnet. The cost per run moved −4% to +1%, because the reference in context is unchanged. Templates (azri-skel vs azri-mcp) showed no correctness gain at the ceiling and cost 6-19% more tokens per green run. The cost lever is §3.7, the compact reference.
