# P3 hard tier — tasks that separate languages by bugs

**Goal:** add tasks on which current models make mistakes, so that the benchmark can show whether models write code with fewer bugs in AZRI than in Python and C++. The owner's metric (2026-12-08) is correctness first. Tokens count only as the cost per correct solution (see card P3-10).

**Why:** the base corpus is at the ceiling.

| run | model | runs | first-pass |
|---|---|---|---|
| pilot-1 | Sonnet 5.5 | 32 | 32/32 |
| pilot-2 | Haiku 5.5 | 32 | 31/32 (the one failure: azri-text green-1, round-1 build) |
| calib-1 | Haiku 5.5 | 88 (the 22 tasks the pilots did not use) | 87/88 (the one failure: azri-text, round 1; details in `Docs/measurements/2026-12-07-p3.md`, section Calibration runs) |

When every arm passes, a first-pass comparison cannot differ, so the stop gate cannot be decided on correctness.

**Format:** the formats of `Docs/plans/2026-12-07-azri-p3.md` (Contract) apply unchanged: case files, `task.json`, edit blocks and the `validate` gates. Every hard task must pass `azri_ai_validate`.

## Task design rules

1. **Full statement.** The prompt states every rule the hidden cases check: formats, error messages, exit codes and limits. A hidden case never tests behavior that the prompt does not state. This keeps the tier language-neutral.
2. **One visible case**, the basic path. **At least 15 hidden cases.** Each rule of the prompt is covered by at least one hidden case, and at least 3 hidden cases combine two or more rules.
3. **Bug classes.** Each task targets at least two of these:
   - **B1 exhaustiveness:** a new kind or variant that several code paths must handle;
   - **B2 units and representation:** money, quantities or time in fixed point, scale changes and rounding (half-even where stated);
   - **B3 error paths:** malformed input, missing files, bad arguments, each with its exact message and exit code;
   - **B4 numeric edges:** int64 overflow detected and reported, zero, negative and boundary values;
   - **B5 stateful algorithms:** partial consumption, ordering with tie-breaks, interval merging;
   - **B6 regressions in brownfield:** existing behavior must keep working.
4. **Regression coverage (brownfield).** `hidden.json` contains every case of the project's `cases.json` whose expected output the task does not change. A case the task does change appears with its new expectation, and the prompt states that change.
5. **AZRI subset.** Everything must be expressible in the MVP subset of `Docs/reference/azri-mvp.md` §9:
   - one module and no imports;
   - no methods, `break`/`continue`, compound assignment or vector literals;
   - strings through `byte_at`/`slice`, and input through `args()` and `read_text_file`;
   - at most 80 statements per function body (AZ-E0705) and at most 800 lines per file (AZ-E0704).
6. **Fixed corpus.** No task is dropped or changed because of benchmark results. The tier is fixed when its cards are accepted.

## Tasks (17)

**Greenfield `hard-green-1..8`.** `ref/main.{azr,py,cpp}`, each at most 400 lines.

| id | program | classes |
|---|---|---|
| hard-green-1 | FIFO cost basis: buy and sell lots per symbol; partial lot consumption; fees; realized gain in cents (half-even); selling more than held is `error: line <n>: oversell <symbol>`, exit 1 | B2 B3 B5 |
| hard-green-2 | Integer expression evaluator: `+ - * / %`, unary minus, parentheses, precedence and left associativity; int64 overflow is `error: overflow at column <c>`; division by zero; an unexpected token reports its column | B3 B4 |
| hard-green-3 | Date calculator: `add-days`, `add-months` (clamped to the end of the month), `diff`, `weekday`; Gregorian leap years; invalid dates and arguments | B3 B4 |
| hard-green-4 | Money split by integer weights in cents: half-even shares, with remainder cents assigned by the largest fractional part and then by input order; mixed currencies are refused | B2 B3 B5 |
| hard-green-5 | Dependency order: topological order with a lexicographic tie-break; a cycle prints the cycle starting at its smallest name; duplicate and unknown names are reported with line numbers | B3 B5 |
| hard-green-6 | CSV to aligned table: quoted fields with commas and doubled quotes; numeric columns right-aligned; a width limit with `~` truncation; malformed quoting reports line and column | B3 B5 |
| hard-green-7 | Free slots: busy intervals over several days (touching intervals merge), working hours, slots of at least the given duration, in order | B4 B5 |
| hard-green-8 | Loan schedule in cents: the payment by the stated formula, monthly interest rounded half-even, the last payment absorbing the remainder; argument validation | B2 B3 B4 |

**Brownfield, three per project:**
- `<p>-hard-1` (B1 B6): a new kind or variant that every command handles. At least 4 commands' outputs change, and the prompt states each.
- `<p>-hard-2` (B2 B6): a representation change across the program, for example:
  - ledger: amounts with 3 decimal places;
  - stock: fractional quantities in thousandths;
  - stackvm: 64-bit values with an overflow trap.
- `<p>-hard-3` (B3 B5 B6): a new command with at least 6 rules, error paths included.

The references are `ref/main.{azr,py,cpp}.edits`.

## Cards (parallel; each writes only its own `bench/ai/tasks/<id>/**`)

| card | runner | tasks |
|---|---|---|
| P3-11 | Opus | hard-green-1..4 |
| P3-12 | Opus | hard-green-5..8 |
| P3-13 | Sonnet | ledger-hard-1..3 |
| P3-14 | Sonnet | stock-hard-1..3 |
| P3-15 | Sonnet | stackvm-hard-1..3 |

A card is valid when ctest `azri_ai_validate` passes in the quality gate. The manager reviews every prompt against rule 1: no hidden case may test unstated behavior.

## After the cards

1. Release build, then `validate --min-tasks 47`.
2. Run `first-1 --seed 1 --models claude-sonnet-5-5,claude-haiku-5-5 --jobs 2` over all 47 tasks. Opus is left out because Sonnet is already at the ceiling on the base tier; it is added only if the hard tier does not saturate Sonnet.
3. Results and the stop gate as in the P3 plan, with the correctness-first rule of card P3-10.
