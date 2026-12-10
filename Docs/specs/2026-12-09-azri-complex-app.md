# AZRI complex-application benchmark (S2)

Status: design, 2026-12-09.

S2 replaces the project `depot` of S1 (`Docs/specs/2026-12-08-azri-scale-chains.md`). S1's other parts stay unchanged:
- the chain format;
- the step kinds;
- the case rules;
- the measures H-LH1–6 and their order (`Docs/plans/2026-12-08-azri-p3-long-horizon.md`);
- the ceiling rule.

## 1. Why

The owner's direction (2026-12-09):
- The question is whether AZRI cuts rework and repair cycles.
- Inference tokens are not the goal now. They are reported only.
- That question needs complex code, not 200-line tasks. Token work comes later, once benchmarks show where the weak spots are.

The test application must have:
- a very complex chain of tasks;
- management of many states;
- dynamic memory;
- work with large objects;
- a large body of code that models are known to get wrong.

The evidence so far:
- chains-1 was 108 of 108 steps first-pass green, on 500–740-line programs.
- A difference in repair cycles can only show where models fail. A corpus where every arm passes cannot show one.

## 2. The application `exchange`

`exchange` is a one-process order-matching exchange:
- A command script drives it, and it prints deterministic text.
- Prices and quantities are `Int64` ticks, with no floating point.
- Each language splits it into the same modules: book, matching, accounts, risk, phases, commands and report.

The exchange was chosen because each of the owner's criteria maps to features it cannot work without:

| Criterion | What forces it in `exchange` |
|---|---|
| Many states | Order lifecycle: new, resting, partially filled, filled, cancelled, expired, stop-waiting, triggered, rejected. Market phase: closed, pre-open auction, continuous, halted. Account: active, margin call, liquidating. Transitions interact: a halt freezes triggers, and a liquidation cancels resting orders. |
| Dynamic memory | Price levels are created and removed as orders arrive and leave, each with its own FIFO queue. Orders are indexed by id. The trade log and the event history grow. Snapshot and restore copy the whole state. |
| Large objects | The order book of every instrument, with both sides and every level. Each account's portfolio of balances, reservations, positions and open orders. The full exchange snapshot. |
| Large code | State 0 is about 1,500 lines of Python. The chain grows it to more than 3,000. |
| Known model errors | Price-time priority; partial-fill remainders; iceberg refill losing priority; stop-trigger cascades; the auction uncross price; fee rounding; releasing a reservation on cancel; self-trade prevention; an amend that keeps or loses priority. |

**Invariants.** The `audit` command prints the conservation invariants:
- Each asset summed over the accounts plus the fees is constant.
- No reservation exceeds its balance.
- The book is never crossed in the continuous phase.
- Every open order sits in exactly one level, and its index entry agrees.

Hidden cases run `audit` after their scripts, so a step that breaks an invariant fails even when its own output looks right.

## 3. The chain `exchange-chain`

Twelve steps in a fixed mix. The mix is fixed before any step is written and is not tuned to any language.

| Kind (S1 §3) | Steps |
|---|---|
| cross-cutting rule | 3 |
| representation change | 2 |
| interacting feature | 3 |
| bugfix by symptom | 2 |
| requirement change | 2 |

The cases follow S1 §3:
- at least 20 hidden cases per step;
- at least 8 of them reach commands that the prompt does not name;
- every hidden case ends with `audit`.

## 4. Calibration: the errors are measured, not assumed

`calib-1` runs before any AZRI arm:
- Arms: `python` and `cpp`.
- Models: Haiku and Sonnet.
- Seed 0, steps 1–4.

`calib-1` passes when, for each model, at least one arm has:
- fewer than 80% of its steps first-pass green; or
- a mean of at least one repair round per unit.

If it does not pass, difficulty is raised only through these levers, fixed now:
- a larger state 0;
- more hidden invariant cases;
- rules stated once and binding more commands.

Prompt wording is never tuned to a language.

