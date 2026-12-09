# exchange-chain

The chain of S2 (`Docs/specs/2026-12-09-azri-complex-app.md` §3) over the project `exchange` (state 0 from S2-1, 6dac486; languages python and cpp, `bench/ai/projects/exchange/languages.json`). Step k starts from the program as step k-1 left it. The format is the one `bench/ai/chains.hpp` loads, in the directory form of B1: `chain.json`, one directory per step with `task.json`, `visible.json`, `hidden.json` and `ref/python/*.edits`, `ref/cpp/*.edits` (no `ref/azri`: the project lists no azri; the AZRI references come with S2-4).

## Plan: the 12 steps

The mix is fixed by S2 §3 and was fixed before any step was written: 3 cross-cutting rule (CC), 2 representation change (RC), 3 interacting feature (IF), 2 bugfix by symptom (BF), 2 requirement change (RQ), the kinds of `Docs/specs/2026-12-08-azri-scale-chains.md` §3. No two neighbouring steps have the same kind. No step is tuned to a language. Each step aims at a model error that S2 §2 lists.

| step | kind | the feature or rule it changes |
|---|---|---|
| 1 | CC | owners: `owner <name> <owner>` gives accounts a shared owner, and every rule that compares the accounts of two orders (self-trade prevention, fill-or-kill, the uncross) compares their owners |
| 2 | BF | a limit buy that trades below its limit keeps the price improvement reserved; after each trade it must reserve exactly what its remaining quantity needs at its limit (symptom given in `portfolio`) |
| 3 | IF | market-to-limit orders (`mtl` in place of the price): they sweep like a market order and the remainder rests as a limit at the last trade price, reserving by the rule of step 2 (self-trade prevention by owner of step 1 applies in the sweep) |
| 4 | RC | every change of an order's status goes through one place that records it; new report `history <id>` |
| 5 | CC | price band: with `band <sym> <bps>`, no order of the instrument trades, rests or triggers at a price more than <bps> basis points from the mark (entry, matching, amend, the uncross, stop activation) |
| 6 | RQ | step 3's rule changes: a market-to-limit remainder rests at the price of its first trade, not its last |
| 7 | IF | trailing stops (`trail=<distance>`): the stop follows the mark; uses the band of step 5, the history of step 4 and the owners of step 1 |
| 8 | BF | an amend that loses priority re-enters without the activation checks (an account in margin call raises a buy, the band of step 5 is skipped); symptom given in the output of `amend` |
| 9 | CC | collateral haircut: with `haircut <sym> <bps>`, a base asset counts in equity at its mark less the haircut, per asset, rounded down; binds every use of equity (portfolio, withdraw and borrow checks, status recompute, liquidation) |
| 10 | RC | an account's reservations are no longer stored but derived from its open orders; new report `reserved <name>` lists what each open order reserves |
| 11 | IF | `group <owner>`: the combined portfolio of an owner's accounts, using the owners of step 1, the haircut of step 9 and the reservations of step 10 |
| 12 | RQ | step 5's rule changes: the band is measured from the instrument's reference price instead of the mark |

The task categories are `feature` for CC, IF and RQ, `bugfix` for BF and `refactor` for RC.

**Open prerequisite for S2-3.** `chain.json` holds 3 to 10 steps (`load_chains`, `bench/ai/chains.hpp`; gate 7). Steps 1-4 fit. The twelve steps of the plan need the limit raised to 12 before steps 11 and 12 are added.

## Steps 1-4 (S2-2)

| step | kind, category | prompt names | the hidden cases also reach |
|---|---|---|---|
| 1 | CC, feature | `owner` | `buy`, `sell` (self-trade prevention, fill-or-kill, IOC, market and iceberg orders), `amend`, `phase` (the uncross, the resume of a halt), stop triggers, `snapshot`, `restore`, `fees`, `book`, `trades`, `portfolio`, `order` |
| 2 | BF, bugfix | `portfolio` | `withdraw`, `repay`, `buy` (insufficient funds), `amend`, `phase` (the uncross, the resume of a halt), stop triggers, `fees`, `owner`, `book` |
| 3 | IF, feature | `buy`, `sell` (the `mtl` price) | `amend`, `cancel`, `phase` (auction rejection, the resume of a halt), stop triggers, `clock` (expire), `owner`, `fees`, `withdraw`, `book`, `order`, `portfolio` |
| 4 | RC, refactor | `history` | every command that changes a status: `buy`, `sell`, `cancel`, `amend`, `clock`, `phase`, `snapshot`, `restore`, liquidation after `borrow` and trades, self-trade prevention, fill-or-kill, stop triggers, `mtl` |

Each step has 2 visible cases and 20 more hidden cases; every hidden case script ends with `audit`, and at least 8 of each step's hidden cases reach commands its prompt does not name. Each step's `hidden.json` also carries every case of the step before it (step 1: the project's `cases.json`) unchanged. No step of 1-4 changes a carried case, so none has a `retire.json`.

Each rule a step adds is stated once in the header comment of `commands.py` and `commands.hpp`, with the same text in both:
- step 1: the paragraph of `owner` under COMMANDS;
- step 2: the last sentence of the settlement paragraph under ORDERS;
- step 3: the paragraph on `mtl` under ORDERS;
- step 4: `history <id>` under REPORTS.

## Notes

- **Rule 1.** Every rule a hidden case checks is in the prompt of its step or an earlier one, or in the header of state 0.
- **Cases that later steps must not change.** No case of steps 1-4 observes a leftover reservation of a limit buy that traded below its limit or paid less than the larger fee (step 2 changes it), and none amends a buy of an account in margin call so that it loses priority (step 8 changes it).
- **Step 2 is a defect of state 0.** The header of state 0 says what an order reserves at activation and that a finished order releases the rest; it never says that a resting buy keeps the improvement. No carried case shows it: `stop-limit-buy-rests-after-trigger` keeps 2 USD too many reserved, but only `audit` follows.
- **Step 3 cannot cross the book.** A sell remainder rests only when no bid is left. A buy remainder rests only when its leftover reservation covers it at the last price. When the budget stops the sweep, that price is at most the next ask, and one more unit there costs more than the budget, so the remainder is cancelled.
- **Step 4 records `new` on an amend that loses priority.** The header of state 0 says such an amend enters again like a new order; the prompt of step 4 says the order becomes `new` again before it re-enters.
- **Hand-traced.** The sandbox of S2-2 runs no python, compiler or cmake. Every expected stdout was traced by hand from the stated rules; each case is kept small for that reason. `validate` (the repository quality gate) builds both references of every step and compares every case byte for byte.
