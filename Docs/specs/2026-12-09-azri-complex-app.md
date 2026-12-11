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

**Result of `calib-2` (run as `exch-calib-2`, 2026-12-11; `Docs/measurements/2026-12-07-p3.md`, "Results: exch-calib-2").** It did not pass:
- All 16 steps were first-pass green, with 0 repair rounds.
- Every model and arm passed 604/604 hidden cases in round 1. These include the 200 executions of generated cases, each a 200-command script.
- No generated case failed, so there is nothing to audit against Rule 1.

**Second lever: a larger state 0 (S2-1b).** Today state 0 is 1,253 lines of Python and 1,708 of C++. Four features grow it.

Each feature is opt-in: a script that uses none of them prints exactly what it prints now, so every case of state 0 and of steps 1–4 keeps its output. Each feature is a new place where a rule of a planned step must also bind (the third lever), or a model error of §2:
- **Pegged orders, `peg=<offset>`.**
  - A pegged limit order takes its price from the mark: a buy at mark − offset, never above its stated price; a sell at mark + offset, never below its stated price; never below 1.
  - In continuous trading the price is computed again after the mark changes. This happens after the matching of an order ends and after an uncross, before the stop check.
  - Pegged orders are re-priced in id order. When an order's price changes, it loses time priority and reserves for the new price; with too little available it is cancelled. It then matches as taker. The re-pricing repeats until no pegged order's price changes.
  - Binds step 2 (the reservation at the new limit), step 4 (history), step 5 (band), step 7 (trailing stops also follow the mark) and step 10 (derived reservations).
- **Minimum quantity, `min=<qty>`.**
  - At activation in continuous trading, the order is cancelled with no trade unless the crossing orders of other accounts can fill at least `min` of it at once; otherwise it matches normally.
  - It is a second rule that tells apart the accounts of two orders, after the check of fill-or-kill. So step 1's prompt ("wherever the exchange's rules tell apart the accounts of two orders") binds it without a change to the prompt.
- **Position limits, `limit <name> <sym> <qty>`.**
  - Activation rejects an order when the account's position, plus the quantity left of its open orders on the same side in that instrument, plus the order's quantity, would exceed the limit. A sell counts the position negated.
  - It is a new activation check. So step 3 (the `mtl` remainder) and step 8 (the amend that skips the activation checks) bind it. As with the margin-call check, the amend of state 0 skips it, which is the defect that step 8 fixes.
- **Borrow interest, `interest <bps>`.**
  - On `clock`, before orders expire, each debt accrues interest at the rate in basis points per 1,000 time units. The remainder is carried exactly per account (no rounding loss over many clocks).
  - The status recompute after the clock can start a margin call or a liquidation.
  - Snapshot and restore carry the rate and the carried remainders.
  - Binds step 9 (the haircut in equity) and step 11 (group).

The rules:
- Each rule is stated once in the header of `commands`, with the same text in Python and C++.
- Each feature's own rules (where it is allowed, how it combines with the other options, what it does in the auction and halted phases) are the card's design. They are stated in the header before any code.
- Each feature gets hand-traced cases in the project's `cases.json`.

Then:
1. The references of steps 1–4 are rebased onto the larger state 0. Wherever a step's rule binds a new feature, its references bind it too. Every step prompt stays unchanged.
2. `gen.json` gains the new forms.
3. The generated cases are made again on the host.
4. `calib-3` repeats `calib-2`.

Steps 5–12 (S2-3) and the AZRI state 0 (S2-4) are written on the larger state 0.

**If `calib-3` does not pass either**, the three levers are spent. S2 then runs its verdict runs as a parity check: on complex code, the AZRI arm must match the zero repair rounds of the Python and C++ arms. A difference in repair cycles is not measurable on this chain, and the result says so.

**Result of `calib-3` (run as `exch-calib-3`, 2026-12-11; `Docs/measurements/2026-12-07-p3.md`, "Results: exch-calib-3").** It did not pass:
- All 16 steps were first-pass green, with 0 repair rounds.
- Every model and arm passed 750/750 hidden cases in round 1, on a state 0 of 1,441 lines of Python and 1,948 of C++.
- The levers are spent, and the verdict runs are a parity check, as stated above.
- The generated cases still found a reference bug that the hand cases had missed. A pegged order that filled during its re-price crashed both references; S2-1b-3 fixed it.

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
5. S2-2c: `gen-cases` and the generated cases of steps 1–4 (§4, first lever); then `calib-2` (did not pass).
6. S2-1b: the larger state 0 (§4, second lever). S2-1b-1 adds pegged orders, minimum quantity and position limits; S2-1b-2 adds borrow interest. Then S2-2r rebases the references of steps 1–4 and the grammar `gen.json`. The manager makes the generated cases again and runs `calib-3`.
7. S2-3: steps 5–12, written on the larger state 0, with their hidden cases also generated by `gen-cases`. S2-3a holds steps 5–8 and raises the chain limit to 12 steps; S2-3b holds steps 9–12.

**Join:**
1. S2-4: the AZRI state 0, written on the larger state 0, and the AZRI reference of every step. It needs M1-3 and COL1-3.
2. The runs `exch-1a`, `exch-1b` and `exch-1c` (seeds 1–3): python, cpp and azri-compact arms on Sonnet and Haiku.

**S2-4 lands in parts.** The AZRI references are too large for one card: state 0 alone is about 56 KB in Python, and 12 steps of edits come on top.
- S2-4a adds the optional key `refs_through` to `chain.json` (`bench/ai/chains.hpp`). `{"azri": k}` says that the chain's AZRI references exist for steps 1..k only, with 0 ≤ k < 12.
- A step after k must have no AZRI reference, so a gap is always declared, never an accident.
- Gate 9 checks the AZRI states through step k only.
- `azri_ai_bench run` refuses an AZRI arm on the chain while the key stands.
- `gen-cases` compares Python and C++ as before.
- S2-4b is the AZRI state 0 of `exchange`, with `azri` in its `languages.json` and `refs_through {"azri": 0}` in `exchange-chain`.
- S2-4c and the cards after it add the steps in groups. Each card raises k to its last step.
- The card that adds step 12 removes the key. Then every step has its AZRI reference and the runs of item 2 can start.

Each card declares `git diff --check` as its validation.

## 7. Measurement and decision

The verdict is H-LH1–6 in the plan's order, per model, over the three labels:
- First: repair rounds per unit and per step (H-LH1).
- Then: the stage profile (H-LH5), and escaped and regressed failures.

Tokens and cost are reported, and never decide.