Seed 0 never enters the verdict runs, which use seeds 1–3. `calib-1` needs no AZRI change, so it runs in parallel with the language work of §5.

**Result of `calib-1` (run as `exch-calib-1`, 2026-12-09; `Docs/measurements/2026-12-07-p3.md`, "Results: exch-calib-1").** It did not pass. All 16 steps were first-pass green, with 0 repair rounds and 404/404 hidden cases in round 1 for every model and arm. The hand-traced cases of S2-2 are small and reach few interactions.

**First lever: generated invariant cases (S2-2c).**
- `azri_ai_bench gen-cases` writes long seeded scripts for a chain's steps. Each script mixes the commands where the errors of §2 live and ends in `audit`.
- It runs the Python and the C++ reference of the step on each script and keeps a case only when both print the same bytes and exit codes. Two independent references that agree replace the hand trace.
- The generator uses only command forms whose behaviour the state-0 header or a step prompt states (Rule 1 of the chain README).
- A carried generated case whose output a later step changes is retired in that step and added again with its new output.
- Same seed, same bytes.
- After `calib-2`, every generated case that failed in some run is checked against Rule 1. A case whose expected output the header and prompts do not determine is removed, and the verdict is recomputed without it.

`calib-2` repeats `calib-1` on seed 0 with the generated cases added. If it still does not pass, the next lever is a larger state 0.

## 5. AZRI prerequisites

- **M1, modules** (`Docs/specs/2026-12-08-azri-modules-m1.md`). State 0 exceeds the 800-line file cap (AZ-E0704). M1 proceeds as specified.
- **COL1, `List` and `Dictionary` like C#** (`Docs/specs/2026-12-09-azri-collections-col1.md`; owner direction, 2026-12-09). It replaces the MAP1 plan, because `exchange` looks up orders by id and accounts by name.
  - Python has `dict` and C++ has `std::map`. Without a map, the AZRI arm hand-writes linear search. That is a missing-library confound, not the language property the chain measures.
  - COL1-1 and COL1-2 landed in 5f0f7da: `Dictionary<K, V>` and the list methods. COL1-3 renames `Vector` to `List` after M1-2.
  - Dictionary iteration follows insertion order, so output stays deterministic.
- **Found while probing (2026-12-09).** Through `Ref`, `Mut` or `Own`, `.value` is the referent. So a struct field named `value` is reached only as `r.value.value`, and `r.value` silently means the whole struct.
  - Models name fields `value` often, so this is a trap.
  - It is a candidate regularity rule for R2: either the field name is refused, or the referent accessor is renamed. That choice is decided by measurement.

## 6. Order of work

The language track and the bench track run in parallel and join at S2-4.

**Language track:**
1. M1-1.
2. M1-2.
3. M1-3, M1-4 and M1-5.
4. M1-6.
5. In parallel with M1: COL1-1 and COL1-2 (done), then COL1-3 after M1-2.

**Bench track:**
1. B1, multi-file benchmark projects (S1 §5), proven on Python and C++ projects.
2. S2-1: state 0 of `exchange` in Python and C++, with cases and description.
3. S2-2: steps 1–4.
4. `calib-1`.
5. S2-2c: `gen-cases` and the generated cases of steps 1–4 (§4, first lever); then `calib-2`.
6. S2-3: steps 5–12, their hidden cases generated by `gen-cases` as well. S2-3a holds steps 5–8 and raises the chain limit to 12 steps; S2-3b holds steps 9–12.

**Join:**
1. S2-4: the AZRI state 0 and the AZRI reference of every step. It needs M1-3 and COL1-3.
2. The runs `exch-1a`, `exch-1b` and `exch-1c` (seeds 1–3): python, cpp and azri-compact arms on Sonnet and Haiku.

Each card declares `git diff --check` as its validation.

## 7. Measurement and decision

The verdict is H-LH1–6 in the plan's order, per model, over the three labels:
- First: repair rounds per unit and per step (H-LH1).
- Then: the stage profile (H-LH5), and escaped and regressed failures.

Tokens and cost are reported, and never decide.
