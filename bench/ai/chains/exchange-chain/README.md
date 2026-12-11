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
| 5 | CC | price band: with `band <sym> <bps>`, no order of the instrument trades, rests or triggers at a price more than <bps> basis points from the mark (entry, matching, the re-entry of an amend, the uncross, stop activation) |
| 6 | RQ | step 3's rule changes: a market-to-limit remainder rests at the price of its first trade, not its last |
| 7 | IF | trailing stops (`trail=<distance>`): the stop follows the mark; uses the band of step 5, the history of step 4 and the owners of step 1 |
| 8 | BF | an amend that loses priority re-enters without the activation checks (an account in margin call raises a buy, the band of step 5 is skipped); symptom given in the output of `amend` |
| 9 | CC | collateral haircut: with `haircut <sym> <bps>`, a base asset counts in equity at its mark less the haircut, per asset, rounded down; binds every use of equity (portfolio, withdraw and borrow checks, status recompute, liquidation) |
| 10 | RC | an account's reservations are no longer stored but derived from its open orders; new report `reserved <name>` lists what each open order reserves |
| 11 | IF | `group <owner>`: the combined portfolio of an owner's accounts, using the owners of step 1, the haircut of step 9 and the reservations of step 10 |
| 12 | RQ | step 5's rule changes: the band is measured from the instrument's reference price instead of the mark |

The task categories are `feature` for CC, IF and RQ, `bugfix` for BF and `refactor` for RC.

**Prerequisites for S2-3 (done).** `chain.json` holds 3 to 12 steps (`load_chains`, `bench/ai/chains.hpp`; gate 7), enough for the twelve steps of the plan, and the carry of hidden cases is implicit (see below), so steps 5-12 list their own cases only: with every carried case repeated, `hidden.json` of step 4 was 1,384,733 bytes (measured 2026-12-11; step 12 would be about 4 MB), more than a worker can write or a review packet (256 KiB) can hold.

## Steps 1-4 (S2-2)

| step | kind, category | prompt names | the hidden cases also reach |
|---|---|---|---|
| 1 | CC, feature | `owner` | `buy`, `sell` (self-trade prevention, fill-or-kill, IOC, market and iceberg orders), `amend`, `phase` (the uncross, the resume of a halt), stop triggers, `snapshot`, `restore`, `fees`, `book`, `trades`, `portfolio`, `order` |
| 2 | BF, bugfix | `portfolio` | `withdraw`, `repay`, `buy` (insufficient funds), `amend`, `phase` (the uncross, the resume of a halt), stop triggers, `fees`, `owner`, `book` |
| 3 | IF, feature | `buy`, `sell` (the `mtl` price) | `amend`, `cancel`, `phase` (auction rejection, the resume of a halt), stop triggers, `clock` (expire), `owner`, `fees`, `withdraw`, `book`, `order`, `portfolio` |
| 4 | RC, refactor | `history` | every command that changes a status: `buy`, `sell`, `cancel`, `amend`, `clock`, `phase`, `snapshot`, `restore`, liquidation after `borrow` and trades, self-trade prevention, fill-or-kill, stop triggers, `mtl` |

Each step has 2 visible cases and 20 more hidden cases; every hidden case script ends with `audit`, and at least 8 of each step's hidden cases reach commands its prompt does not name. The carry is implicit (`bench/ai/chains.hpp`): a step's `hidden.json` holds the step's own cases only (new cases, and `<name>-s<k>` for each case it retires), and the loader gives the step the hidden set of the step before it (step 1: the project's `cases.json`) without the retired names, then the file's cases. The files of steps 1-4 written before this rule still repeat every carried case, which the loader accepts and counts once; the manager's `gen-cases` run on the host after accept writes the own cases only and shrinks them. No step of 1-4 changes a hand-written carried case; the generated cases that step 2 retires are in its `retire.json`.

Each rule a step adds is stated once in the header comment of `commands.py` and `commands.hpp`, with the same text in both:
- step 1: the paragraph of `owner` under COMMANDS;
- step 2: the last sentence of the settlement paragraph under ORDERS;
- step 3: the paragraph on `mtl` under ORDERS;
- step 4: `history <id>` under REPORTS.

## Step 5 (S2-3a)

| step | kind, category | prompt names | the hidden cases also reach |
|---|---|---|---|
| 5 | CC, feature | `band` | `buy`, `sell` (limit, market, `tif=FOK`, `min`, `peg`, stop-limit and stop-market triggers, `mtl`), `phase` (the uncross, the resume of a halt), `amend` (the re-entry), `owner` (self-trade prevention inside the band), `limit`, `snapshot`, `restore`, `history`, `book`, `order`, `portfolio` |

Step 5 starts from state_4 and adds the price band of plan row 5. It has 2 visible cases and 21 hidden cases. Every hidden script ends with `audit`, and 20 of the 21 reach commands the prompt does not name (all but `band-errors`). `hidden.json` holds the step's own cases only; the carry is implicit. A script that never sets a band keeps band 0, where every price is inside, so no carried case changes and there is no `retire.json`.

**Where the rule is stated.** The paragraph of `band <sym> <bps>` under COMMANDS in the header of `commands.py` and `commands.hpp`, after `interest`, with the same text in both. The references change `book` (the band of an instrument), `matching` and `commands` (`band`). In `matching`:
- `in_band` holds the rule itself;
- `activate` makes the activation check;
- `match` stops at a level outside the band;
- `fok_quantity` does the FOK/min counting;
- `reprice_order` makes the re-pricing cancel;
- the top of `uncross` makes the uncross cancels;
- `finish_entry` gives an order the band cancelled only its line.

**Bindings to the larger state 0.**

| feature | binds | how |
|---|---|---|
| peg | yes | A pegged order's computed price is checked at activation, and the rejected order shows it (`band-peg-entry-reject`). Re-pricing cancels a pegged order whose new price is outside the band, before the funds check (`band-peg-reprice-cancel`). |
| min | yes | It counts only the crossing levels inside the band at the mark of the activation (`band-min-market-counts-in-band`). FOK counts the same way (`band-fok-sell`). |
| limit | yes | The position limit is checked before the band, so its reason wins; the band is checked before the funds (`band-position-limit-first`). |
| interest | no | An accrual changes a debt only; the mark, which the band follows, moves only with trades. |

**Bindings to steps 1-4.**

| step | how the band binds it |
|---|---|
| 1 owners | Matching ends at a level outside the band before self-trade prevention looks at it (`band-before-self-trade`). Inside the band, owners are told apart as before (`band-owner-stp-inside`). FOK and min count the orders of other owners inside the band. |
| 2 reservation | A buy the band cancels releases what it still reserves, like every finished order. In `band-moves-with-trade` alice shows reserved 0 after a trade below her limit. |
| 3 mtl | An `mtl` order has no price at activation. The band stops its sweep, and the remainder is cancelled; it does not rest (`band-mtl-remainder-cancelled`). |
| 4 history | The rejection and the cancels go through the one place: `new stop-waiting triggered rejected` (`band-stop-limit-trigger-reject`), `new resting new cancelled` (`band-amend-reentry-cancel`). |

**Details the step settles** (stated in the header and the prompt):
- The band is lo..hi, with the width mark*b/10000 rounded down. Both ends are inside: at mark 101 and 100 bps the band is 100..102 (`band-auction-entry-rounding`).
- Activation checks, in this order: the two account checks, the position limit, the band, then the funds. The band check applies at entry in the auction too.
- A stop order is not activated at entry, so its limit is checked at its trigger, with the mark of the trigger (`band-stop-limit-trigger-reject`, `band-uncross-then-trigger`).
- Matching checks a level before it looks at the level's first order, so before self-trade prevention and before a market buy's budget.
  - After a trade at P the mark is P, so the level being traded stays inside the band. The band stops a sweep only when the sweep reaches a new level, and the band moves with each trade (`band-moves-with-trade`, `band-market-sell-sweep-down`).
  - The stopped order prints only its usual last line, `order <id> cancelled`.
- The uncross cancels come after `phase <sym> continuous` and before `uncross ...`, in id order, at the mark before the uncross (`band-uncross-cancels-outside`). Stop-waiting orders are not in the book, so the uncross does not cancel them.
- Setting a band cancels nothing. An order resting outside the band stays there, and a taker's matching stops before its level, until the order is cancelled, the band moves back over it, or an uncross cancels it (`band-ask-below-band`).

**Exclusions (Rule 1).**
- **An amend to a price outside the band.** The prompt says that an amend checks no band, just as state 0 repeats no activation check for an amend. Step 8 changes the amend, so no hand-written case of step 5 amends an order to a price outside the band (`band-amend-reentry-cancel` amends to a price inside it). A generated case may do it: its output follows the prompt, and step 8 retires the generated cases it changes.
- **FOK and min on an order with a price.** A crossing level outside the band comes before every crossing level inside it, so the band ends such a matching either way. The in-band counting shows only for a market order with `min`, and no case relies on more.

**Generated cases.**
- `gen.json` has the template `band {symbol} {bps}` from step 5 on (weight 4; pool `bps`: 0, 200, 300, 500, 1000).
- `tests/ai_gen_cases_test.cpp` checks that `band` appears from step 5 on and not before.
- No generated case was added. The manager regenerates them on the host.

**Hand-traced.** The worker sandbox of this card could not read the materialized state_4. The FIND blocks were written against state 0 plus the step 1-4 edits, anchored on lines those edits leave unchanged or copied from their REPLACE text. The quality gate applies them and checks every case byte for byte.

## Step 6 (S2-3a)

| step | kind, category | prompt names | the hidden cases also reach |
|---|---|---|---|
| 6 | RQ, feature | `buy`, `sell` (the `mtl` price), `band` | `book`, `portfolio`, `order`, `history`, `trades`, `amend`, `cancel`, `owner` (self-trade prevention in the sweep), `fees`, `limit`, `withdraw`, `clock` (expire), `phase` (the resume of a halt, the uncross), `snapshot`, `restore`, stop triggers, iceberg makers |

Step 6 starts from state_5 and changes the rule of plan row 3, as plan row 6 says. An `mtl` remainder now rests at the price of its first trade, not its last. The step has 2 visible cases and 24 hidden cases. 21 are new and 3 are retired carried cases added again as `-s6` (below); `hidden.json` also repeats the 2 visible cases. Every hidden script ends with `audit`, and all 21 new cases reach commands the prompt does not name.

**The rule** (task prompt; header of `commands.py` and `commands.hpp`, same text):
- The sweep is unchanged.
- With quantity left after at least one trade, the remainder becomes a GTC limit order at the price of its first trade. It reserves what a limit order of its remaining quantity reserves at that price (step 2's rule), releases the rest, and rests at the back of that level.
- It is cancelled instead, `order <id> cancelled`, in three cases:
  - it did not trade (as before);
  - it is a buy whose leftover reservation does not cover its remaining quantity at the first price;
  - the first price is outside the band at that moment, the mark being the last trade's price.
- The band case is new. At step 5 the rest price was the mark, which is always inside the band.
- The band check and the reservation check both lead to the same cancel and the same line, so their order shows nowhere.
- The statuses are those of step 3, so `history` shows the same sequence (`new partially-filled ...`).

**Where the rule is stated.**
- **Header.** The rule replaces step 3's sentence in the paragraph on `mtl` under ORDERS of the header of `commands.py` and `commands.hpp`, from "it becomes a GTC limit order at the price of its last trade" to "otherwise it is cancelled".
- **`book`.** The references give `Order` the field `first_price`: the price of its first trade as taker, 0 before it.
- **`matching`.**
  - `match` sets `first_price` after the taker's first trade.
  - `limit_from_market` (step 3) checks the band with `in_band` (step 5) and the reservation at `first_price`, and sets the price only when both pass, so a cancelled remainder keeps `price market` in `order <id>`.
- Only `book`, `matching` and `commands` change.

**The book stays uncrossed.**
- A sell remainder rests only when no bid is left.
- A buy sweep stops when no ask is left or when its budget cannot pay one more unit at level P.
  - If P is the first trade price, one unit at P with the taker fee already costs more than the leftover, and the reservation at P uses the larger fee, so the remainder is cancelled.
  - Otherwise the first price is below P, and P is at most every ask left.
- So a resting buy remainder is below every ask (`mtl-budget-rests-at-first-price`).

**Bindings to steps 1-5.**

| step | how the first price binds it |
|---|---|
| 1 owners | Self-trade prevention by owner cancels a level's order before any trade, so the first trade price can be past the first level visited (`mtl-owner-self-trade-first-trade-price`). When it cancels the only order the sweep meets, the `mtl` order made no trade and is cancelled (`mtl-self-trade-only-no-trade-cancelled`). |
| 2 reservation | The remainder reserves exactly the need at the first price, with max(maker, taker) (`mtl-first-price-max-fee-reservation`). After a later fill as maker, it is the need of what is left; the leftover is released when the order is filled (`mtl-first-price-filled-as-maker-fees`). The amount released at rest shows in `withdraw` (`mtl-first-price-withdraw-released`). |
| 3 mtl | The budget can now leave enough to rest at the first price where the last price would have cancelled it (`mtl-budget-rests-at-first-price`), and a remainder can still be cancelled at the first price (`mtl-budget-too-small-at-first-price`). With all trades at one price nothing changes (`mtl-one-price-unchanged-trades`). |
| 4 history | The statuses do not change: `history 3 new partially-filled cancelled` (`mtl-first-price-history-fill-cancel`), and `new cancelled` for a band cancel (`mtl-band-cancels-first-price-buy`). |
| 5 band | The band is measured at the mark of the last trade. A first price outside it cancels the remainder, for a buy (`mtl-band-cancels-first-price-buy`) and for a sell (`mtl-band-cancels-first-price-sell`); one inside it rests (`mtl-band-first-price-inside-rests`). A sweep that the band stops is cancelled as at step 5 (`band-mtl-remainder-cancelled` keeps its output). |

**Bindings to the larger state 0.**

| feature | binds | how |
|---|---|---|
| limit | yes | The remainder at the first price counts as an open buy for the position limit (`mtl-first-price-counts-limit`). |
| peg, min | no | `mtl` with `peg` or `min` stays excluded (section "The larger state 0"). A pegged order is never an `mtl` order, so `first_price` does not matter for it. |
| interest | no | An accrual changes a debt only. |

**Exclusions (Rule 1).**
- No hand-written case of step 6 amends an `mtl` remainder to a price outside the band. Step 5 already left that out, because step 8 changes the amend.
- `mtl` with `peg` or `min` stays excluded, as in section "The larger state 0".

**Carried and retired.** Every carried hand-written case that uses `mtl` was checked:
- the cases of step 3, including its visible cases;
- `history-mtl` and `history-mtl-amended` of step 4;
- `band-mtl-remainder-cancelled` of step 5;
- `cases.json` and the hidden cases of steps 1-2, which use `mtl` nowhere, since `mtl` comes from step 3.

The output changes only where a remainder rested after trades at two or more prices. That happens in three cases, listed in `retire.json` and added again as `<name>-s6`:
- `mtl-remainder-rests-at-last-price`: the bid is at 100, not 102, and `order 3` shows price 100;
- `mtl-sell-rests`: the ask is at 99, not 98;
- `mtl-rest-triggers-stop`: bob's remainder rests at 100. The mark is still 98, so carol's stop triggers as before.

The other carried `mtl` cases trade at one price, fill, or are cancelled, so they keep their output. The name `mtl-remainder-rests-at-last-price-s6` keeps the retired name, as the `-s<k>` rule requires.

**Generated cases.** The card's sandbox could not run the references, so its `retire.json` listed every carried generated case whose script contains an `mtl` order, 60 names (`gen-1-3-*`, `gen-1-4-*` and `gen-1-5-*`; `gen.json` emits `mtl` from step 3 on, so the generated cases of steps 1 and 2 and their `-s2` copies have none).

The manager's `gen-cases` run on the host after accept (seed 1) recomputed them. Only 4 changed their output: `gen-1-4-3`, `gen-1-4-5`, `gen-1-5-12` and `gen-1-5-18`. They stay in `retire.json` and are added again as `-s6`; the other 56 names were dropped. Step 6 also has its own 20 generated cases, `gen-1-6-1`..`gen-1-6-20`.

**Hand-traced.** Every expected stdout was traced by hand from the header and the prompts of steps 1-6. The FIND blocks are whole lines of state_5: step 3's REPLACE text (`limit_from_market`, the `mtl` field, the header sentence) and the line `after_fill(ex, inst, resting, qty)` of `match`, each of which occurs once.

## Step 7 (S2-3a)

| step | kind, category | prompt names | the hidden cases also reach |
|---|---|---|---|
| 7 | IF, feature | `buy`, `sell` (the option `trail=`), `order`, `book`, `history`, `cancel`, `amend`, `snapshot`, `restore` | `portfolio`, `trades`, `owner` (self-trade prevention after the trigger), `band` (the activation and the sweep of a triggered trailing stop), `limit`, `fees`, `clock` (expire), `withdraw`, `borrow` (liquidation), `phase` (the uncross, the halt and its resume), pegged orders, IOC and iceberg triggers, `mtl` (refused) |

Step 7 starts from state_6 and adds the trailing stops of plan row 7. It has 2 visible cases and 21 hidden cases of its own; `hidden.json` also repeats the 2 visible cases. Every hidden script ends with `audit`. 15 of the 21 reach a command the prompt does not name (`portfolio`, `trades`, `owner`, `band`, `limit`, `fees`, `clock`, `withdraw`, `borrow`), and 3 more (`trail-halt-resume`, `trail-auction-uncross-trigger`, `trail-rejected-shows-stop`) reach only `phase`, which the prompt names as phases, not as a command. `trail=` is opt-in: a script without it prints what it printed before, so no carried case changes and there is no `retire.json`.

**Where the rule is stated.** The paragraph "Trailing stops" under ORDERS of the header of `commands.py` and `commands.hpp`, after the paragraph on pegged orders, with the same text in both. The references change:
- `book`: the field `trail` of an order, 0 when it is no trailing stop;
- `commands`: the option, its refusals and the first stop in `cmd_order`;
- `phases`: `follow_mark`, called in `check_stops` after `reprice` and before a trigger is looked for;
- `report`: `order_line` appends ` trail <distance> stop <stop>` for a trailing stop.

`matching` does not change: a triggered trailing stop is activated by the existing code, with every check of steps 1-6.

**Bindings to steps 1-6.**

| step | how the trailing stop binds it |
|---|---|
| 1 owners | After its trigger the order matches with self-trade prevention by owner. In `trail-owner-stp-after-trigger`, alice's triggered sell cancels the bid of bob (both owned by `firm`) and trades with carol. |
| 2 reservation | A triggered trailing stop-limit buy is activated as a limit buy, so step 2's rule applies to it after each trade. No case reports its reservation (`trail-ioc-remainder-cancelled` cancels its remainder at once). The rule shows on the plain maker bid that a triggered trailing sell trades with in `trail-fees-open-orders` (`reserved 999`). |
| 3 mtl, 6 first price | An `mtl` order takes no `trail=` (`trail-errors`), so the first price of step 6 never meets a trailing stop. |
| 4 history | Every status change goes through the one place: `new stop-waiting triggered rejected` (band, position limit, funds), `new stop-waiting cancelled` (cancel, liquidation), `new stop-waiting expired`, `new stop-waiting triggered resting filled` (`trail-amend-after-trigger`), `new rejected` (`trail-rejected-shows-stop`). A move of the stop records nothing. |
| 5 band | A triggered trailing stop-limit is checked at the mark of its trigger. In `trail-band-limit-at-trigger-mark` the band is 100..104 at mark 102: the limit 99 is rejected, and 103, in the same cascade, rests. The sweep of a triggered trailing stop-market ends at a level outside the band (`trail-band-stops-triggered-sweep`). |

**Bindings to the larger state 0.**

| feature | binds | how |
|---|---|---|
| peg | yes | Each round of the stop check re-prices first, then moves the stops. In `trail-peg-reprice-before-trail` the uncross trades at 104, then carol's pegged buy is re-priced to 100 and trades at 100. Alice's sell stop follows mark 100 and stays 99; with the mark 104 of the uncross it would have become 100 and triggered. |
| limit | yes | A waiting trailing stop is an open order of its side. The position limit is checked at its trigger, with the other open orders of the account (`trail-position-limit-at-trigger`). |
| min | no | `trail=` cannot go with `min=`. |
| interest | no | An accrual changes no mark. |

**Details the step settles** (stated in the header and the prompt):
- The first stop is set when the order is created, before the checks that can reject it, from the mark of that moment. A sell's first stop is never below 1, and a rejected order shows its stop (`trail-rejected-shows-stop`: mark 3, distance 5, stop 1).
- The stop moves in each round of the stop check, after the re-pricing and before a trigger is looked for, in id order. The prices of a sweep before the round do not count (`trail-sell-sweep-mark-at-check`, `trail-buy-sweep-mark-at-check`: after a sweep over 104 and 102 the sell stop with distance 5 is 97, not 99).
- In a cascade each round moves the stops with the mark of that round (`trail-cascade-two-trailing`).
- In the auction and halted phases the stop stays. An order entered there takes its first stop from the mark, and the stop moves at the stop check after the uncross or at the resume (`trail-auction-uncross-trigger`, `trail-halt-resume`). The stop check runs only in the instrument of the command (`trail-other-instrument-unmoved`).
- After the trigger the stop no longer moves (`trail-amend-after-trigger`, `trail-display-rests-after-trigger`). Restore runs no stop check; the restored stop is the snapshot's (`trail-snapshot-restore`).
- A waiting trailing stop reserves nothing, so its base can be withdrawn; the trigger then rejects it, `insufficient funds` (`trail-withdraw-then-rejected`). It keeps `fees` refused while it waits (`trail-fees-open-orders`).

**Exclusions (Rule 1).**
- **An amend that loses priority.** Step 8 changes the amend, so no hand-written case amends a triggered trailing stop so that it loses priority. `trail-amend-after-trigger` lowers the quantity at the same price.
- **Combinations.** `trail=` with `stop=`, `peg=` or `min=`, and `mtl` with `trail=`, are refused, so no case and no template combines them.

**Generated cases.**
- `gen.json` has two templates from step 7 on, `{side} {account} {symbol} {qty} {price} trail={trail}` (weight 5) and `{side} {account} {symbol} {qty} market trail={trail}` (weight 3). The pool `trail` is 1..6, so with prices 94..106 a sell's first stop is never clamped.
- `tests/ai_gen_cases_test.cpp` checks that ` trail=` appears from step 7 on and not before.
- The card added no generated case. The manager's `gen-cases` run on the host after accept (seed 1) gave step 7 its 20 own generated cases, `gen-1-7-1`..`gen-1-7-20`; the two references agreed on every script (0 skipped), and no carried generated case changed its output (0 retired).

**Hand-traced.** The worker sandbox of this card could not read the materialized state_6 or run the references. Every expected stdout was traced by hand from the header and the prompts of steps 1-7. The FIND blocks are whole lines of state_6 that occur once:
- lines of state 0 that steps 1-6 leave unchanged: the `min_qty` lines, the end of the paragraph on pegged orders, `order_line`, `reprice` in `check_stops`, and the option bounds and names;
- step 3's REPLACE lines `if mtl and key == "stop":` and `if (mtl && key == "stop") {`.

## Step 8 (S2-3a)

| step | kind, category | prompt names | the hidden cases also reach |
|---|---|---|---|
| 8 | BF, bugfix | `amend`, `history`, `portfolio` (the symptom), and in its script `borrow`, `deposit`, `buy`, `sell`, `phase` | `limit`, `band`, `owner` (self-trade prevention at the re-entry), `buy`, `sell` (`mtl`, `trail=`, `peg=`, `display=`), `phase` (the amend in the auction, the uncross), `snapshot`, `restore`, `book`, `order`, `trades` |

Step 8 starts from state_7 and fixes the defect of plan row 8. It has 2 visible cases and 21 hidden cases of its own; `hidden.json` also repeats the 2 visible cases. Every hidden script ends with `audit`, and 19 of the 21 own cases reach a command the prompt does not name (`limit`, `band`, `owner`, `book`, `order`, `trades`, `snapshot`, `restore`); `amend-margin-call-keeps-priority` and `amend-after-liquidation` use only commands of the prompt's script.

**The defect and the symptom.** The header of state 0 says an amend that loses priority enters again like a new order with its id, yet its last sentence let the amend repeat neither the two account checks nor the position limit, and step 5 added that it checks no band. So an account in margin call raises a buy, an amend takes an account past its position limit, and an amend puts an order outside the band. The prompt gives this as a user sees it: in the script of `amend-margin-call-refused`, `amend 3 1 60` prints `order 3 amended` and `order 3 resting` for an account in margin call, and `portfolio alice` shows `USD 100 reserved 60`; it must print `error: account in margin call` and keep `USD 100 reserved 50`.

**Where the fix is.**
- Header of `commands.py` and `commands.hpp`, same text: the last sentence of AMEND is replaced by the rule (the checks of an activation in their order, the first failure refuses the amend, the order stays unchanged, a keep-priority amend makes no check). The amend sentence of the `band` paragraph now says the amend checks its new price against the band as an activation does but is refused (AMEND), so the rule is stated once.
- `matching`: `reentry_refusal` makes `refusal` (the two account checks and the position limit) with the order's quantity set to the new one for the moment of the check, then `in_band` for the new price; `amend` calls it after the keep-priority branch and before the funds check. Only `matching` and `commands` change.

**Details the step settles** (stated in the header and the prompt):
- A failed check refuses the amend: one line `error: <reason>`, the order unchanged (price, quantity, visible quantity, place, status, reservation, `history`), no stop check, as state 0 already did for `insufficient funds`. A rejected order would make the outcome depend on which check failed first, since the funds check of state 0 refuses.
- The order is that of an activation (step 5): the two account checks, the position limit, the band, then the funds. `amend-margin-call-before-limit` (margin call over the limit; after a deposit ends the margin call, the limit; after the limit is raised, accepted), `amend-limit-before-band`, `amend-band-before-funds`. The refusals an amend already made come first (`amend-pegged-refused-first`: `order 1 is pegged` with a price outside the band).
- The position limit counts the new quantity, the position and the other open orders of the side, not the order's old quantity (`amend-position-limit-other-orders`); for a sell the position is negated (`amend-position-limit-sell`); an iceberg is checked with its whole quantity (`amend-iceberg-position-limit`).
- The band is the one at the mark of the amend (`amend-band-moves-with-mark`), in the auction too (`amend-band-in-auction`). The matching of the re-entry still ends at a level outside the band (`amend-band-then-reentry-cancel`: `history 2 new resting new cancelled`).
- The status at the moment of the amend counts: a restore to an earlier snapshot ends the margin call (`amend-margin-call-auction-restore`, which is refused in the auction first). A sell of an account in margin call is amended (`amend-margin-call-sell-allowed`).
- An amend that keeps priority makes no check: in margin call (`amend-margin-call-keeps-priority`, after a lower price was refused) and past a lowered limit (`amend-limit-lowered-keeps-priority`).
- `account liquidating` never shows at an amend: an account that becomes liquidating has every open order cancelled, so its amend is refused before, `order <id> is cancelled` (`amend-after-liquidation`).

**Bindings to steps 1-7.**

| step | how the checks of the amend bind it |
|---|---|
| 1 owners | The checks come before the re-entry; one that passes meets self-trade prevention by owner as before. In `amend-owner-stp-after-checks` a price outside the band is refused, then the re-entry at 102 cancels carol's ask (same owner) and trades with bob. |
| 2 reservation | A refused amend keeps the reservation step 2 left after a trade below the limit (`USD 9600 reserved 630`); an accepted one reserves for its new price and quantity (`reserved 520`) (`amend-refused-keeps-reservation`). |
| 3 mtl, 6 first price | A remainder resting at its first trade price is checked like any order. In `amend-mtl-remainder-band` the band is 100..102 at mark 101: 99 is refused, 100 with more quantity is accepted, and the kind stays `market-to-limit`. |
| 4 history | A refused amend records nothing: `history 1 new resting new resting` after a refused, an accepted and a keep-priority amend (`amend-refused-history-unchanged`). |
| 5 band | The activation check of step 5 now applies to the new price of the amend; the matching of the re-entry is unchanged. |
| 7 trailing stops | A triggered trailing stop that rests is checked like any order and keeps its stop (`amend-trailing-stop-band`: `history 1 new stop-waiting triggered resting new resting`, `trail 2 stop 102`). A stop-waiting order is refused before the checks, as before. |

**Bindings to the larger state 0.**

| feature | binds | how |
|---|---|---|
| limit | yes | The amend checks the position limit (above). |
| peg | yes | A pegged order is still refused `order <id> is pegged` before any check (`amend-pegged-refused-first`). |
| min | no | The amend makes only the checks the header lists; `min` is checked at activation only, so it is not checked again. No case amends an order with `min`. |
| interest | no | The amend reads only the account's status, whatever set it; a margin call started by an accrual refuses a buy amend like any other. No case relies on it. |

**Exclusions (Rule 1).**
- `account liquidating` at an amend cannot happen (above), so no case shows it.
- No stop check after a refused amend: nothing can show it, because every change of the mark is followed by a stop check and a restore brings back a state whose stop check already ran.
- An amend of an order with `min`: see the table above.

**Carried and retired.** Every carried hand-written case that amends was checked: `amend-decrease-keeps-priority`, `amend-increase-loses-priority`, `amend-price-crosses`, `halt-cancel-and-amend-refused`, `command-errors`, `trades-report-and-order-errors`, `amend-after-partial-iceberg-fill`, `amend-in-auction-and-insufficient` (`cases.json`), `owner-amend-reenters` (step 1), `improvement-withdraw-then-amend`, `improvement-on-amend-reentry` (step 2), `mtl-amend-after-rest` (step 3), `history-amend-loses-priority`, `history-amend-partially-filled`, `history-mtl-amended`, `history-amend-in-auction-and-uncross` (step 4), `band-amend-reentry-cancel` (step 5), `mtl-first-price-amend-reduces` (step 6), `trail-cancel-amend-expire`, `trail-amend-after-trigger` (step 7). None has an account in margin call, a position limit, or a band that the new price of its amend leaves (`band-amend-reentry-cancel` amends to 99, inside 98..102), so none changes its output and none is retired or added again as `-s8`.

**Generated cases.** The card's sandbox could not run the references. Every carried generated case contains an `amend`, so the card's `retire.json` listed all 140 of them, under the names they are carried by. `gen.json` does not change, and the card added no generated case.

The manager's `gen-cases` run on the host after accept (seed 1) recomputed them. 11 changed their output, so the generated scripts do reach the defect: `gen-1-1-5`, `gen-1-4-5-s6`, `gen-1-5-5`, `gen-1-5-10`, `gen-1-6-3`, `gen-1-6-4`, `gen-1-6-8`, `gen-1-6-11`, `gen-1-6-19`, `gen-1-7-3` and `gen-1-7-4`. They stay in `retire.json` and are added again as `-s8`; the other 129 names were dropped. Step 8 also has its own 20 generated cases, `gen-1-8-1`..`gen-1-8-20`. The references agreed on every script (0 skipped).

**Hand-traced.** The worker sandbox of this card could not read the materialized state_7 or run the references. Every expected stdout was traced by hand from the header and the prompts of steps 1-8. The FIND blocks are whole lines of state_7 that occur once:
- lines of state 0 that steps 1-7 leave unchanged: the `def amend` line and the `reservation` line of `amend` (`const Int need = ...` in C++), and the last two lines of AMEND in the header;
- step 5's REPLACE lines, the end of the `band` paragraph.

## Step 9 (S2-3b)

| step | kind, category | prompt names | the hidden cases also reach |
|---|---|---|---|
| 9 | CC, feature | `haircut`, `portfolio`, `borrow`, `withdraw`, `clock` (interest), `snapshot`, `restore`, the phases, the rejected buy of an account in margin call | `order`, `history`, `amend`, `owner` (self-trade prevention), `band`, `limit`, `repay`, `trades`, `fees`, `book`, `cancel`, `mtl`, stop orders, expiry, the uncross, the halt and its resume |

Step 9 starts from state_8 and adds the collateral haircut of plan row 9. It has 2 visible cases and 21 hidden cases of its own; `hidden.json` also repeats the 2 visible cases. Every hidden script ends with `audit`. 13 of the 21 reach a command the prompt does not name (`order`, `history`, `amend`, `owner`, `band`, `limit`, `repay`, `trades`, `fees`, `book`, `cancel`, or the `mtl` price); the other 8 are `haircut-errors`, the four withdraw and borrow cases, `haircut-interest-starts-margin-call`, `haircut-uncross-mark` and `haircut-snapshot-restore`. A script that never sets a haircut keeps haircut 0, where an asset counts n*m and the withdraw check loses value(n) - value(n - a) = a*m as before, so no carried case changes and there is no `retire.json`.

**Where the rule is stated.** The paragraph of `haircut <sym> <bps>` under COMMANDS in the header of `commands.py` and `commands.hpp`, after the `band` paragraph, with the same text in both. The equity sentence of RISK and the withdraw sentence point to it instead of restating it. The references change:
- `book`: the field `haircut` of an instrument, 0 when there is none;
- `risk`: `held_value` holds the rule (the value of a base balance less the haircut, rounded down); `equity` sums it per instrument; `asset_value` takes the account and returns what the withdrawal takes off: `held_value` of the balance less `held_value` of what is left;
- `commands`: the command, and the withdraw check passes the account.

C++ computes `value*(10000 - h)/10000` as `value/10000*keep + value%10000*keep/10000`, which is exact and no product exceeds `value` = balance*mark, the product state 0 already forms; Python uses integers of any size.

**Bindings to the larger state 0.**

| feature | binds | how |
|---|---|---|
| interest | yes | The status recompute after a `clock` runs after the accrual and the expiries and uses the equity with the haircut. In `haircut-interest-starts-margin-call` the accrual of 150 starts a margin call (equity 750, debt 1650; without the haircut 850, active). In `haircut-clock-expiry-then-margin-call` the order expires first, then the margin call, then a buy is rejected. In `haircut-interest-liquidation-history` the accrual of 400 makes the account liquidating (equity 100; without the haircut 600, margin call). |
| limit | yes | The account checks come before the position limit, so a buy of an account the haircut put in margin call is rejected `account in margin call`, and its sell past the limit `position limit` (`haircut-margin-call-before-position-limit`). |
| peg, min | no | Equity reads balances and marks, not the prices of orders, so re-pricing and the `min` count do not change. A liquidation cancels a pegged order like any open order. No case relies on more. |

**Bindings to steps 1-8.**

| step | how the haircut binds it |
|---|---|
| 1 owners | Each account has its own equity, and the owner plays no part in it. In `haircut-owner-equity-per-account` alice is in margin call and bob, of the same owner, is not. Alice's sell is allowed, cancels bob's bid by self-trade prevention, and trades with carol. Her equity after the trade at 99 is 1998 + 633 - 1800 = 831. |
| 2 reservation | The reserved part of the base counts: `ABC 10 reserved 5` still counts 800 (`haircut-reserved-base-counts`). The haircut changes no reservation (`haircut-changes-no-order`). |
| 3 mtl, 6 first price | An `mtl` buy that trades moves the mark, and the value follows it. In `haircut-mtl-trade-starts-margin-call` the trade at 95 gives 950*9000/10000 = 855 and a margin call; without the haircut the equity is 950, active. |
| 4 history | The cancels and expiries the haircut leads to go through the one place: `new resting cancelled`, `new stop-waiting cancelled` (`haircut-interest-liquidation-history`), `new resting expired` (`haircut-clock-expiry-then-margin-call`), `new cancelled` for a queued order (`haircut-halted-liquidation-cancels-queued`). |
| 5 band | The haircut moves no mark, so the band does not move. The account checks come before the band: the buy is rejected `account in margin call`, the sell at 110 outside 95..105 `price band`, and the sell at 104 rests (`haircut-band-account-check-first`). |
| 7 trailing stops | The haircut moves no mark, so no stop moves. A waiting stop order is cancelled by a liquidation like any open order. No case uses `trail=`. |
| 8 amend | An account the haircut put in margin call cannot raise its buy: `error: account in margin call`. An amend that keeps priority passes, and after the haircut is lowered (`account alice active`) the same amend is accepted (`haircut-amend-margin-call`). |

**Details the step settles** (stated in the header and the prompt):
- The formula is v = n*m*(10000 - h)/10000, rounded down per instrument before the sum. n = 3, m = 101, h = 500 gives 287, not 288 (haircut rounded down) and not 287.85 summed. The visible `haircut-portfolio-per-asset` shows equity 414, not 415 (sum rounding). `haircut-two-instruments-borrow` makes the difference decide a borrow: 2*364 < 730.
- The withdraw check uses the equity after the withdrawal, so the new balance is rounded again. In `haircut-withdraw-rounds-balance-after`, v of 2 is 191 and the withdrawal of 1 is refused at debt 383; v of 3 less v of 1 would give 192 and allow it. In `haircut-withdraw-base-refused`, 2 units are refused and 1 is allowed (without the haircut both are allowed).
- The command is accepted in every phase and while orders are open (`fees` is refused then). By itself it changes no order (`haircut-changes-no-order`). Its effect shows at the status recompute right after it: `ok`, then `account <name> <status>` (the visible `haircut-starts-margin-call`), and when the account becomes liquidating, the cancel of each of its open orders (`haircut-liquidation-cancels-orders`). Lowering it ends a margin call. After a liquidation, lowering it makes the account active, but the cancelled orders stay cancelled (`haircut-lowered-after-liquidation`).
- A liquidation cancels the open orders in id order, including a queued `new` order of a halted instrument (`haircut-halted-liquidation-cancels-queued`, `haircut-liquidation-cancels-orders`).
- The mark is the one of the moment. In the auction it is still the reference price, and after the uncross it is the uncross price (`haircut-uncross-mark`: 900, then 810 and a margin call).
- Snapshot and restore carry the haircut, and the restored status is the snapshot's (`haircut-snapshot-restore`).
- `repay` changes the debt and the USD at face value (`haircut-repay-ends-margin-call`).

**Exclusions (Rule 1).**
- Steps 10 and 11 are not this step: reservations stay stored, and there is no `group` report, so no case relies on how they will use the haircut.
- A balance whose value balance*mark does not fit in 64 bits: state 0 already forms that product, and no case comes near it.
- `trail=`, `peg=` and `min=` with a haircut: the haircut changes no price, so no case combines them (see the tables above).

**Generated cases.**
- `gen.json` has the template `haircut {symbol} {cut}` from step 9 on (weight 4; pool `cut`: 0, 500, 1000, 2500, 5000).
- `tests/ai_gen_cases_test.cpp` checks that `haircut` appears from step 9 on and not before. Its loop now runs to step 9.
- The card added no generated case. The manager's `gen-cases` run on the host after accept (seed 1) gave step 9 its 20 own generated cases, `gen-1-9-1`..`gen-1-9-20`; the two references agreed on every script (0 skipped), and no carried generated case changed its output (0 retired), as expected since none sets a haircut.

**Hand-traced.** The worker sandbox of this card could not read the materialized state_8 or run the references. Every expected stdout was traced by hand from the header and the prompts of steps 1-9. Each case that shows a status only the haircut causes was also traced at haircut 0, which gives the other status (see above). The FIND blocks are whole lines of state_8 that occur once:
- lines of state 0 that steps 1-8 leave unchanged: `equity` and `asset_value` in `risk.py`, `risk.cpp` and `risk.hpp`; the withdraw call in `commands`; the equity line of RISK; and the last two lines of the withdraw paragraph in the header;
- step 5's REPLACE lines (`BAND`/`band_bounds`, the `band` usage, `cmd_band`, its handler, the `band` field of an instrument) and step 8's REPLACE lines, the end of the `band` paragraph.

## Step 10 (S2-3b)

| step | kind, category | prompt names | the hidden cases also reach |
|---|---|---|---|
| 10 | RC, refactor | `reserved`, `portfolio`, `withdraw`, `repay`, `audit`, and in its example script `instrument`, `account`, `deposit`, `phase`, `buy`, `sell` | `fees`, `order`, `history`, `book`, `band`, `amend`, `haircut`, `borrow`, `owner`, `clock`, `interest`, `snapshot`, `restore`, `cancel`, `limit`, pegged orders, `mtl`, trailing stops, icebergs, `min`, a stop-market trigger, the uncross, the halt and its resume, liquidation |

Step 10 starts from state_9 and makes the representation change of plan row 10. No reservation is stored any more: what an order reserves is derived from the order whenever it is read, and what an account reserves of an asset is the sum over its orders. The new report `reserved <name>` lists what each open order of the account reserves. The step has 2 visible cases and 21 hidden cases of its own; `hidden.json` also repeats the 2 visible cases. Every hidden script ends with `audit`. 18 of the 21 reach a command the prompt does not name (`fees`, `order`, `history`, `book`, `band`, `amend`, `haircut`, `borrow`, `owner`, `clock`, `interest`, `snapshot`, `restore`, `cancel`, `limit`); `reserved-halted-queued`, `reserved-market-buy-budget` and `reserved-stop-market-buy` use only commands the prompt names (`phase` only in its example script).

**Where the rule is stated.** The paragraph of `reserved <name>` under REPORTS of the header of `commands.py` and `commands.hpp`, after `history <id>`, with the same text in both; the REPORTS line of COMMANDS lists the report. The paragraph points to ORDERS for what an activation reserves and to step 2's sentence for the rule after a trade instead of restating them. The references change:
- `book`: `Order` loses the field `reserved` and `Account` the map `reserved`.
- `accounts`: `order_reservation` holds the rule (an order in the book reserves `reservation` of its side, current price and quantity left; any other order 0); `reserved` sums it over the account's orders and `available` subtracts that sum. `add_reserved`, `reserve` and `release` are gone; `close_order` only ends the order; `settle` moves balances only, so step 2's rule needs no code any more; `asset_lines` takes the exchange.
- `matching`: an activation reserves nothing (its funds check stays). A market buy's budget in `match` and the leftover check of `limit_from_market` read the available USD of the account. The amend (both branches) and `reprice_order` no longer release and reserve; their funds checks add `order_reservation` of the order itself.
- `report`: `reserved_lines`, and the derived reservation in `portfolio` and in the reservations check of `audit`.
- `commands`: the command; `withdraw` and `repay` pass the exchange to `available`.

Snapshot and restore copy the orders, so they need no change. Liquidation, expiry, cancel and the band cancels end orders through `close_order` and need no change either.

**Why the derived reservation equals the stored one.** In state_9 the stored reservation of an order is set or changed only here:
- at activation: `reservation` of its price and quantity left, or for a market buy all available USD;
- at each trade (`settle`): a sell's falls by the quantity, a buy with a price is reset to `reservation` of its quantity left at its price (step 2), a market buy's falls by the cost of the trade;
- when an `mtl` remainder rests: `reservation` at its first price (steps 3, 6);
- at an amend: keep-priority `reservation` of the price and the new quantity, loss of priority `reservation` of the new price and quantity (step 8 refuses before any change);
- at a re-pricing: `reservation` of the new price and the quantity left;
- when the order ends (filled, cancelled, expired, rejected, liquidation, band): 0.

So an order in the book always holds `reservation` of its side, current price and quantity left, and the fees of its instrument cannot change while it is open (`fees` is refused then). A stop-waiting or queued `new` order has reserved nothing yet. A market order is never in the book between two commands. During its sweep the stored budget is the available USD at its activation less the cost of its trades. The derived available USD is the same, because no other order of the account changes its USD reservation while a buy sweeps asks (self-trade prevention cancels asks only). Every read made during a command (the funds checks of an activation, an amend and a re-pricing, the budget, the `mtl` check) sees the same numbers. No reachable state was found where the two differ, so no earlier step shows a defect here, and no output except that of `reserved` changes.

**Bindings to steps 1-9.**

| step | how the derived reservation binds it |
|---|---|
| 1 owners | Reservations are per account; the owner plays no part. In `reserved-owner-self-trade` carol's sell cancels bob's partly filled bid (same owner), and `reserved bob` goes from `reserved bob 1 USD 300` to `reserved bob none`. |
| 2 reservation | The rule after each trade is now the derivation itself: `reserved alice 2 USD 630` in the visible `reserved-partial-fill-own-price`; as maker with fees 10 and 20, `1 USD 2004` for 20 left at 100 (`reserved-maker-partial-fees`); after the uncross, which charges the maker fee, `1 USD 527` (`reserved-uncross-partial`). |
| 3 mtl, 6 first price | An `mtl` buy remainder reserves at its first price, `3 USD 400` after trades at 100 and 102 (`reserved-mtl-first-price`); a sell remainder reserves its quantity left (`reserved-mtl-sell-remainder`). |
| 4 history | The ends of orders go through the one place: `history 1 new resting expired` (`reserved-expiry-history`), `new resting cancelled` after a liquidation by interest (`reserved-interest-liquidation`), `new partially-filled new partially-filled` after a refused and an accepted amend (`reserved-amend-band-refused-accepted`). |
| 5 band | A market buy the band stops is cancelled and shows nothing (`reserved-band-ends-market-sweep`). An amend outside the band is refused and the reservation stays 612 (`reserved-amend-band-refused-accepted`). |
| 7 trailing stops | A waiting trailing stop reserves 0; once triggered and resting it reserves its quantity left (`reserved-trailing-stop-triggered`). |
| 8 amend | A refused amend keeps the reservation; an accepted one reserves for its new price and quantity (612, then 784, in `reserved-amend-band-refused-accepted`). An account in margin call cannot amend its buy, and its sell amend is accepted (`reserved-amend-margin-call-refused`). |
| 9 haircut | The haircut changes no reservation. A liquidation it starts cancels the orders: `reserved alice none` (`reserved-haircut-liquidation`). |

**Bindings to the larger state 0.**

| feature | binds | how |
|---|---|---|
| peg | yes | A pegged buy reserves at its current price: 980 at 98, then 864 for 9 left at 96 after the re-pricing (`reserved-peg-reprice`). |
| limit, min | yes | A buy the position limit rejects and one that `min` cancels reserve nothing (`reserved-limit-min-hold-nothing`). |
| interest | yes | The cancels of a liquidation that an accrual starts end the reservations (`reserved-interest-liquidation`). |

**Details the step settles** (stated in the header and the prompt):
- The line format, the id order, `<asset>` (USD for a buy, the symbol for a sell), amounts of 0 printed, and `reserved <name> none` without an open order (visible `reserved-errors-and-kinds`).
- The errors are those of `portfolio`, in its order (visible `reserved-errors-and-kinds`).
- A stop-waiting order (`reserved-stop-market-buy`) and an order queued `new` in a halted instrument (`reserved-halted-queued`) show 0; the queued order reserves at the resume.
- An iceberg reserves its whole quantity left: 12, then 7 (`reserved-iceberg-whole-left`).
- A market buy may spend the available USD after the account's other orders: 460, so it trades 4 and is cancelled (`reserved-market-buy-budget`).
- `withdraw` and `repay` use the derived available (`reserved-withdraw-after-cancel`, `reserved-repay-amend-keeps-priority`). Snapshot and restore bring the reservation back with the orders (`reserved-snapshot-restore`).

**Exclusions (Rule 1).**
- What an order reserves in the middle of a command (between the start of its activation and its line) shows nowhere, since no report runs there. The prompt states only what a market or `mtl` buy may spend while it matches.
- Steps 11 and 12 are not this step: no case relies on the `group` report.
- `trail=`, `peg=` and `min=` combinations stay excluded as before.

**Carried and retired.** The derived reservation equals the stored one in every reachable state (above). No carried script runs `reserved` as a command: a search of `cases.json` and of every `visible.json` and `hidden.json` of the chain for a script line starting with `reserved` found none. So no carried case changes, and there is no `retire.json`.

**Generated cases.**
- `gen.json` has the template `reserved {account}` from step 10 on (weight 4).
- `tests/ai_gen_cases_test.cpp` checks that `reserved` appears from step 10 on and not before. Its loop now runs to step 10.
- The card added no generated case. The manager's `gen-cases` run on the host after accept (seed 1) gave step 10 its 20 own generated cases, `gen-1-10-1`..`gen-1-10-20`; every one runs `reserved` (90 of them in all), and the two references agreed on every script (0 skipped). No carried generated case changed its output (180 kept, 0 retired), so the derived reservation equals the stored one on all of them too.

**Hand-traced.** The worker sandbox of this card could not read the materialized state_9 or run the references. Every expected stdout was traced by hand from the header and the prompts of steps 1-10. The FIND blocks are whole lines of state_9 that occur once:
- lines of state 0 that steps 1-9 leave unchanged: `reserved`, `available`, `add_reserved`, `reserve`, `release` and `asset_lines` in `accounts`; the `reserved` fields in `book`; the activation, budget, amend and re-pricing lines of `matching`; `reservations_hold`, `portfolio_lines` and `order_line` in `report`; the withdraw and repay checks and the report import in `commands`;
- REPLACE lines of earlier steps: step 2 (`settle`), step 3 (the `matching.py` import), step 4 (`close_order`, `cmd_history`, the `history` entries, the REPORTS line and paragraph, `cmd_report`) and step 6 (`limit_from_market`).

## Step 11 (S2-3b)

| step | kind, category | prompt names | the hidden cases also reach |
|---|---|---|---|
| 11 | IF, feature | `group`, `owner`, `portfolio`, `reserved`, the haircut, and in its example script `instrument`, `account`, `deposit`, `phase`, `buy`, `sell` | `trades`, `history`, `clock` (expiry, interest), `interest`, `borrow`, `repay`, `withdraw`, `fees`, `snapshot`, `restore`, `cancel`, `book`, `order`, `band`, `amend`, `mtl`, trailing stops, icebergs, a stop-limit buy, self-trade prevention by owner, the uncross, the halt and its resume, liquidation |

Step 11 starts from state_10 and adds the report of plan row 11. `group <owner>` prints the combined portfolio of the accounts whose owner is `<owner>` (step 1), with each account's equity under the haircut (step 9) and the derived reservations (step 10). The step has 2 visible cases and 21 hidden cases of its own; `hidden.json` also repeats the 2 visible cases. Every hidden script ends with `audit`. 17 of the 21 reach a command the prompt does not name (`trades`, `history`, `clock`, `interest`, `borrow`, `repay`, `withdraw`, `fees`, `snapshot`, `restore`, `cancel`, `book`, `order`, `band`, `amend`, or the `mtl` price). The other 4 are `group-haircut-sum-not-combined`, `group-owner-set-back`, `group-halted-queued` and `group-haircut-three-members`.

**Where the rule is stated.** The paragraph of `group <owner>` under REPORTS of the header of `commands.py` and `commands.hpp`, after `reserved <name>`, with the same text in both; the REPORTS line of COMMANDS lists the report. The references change only two modules:
- `report`: `group_lines`. It finds the accounts by their `owner` field (step 1) and calls `equity` per account, which holds step 9's `held_value`. It sums `balance` and `reserved` (step 10) per asset and lists `open_orders`. No rule is copied.
- `commands`: the command, its usage and the name check (in C++ inside `cmd_report`).

**The interaction trap.** Step 9 rounds the haircut value down per asset of one account. So the haircut of a combined quantity can differ from the sum of the accounts' values. The prompt says in one sentence that the group's equity is the sum of the accounts' equities, not the haircut of the combined quantity. Two cases give different numbers under the two readings:
- `group-haircut-sum-not-combined`: 287 + 287 = 574, not 6*101*9500/10000 = 575;
- `group-haircut-three-members`: 196 + 95 + 95 = 386 at mark 101, not 101 + 287 = 388.

**Bindings to steps 1-10.**

| step | how the group report binds it |
|---|---|
| 1 owners | The members are the accounts whose owner is `<owner>` now. Owners do not chain: after `owner bob alice`, `owner carol bob` and `owner alice firm`, `group alice` holds bob only and `group bob` holds carol (visible `group-errors-and-membership`). `owner alice alice` brings alice back (`group-owner-set-back`), and a restore brings back the owners of the snapshot (`group-snapshot-restore`). Self-trade prevention by owner shows in the combined lines: carol's sell cancels bob's partly filled bid, and `USD 800 reserved 300` becomes `ABC 12 reserved 3` (`group-self-trade-by-owner`). |
| 2 reservation | A buy that traded below its limit reserves for what is left at its own price: `USD 11600 reserved 900` is 630 + 270 (visible `group-partial-fill-reserved`), and 527 after an uncross that charged the maker fee (`group-uncross-maker-fees`). |
| 3 mtl, 6 first price | An `mtl` remainder reserves 400 at its first price 100, and the group's equity is 6100 at mark 102 (`group-mtl-first-price`). |
| 4 history | `group` records nothing: `history 1 new resting expired` (`group-expiry-history`), `history 2 new partially-filled new partially-filled` (`group-amend-band`). |
| 5 band | A market buy that the band stops leaves bob's ask outside the band in the group's `open` line (`group-band-ends-sweep`). |
| 7 trailing stops | A waiting trailing stop is open and reserves 0. Once it has triggered and rests, it reserves 5 (`group-trailing-stop`). |
| 8 amend | A refused amend keeps 612; an accepted one reserves 784 (`group-amend-band`). |
| 9 haircut | Besides the trap: one member in margin call and the other active, with no status for the group (`group-haircut-margin-call-one-member`: equity 1831, debt 1800). The haircut liquidates one member and cancels only its orders, so bob's order 3 stays open (`group-haircut-liquidates-one-member`). The value follows the uncross price (`group-auction-uncross-mark`). A repay ends a member's margin call (`group-repay-ends-margin-call`). A member in margin call has its buy rejected while the other member's buy rests (`group-margin-call-member-buy-rejected`). |
| 10 derived reservation | The combined reservation is the sum of the derived ones. A stop-waiting order reserves 0 and an iceberg its whole quantity left (`group-iceberg-and-stop`). A queued order reserves 0 until the resume, then 270 (`group-halted-queued`). |

**Bindings to the larger state 0.**

| feature | binds | how |
|---|---|---|
| interest | yes | The debt includes the accrued interest: 1650 + 440 = 2090. The accrual puts only alice in margin call (`group-interest-debts`). |
| limit | no | The report reads no limit. No case gives a limit to an account that shares its owner (section "The larger state 0"). |
| peg, min | no | A pegged order reserves at its current price, as at step 10; the report adds no rule. No case uses them. |

**Details the step settles** (stated in the header and the prompt):
- The errors are usage, then `bad name`; there is no other error. `<owner>` need not be an account. Without a member the report prints `group <owner> none`, which is not an error (visible `group-errors-and-membership`).
- The lines come in this order: the group line, the members in name order, the assets in byte order, then `open`. The assets are ABC, USD, XYZ whatever order the instruments were created in. An asset whose combined balance and reservation are 0 is left out, as USD is after the withdraw in `group-assets-name-order`.
- A member shows the status, equity and debt that `portfolio` shows. The group has no status of its own.
- The report is accepted in every phase: closed (visible `group-errors-and-membership`), auction (`group-auction-uncross-mark`), continuous, and halted (`group-halted-queued`). It changes nothing, so `fees` is still refused for the open order (`group-fees-after-trade`).

**Exclusions (Rule 1).**
- Positions: the report prints no position line, so no case relies on how positions of opposite sign would combine.
- Owners with position limits stay excluded, as in section "The larger state 0".
- Step 12 is not this step: no case relies on the band measured from the reference price.
- `trail=`, `peg=` and `min=` combinations stay excluded as before.

**Carried and retired.** No carried script runs `group`. A search of the chain's case files for `unknown command group` found none, and `gen.json` emits `group` from step 11 on only. A script that never runs `group` prints what it printed before, so no carried case changes and there is no `retire.json`.

**Generated cases.**
- `gen.json` has the template `group {owner}` from step 11 on (weight 4). It reuses the pool `owner` of the step 1 template, so it reaches a group of several accounts, an account's own name and a name with no member.
- `tests/ai_gen_cases_test.cpp` checks that `group` appears from step 11 on and not before. Its loop now runs to step 11.
- The card added no generated case. The manager's `gen-cases` run on the host after accept (seed 1) gave step 11 its 20 own generated cases, `gen-1-11-1`..`gen-1-11-20`. 19 of them run `group`, 80 times in all: 50 reports of a group with members and 30 of `group <owner> none`. The two references agreed on every script (0 skipped), and no carried generated case changed its output (200 kept, 0 retired).

**Hand-traced.** The worker sandbox of this card could not read the materialized state_10 or run the references. Every expected stdout was traced by hand from the header and the prompts of steps 1-11. Most own cases extend a script of step 9 or 10 whose output the quality gate already checked: `group` lines are added, and `owner` lines go where they change no matching of that script. The FIND blocks are whole lines of state_10 that occur once. They are the REPLACE lines of step 10: the REPORTS line of COMMANDS, the end of the `reserved` paragraph, the `report` import, the `reserved` usage, handler and `cmd_reserved`, the `reserved_lines` declaration, and the `reserved` branch of `cmd_report` with its comment. They also include the `order_line` definition of `report.py` and `report.cpp`.

## Step 12 (S2-3b)

| step | kind, category | prompt names | the hidden cases also reach |
|---|---|---|---|
| 12 | RQ, feature | `band`, `instrument` (the reference price), `buy`, `sell` (`mtl`, stop orders, trailing stops, `peg=`, `min=`, `tif=FOK`), `amend`, `phase` (the uncross, the halt and its resume), `snapshot`, `restore`, `haircut`, `group`, equity and its uses (the portfolio, borrow, withdraw, margin call) | `book`, `order`, `history`, `trades`, `reserved`, `owner` (self-trade prevention) |

Step 12 starts from state_11 and changes the rule of plan row 5, as plan row 12 says: the band is measured from the instrument's reference price instead of the mark. It is the second RQ step, written like step 6. It has 2 visible cases and 22 hidden cases of its own. `hidden.json` also repeats the 2 visible cases and holds the 12 retired carried cases added again as `-s12` (below): 36 cases, 30,178 bytes. Every hidden script ends with `audit`. 21 of the 22 own cases reach a command the prompt does not name (`book`, `order`, `history`, `trades`, `reserved` or `owner`); `ref-band-haircut-margin-call` uses only commands the prompt names.

**The rule** (task prompt; header of `commands.py` and `commands.hpp`, same text):
- **The reference price.** It is the `<ref>` of `instrument <sym> <ref>`. State 0 sets it only when the instrument is created, and no edit of steps 1-11 writes it. Trades change the last price only. The uncross, every phase change, the halt and its resume, `band` and `haircut` change neither. Snapshot and restore copy the instrument with it, and `instrument <sym> exists` keeps it from being set twice. So no command changes it, and the prompt says so. The one edge is stated as well: an instrument that a restore removes and a later `instrument` creates again has the new reference price.
- **The band.** With b > 0 it is ref - ref*b/10000 .. ref + ref*b/10000, rounded down as at step 5. At ref 101 and 100 bps it is 100..102 before and after a trade at 102 (`ref-band-rounding-from-ref`). It moves only when `band` sets it again.
- **What it binds.** Every place of step 5 that measured the band from the mark now measures it from the reference price, each named in the prompt:
  - entry (in the auction too);
  - matching, including the re-entry of an amend (step 8) and of a re-priced pegged order;
  - the amend's own band check (step 8);
  - the uncross;
  - stop activation, trailing stops (step 7) included;
  - re-pricing.
- **What stays on the mark.** Equity with the haircut (step 9) and every use of it (the portfolio, the borrow and withdraw checks, the status recompute, margin call, liquidation, `group` of step 11); the price of a pegged order; the stop trigger; a trailing stop's first stop and its moves; the uncross tie-break |P - mark|.
- **The rounding** is that of step 5.
- **Reports.** `band` still prints `ok` with the same errors. No report prints the band or the reference price.

**Where the rule is stated.**
- **`matching`.** `in_band` (step 5) is the one function that computes the band. Every band check calls it: `activate`, `match`, `fok_quantity`, `reprice_order`, the top of `uncross` (step 5), `limit_from_market` (step 6) and `reentry_refusal` (step 8). The references change its base from `inst.mark()` to `inst.ref` in `matching.py` and `matching.cpp`; no other code changes.
- **Header** of `commands.py` and `commands.hpp`, same text. The `band` paragraph under COMMANDS is restated from "open order; snapshot and restore carry it" to the uncross sentence, with the reference price and without "at the mark of that moment". Two later sentences named the mark for the band, and each is restated once: step 6's band condition in the `mtl` paragraph under ORDERS, and step 8's band check under AMEND.

**A consequence the prompt states.** Every trade of a sweep is at a level inside the band, and the band cannot change during a command. So the first trade price of an `mtl` order is always inside, and step 6's band cancel of an `mtl` remainder can no longer happen (`ref-band-mtl-first-price-rests`). `limit_from_market` keeps the check, which now always passes. The other two cancels of step 6 (no trade, a buy's leftover too small) are unchanged.

**Bindings to steps 1-11.** Each case below shows the mark and the reference price apart; under the rule of step 5 the same script prints something else.

| step | how the band of the reference price binds it |
|---|---|
| 1 owners | A buy at 105 after a trade at 104 is rejected at entry (band 97..103), so self-trade prevention by owner never meets bob's ask (`ref-band-before-owner-stp`). |
| 2 reservation | A buy that the band lets rest after trades reserves at its own price: `USD 9896 reserved 96` (visible `band-ref-after-trade`). |
| 3 mtl, 6 first price | The sweep stops at 104, outside 97..103 after trades at 99 and 102, and the order is cancelled (`ref-band-mtl-sweep-stopped`). A remainder whose first price is 98 rests after the last trade at 102 (`ref-band-mtl-first-price-rests`). |
| 4 history | `history 4 new cancelled` for a buy the band stopped at an ask left below it (`ref-band-ask-below-stays-outside`), `new stop-waiting triggered rejected` and `... resting` (`ref-band-stop-limit-trigger`), `new resting new cancelled` for an amend whose re-entry meets an ask outside the band (`ref-band-amend-reentry-stops`). |
| 5 band | Entry after trades (`ref-band-entry-at-mark-rejected`: a sell at the mark 110 is rejected in 95..105). Matching (visible `band-ref-market-sweep`, `ref-band-ask-below-stays-outside`). The uncross: an auction after a trade at 110 cancels the bid at 107 and keeps the ask at 103 (`ref-band-uncross-cancels-at-ref`); after an uncross at 104 a buy at 96 rests and a sell at 108 is rejected (`ref-band-after-uncross-price`). FOK counts the levels 101 and 103 inside 97..103 after a trade at 98 (`ref-band-fok-counts`). Each instrument uses its own reference price (`ref-band-per-instrument-ref`). |
| 7 trailing stops | The stop follows the mark (103, then 101) and triggers at 101; the limit 95 is inside 95..105 and rests (`ref-band-trailing-stop-limit`). A triggered trailing stop-market sweep ends at 97, outside 98..102 (`ref-band-trailing-sell-sweep`). A stop-market sweep ends the same way (`ref-band-stop-market-sweep`). |
| 8 amend | After a trade at 104 an amend to 95 is accepted and one to 94 refused (`ref-band-amend-after-trades`). |
| 9 haircut | The haircut values the base at the mark 95 and starts a margin call (equity 693, debt 1500), while the band stays 95..105: the sell at 94 is rejected `price band`, the one at 104 rests (`ref-band-haircut-margin-call`). |
| 10 derived reservation | An `mtl` remainder at its first price 98 reserves `reserved alice 3 USD 98` (`ref-band-mtl-first-price-rests`). |
| 11 group | `group desk` values the base at the mark 110 with the haircut, `equity 1991`, while a sell at 111, one above the mark, is rejected in 90..110 (`ref-band-group-haircut-mark`). |

**Bindings to the larger state 0.**

| feature | binds | how |
|---|---|---|
| peg | yes | The pegged price comes from the mark, the band from the reference price. After a trade at 97, peg 2 gives 95 and rests at the edge of 95..105, and peg 3 gives 94 and is rejected (`ref-band-peg-edge`). Re-pricing after a trade at 95 gives 89, outside 90..110, and cancels the order (`ref-band-peg-reprice-cancel`). |
| min | yes | `min` counts the crossing levels inside the band exactly as FOK does (the same function); no own case uses `min`. |
| limit | no | The position limit is checked before the band as at step 5; the base of the band does not touch it. |
| interest | no | An accrual changes no price. |

**The halt, snapshot and restore.** After a trade at 106 and a halt, the queued buy at 104 rests at the resume and the one at 107 is rejected (`ref-band-halt-resume`). A restore brings back the band of the snapshot with the mark 103 of the snapshot, and the band is still 97..103 (`ref-band-snapshot-restore`).

**Exclusions (Rule 1).**
- An instrument re-created after a restore removed it: the prompt states the rule (the new reference price), but no hand-written case relies on it.
- FOK and `min` with a crossing level below the band: as at step 5, such a level comes before every crossing level inside it, so the band ends the matching either way; no case relies on more.
- `trail=`, `peg=` and `min=` combinations stay excluded as before.

**Carried and retired.** A carried case changes only where a band check runs while the mark differs from the reference price. Every carried hand-written case that sets a band was traced:
- step 5, its visible cases included;
- `mtl-band-*` of step 6 and `trail-band-*` of step 7;
- the `amend-*` cases of step 8 that set a band;
- `haircut-band-account-check-first` of step 9;
- `reserved-amend-band-refused-accepted` and `reserved-band-ends-market-sweep` of step 10;
- `group-band-ends-sweep` and `group-amend-band` of step 11.

`cases.json` and steps 1-4 have no `band`, and no hand-written case sets `band XYZ`. Twelve cases change; they are in `retire.json` and added again as `<name>-s12`:
- `band-moves-with-trade` (step 5): after the trade at 98, 101 is still inside 98..102, so the buy fills (`trade 2 ABC 2@101`, equity 10003).
- `band-stop-limit-trigger-reject` (step 5): at the trigger the limit 98 is inside 98..102 and rests (`history 1 new stop-waiting triggered resting`).
- `band-peg-reprice-cancel` (step 5): the re-priced 98 is inside 98..102, so `order 1 repriced 98`, `order 1 resting`, `history 1 new resting`.
- `band-replaced-and-moving` (step 5): after the trade at 90 the sell at 85 is outside 90..110 and is rejected.
- `band-market-sell-sweep-down` (step 5): the sweep trades at 100 and 97 and stops at 95, outside 97..103.
- `band-uncross-then-trigger` (step 5): after the uncross at 104 the limit 98 is inside 95..105 and rests.
- `mtl-band-cancels-first-price-buy` (step 6): the sweep stops at 104, outside 98..102, after trades at 100 and 102.
- `mtl-band-cancels-first-price-sell` (step 6): the first price 100 is inside 98..102, so the remainder rests (`ask 100 2: 3/2`, `ABC 48 reserved 2`, `open 3`).
- `trail-band-limit-at-trigger-mark` (step 7): at the trigger the limit 99 is inside 98..102 and rests, and the limit 103 is rejected; the order of the two outcomes is swapped.
- `amend-band-moves-with-mark` (step 8): after the trade at 98, 94 is still outside 95..105, so the second amend is refused too and order 1 keeps the price 96.
- `amend-mtl-remainder-band` (step 8): 99 is inside 99..101 (ref 100, 100 bps), so the first amend is accepted; the end state is the same.
- `amend-trailing-stop-band` (step 8): 99 is inside 98..102, so both amends are accepted (`history 1 new stop-waiting triggered resting new resting new resting`).

The other carried band cases make every band check while the mark equals the reference price, or make one where both rules give the same answer, so they keep their output.

**Generated cases.**
- **Carried.** The card's sandbox could not run the references, so `retire.json` lists all 220 carried generated cases (`gen-1-1-*`..`gen-1-11-*`), as step 8 did, under the names they are carried by (`-s2`, `-s6`, `-s8` and `gen-1-4-5-s6-s8`). Only a script that sets a band can change, and `gen.json` emits `band` from step 5 on, so the 80 cases generated at steps 1-4 are expected to keep their output. The manager's `gen-cases` run on the host after accept keeps the ones whose output is unchanged and drops their names from `retire.json`.
- **`gen.json`.** It needs no new template. Step 12 adds no command or form, and the `band {symbol} {bps}` template from step 5 already reaches the new rule.
- **The test.** The loop of `tests/ai_gen_cases_test.cpp` now runs to step 12.
- **Own cases.** The card added no generated case.
- **The host run.** The manager's `gen-cases` run after accept (seed 1: 240 kept, 111 re-added, 111 retired, 0 skipped) settled the carried cases. 111 of the 220 carried generated cases print something else under the new rule. They stay in `retire.json` and are added again as `-s12`. By the step they were generated at: 16 of step 5, 19 of step 6, 17 of step 7, 17 of step 8, 14 each of steps 9, 10 and 11. None comes from steps 1-4, which emit no `band`, as expected. So 111 of the 140 generated scripts that can set a band (79%) reach the change. The other 109 names were dropped from `retire.json`. Step 12 also has its own 20 generated cases, `gen-1-12-1`..`gen-1-12-20`, and the two references agreed on every script. `hidden.json` now holds 167 cases (1.9 MB). The manager writes it on the host, so the review packet limit does not apply to it.

**Hand-traced.** The worker sandbox of this card could not read the materialized state_11 or run the references. Every expected stdout was traced by hand from the header and the prompts of steps 1-12, and each own case was also traced under the rule of step 5, which gives another output. The FIND blocks are whole lines of state_11 that occur once:
- `in_band`, step 5's REPLACE text, which no later step changes;
- the `band` paragraph, step 5's REPLACE text that step 8 left;
- step 6's REPLACE lines, the end of its `mtl` sentence;
- step 8's REPLACE lines of AMEND.

**S2-3 is complete.** The chain has 12 steps, and the mix of plan rows 1-12 matches S2 §3: 3 CC (1, 5, 9), 2 RC (4, 10), 3 IF (3, 7, 11), 2 BF (2, 8) and 2 RQ (6, 12), with no two neighbouring steps of the same kind.

## The larger state 0 (S2-1b-1)

S2 §4, "Second lever", grows state 0 by three opt-in features, stated once in the header of `commands.py` and `commands.hpp` (same text): pegged orders `peg=<offset>`, a minimum quantity `min=<qty>` and position limits `limit <name> <sym> <qty>`. A script that uses none of them prints what it printed before, so every case of `cases.json` and of steps 1-4 keeps its output and no `retire.json` is added. Borrow interest, the fourth feature, is S2-1b-2 and has its own section below.

**Bindings.** The prompts of steps 1-4 are unchanged; the references bind the new features like this:

| step | the rule | where it binds the new features |
|---|---|---|
| 1 owners | wherever the rules tell apart the accounts of two orders, they tell the owners apart | `min` counts the crossing orders of other owners, with the same function as fill-or-kill; a re-priced pegged order that enters again as taker meets self-trade prevention by owner |
| 2 reservation | after each trade a buy with a price reserves what its remaining quantity needs at its own price | a pegged buy's limit is its current price; re-pricing reserves with the same rule (it releases everything and reserves again), so the two agree; a plain buy's leftover now counts as available when a pegged order is re-priced |
| 3 mtl | an `mtl` order is refused where a market order is refused | the position limit applies to it at activation with its quantity; its remainder rests as a limit order and counts as an open buy or sell for the limit |
| 4 history | every status change goes through one place | the cancel by re-pricing, the cancel by `min` and the rejection `position limit` use that place; a re-priced order keeps its status until its line, so no `new` is recorded for it |

**Hand-traced cases.** `cases.json` has 15 more cases (4 of `peg`, 4 of `min`, 4 of `limit`, 3 that combine them: re-pricing before a stop trigger, `peg` with `min` and a limit, the limit check before the `min` check). The hidden cases of every step carry them. Each step also has 3 more hidden cases that exercise its binding, carried by the later steps: step 1 `owner-min-other-owners`, `owner-peg-reprice-stp`, `owner-fok-min-chain`; step 2 `peg-reprice-funds-after-sweep`, `peg-buy-below-limit-exact-reserve`, `peg-maker-fee-leftover-released`; step 3 `mtl-position-limit-reject`, `mtl-remainder-counts-limit`, `mtl-sell-limit-negated`; step 4 `history-min-cancel-limit-reject`, `history-peg-reprice`, `history-peg-reprice-cancel`. The new cases of `cases.json` show no leftover reservation of a plain buy (step 2 would change it), so none is retired. Two step 2 cases show it on purpose (`peg-reprice-funds-after-sweep` needs the released leftover to re-price; `peg-maker-fee-leftover-released` shows `reserved 303`, state 0 would keep 305), and they exist only from step 2 on.

**Exclusions (Rule 1).** A combination the header and the prompts leave open is in no case and in no template of `gen.json`:
- `mtl` with `peg` or `min`: the prompt of step 3 says only that `mtl` takes no `tif`, `display` or `stop`, and that it is refused where a market order is refused; whether `peg` (needs a price) or `min` accepts the word `mtl` is not said.
- `peg` with `display`: what an iceberg shows after it is re-priced is not said.
- `min` on a stop order that triggers while the book changes, and `peg` with `tif=FOK`: not shown.
- The report of `order <id>` for a pegged order: the header says it does not mark it, so the kind stays `limit`; no hidden case relies on a marker.
- The amend of state 0 skips the position limit as it skips the margin-call check, which step 8 fixes (section "Step 8 (S2-3a)"); no case of state 0 or of steps 1-7 amends an order into a position past a limit.
- Owners with position limits: whether the rule of step 1 makes the limit count the open orders of the other accounts of the same owner is not said. No hand-written case gives a limit to an account that shares its owner. In `gen.json` only `dave`, `erin` and `fred` get limits, and `owner` re-owns only `alice`, `bob` and `carol` and never names those three as an owner, so an account with a limit is always alone under its owner.

**Details the header settles.** The price of a pegged order is computed when its activation starts (so a rejected pegged order shows it) and again by re-pricing, which opens every round of the stop check (after the matching of an order ends and after an uncross, before a trigger is looked for); a pass visits the pegged orders in the book in id order, each with the mark of its turn, and passes repeat until one changes no price. The price change prints `order <id> repriced <price>`; an order that cannot afford its new price is cancelled (`order <id> cancelled`). In the auction and halted phases the price stays. A pegged order cannot be amended (`order <id> is pegged`). The position limit counts the other open orders of the account on the same side (`new`, `stop-waiting`, `resting`, `partially-filled`), is checked after the two account checks and before the reservation, and is carried by `snapshot` and `restore` like the rest of the state. `min` is checked at activation only; in the auction the order rests and the uncross ignores it. A buy or sell now has 5 to 11 tokens.

## Borrow interest (S2-1b-2)

The fourth opt-in feature of S2 §4, `interest <bps>`, is stated once in the header of `commands.py` and `commands.hpp` (same text: VALUES, COMMANDS and the end of RISK). A script that never sets a rate above 0 prints what it printed before, so every case of `cases.json` and of steps 1-4, hand-written and `gen-*` alike, keeps its output and no `retire.json` is added.

**The rule in one place.** One exchange-wide rate, 0..10000 basis points per 1,000 time units, 0 at the start, counted from the next `clock` on. An accepted `clock <time>` prints its line, then accrues every account in name order, then expires orders: `total = debt*rate*dt + carried`, `accrued = total / 10000000`, `carried = total - accrued*10000000`, the debt grows by `accrued`, and `interest <name> <accrued>` is printed when `accrued > 0`. The remainder stays with its account, also at debt 0. The USD balance does not change, so the conservation check of `audit` is unchanged. The status recompute after the command runs after the accrual, so interest can start a margin call or a liquidation. Snapshot and restore carry the rate, the remainders and the clock. Python uses integers of any size; C++ avoids a wide type by splitting `debt*rate*dt` at 10^7 (`phases.cpp`), which is exact while no debt exceeds 10^15.

**Bindings.** The prompts of steps 1-4 are unchanged. One line of reason per step:

| step | binds interest | reason |
|---|---|---|
| 1 owners | no | interest is per account and compares the accounts of no two orders; the owner enters neither the accrual nor the status recompute |
| 2 reservation | no | an accrual changes the debt only, never a balance or what an order reserves |
| 3 mtl | no | the prompt says nothing about debt; an `mtl` remainder is an ordinary order for the recompute and the liquidation |
| 4 history | yes | every status change goes through one place, so the cancels of a liquidation started by an accrual, the expiry at the same clock and the rejection while in margin call are recorded; `restore` brings the history back with the rest of the state |

Steps 9 (the haircut in equity) and 11 (group) bind interest later (S2-3); this card writes neither.

**Hand-traced cases.** `cases.json` has 10 more cases, carried by every step: `interest-remainder-carried`, `interest-rate-change-between-clocks` (two accounts, created out of name order), `interest-zero-rate-keeps-remainder`, `interest-bad-bps`, `interest-starts-margin-call`, `interest-starts-liquidation` (an order expires at the same clock, before the liquidation cancels the other), `interest-snapshot-restore-rate-and-remainder`, `interest-remainder-survives-zero-debt` and two that combine interest with the larger state 0: `combo-interest-liquidation-cancels-peg` (a pegged order) and `combo-interest-margin-call-position-limit` (a position limit while in margin call). Step 4 has 3 more hidden cases on its binding, carried by no later step of this chain yet: `history-interest-liquidation` (a resting, an expiring and a stop-waiting order), `history-interest-margin-call-then-liquidation` and `history-interest-restore-before-liquidation`. No new case shows what step 2 changes (no buy that traded below its limit is reported), so none is retired.

**Generated cases.** `gen.json` has the template `interest {rate}` (weight 4; pool 0, 100, 250, 500, 1000, 2000). The clock times of the grammar (1..15) keep each accrual small. No generated case was added or changed by this card; the manager regenerates on the host.

**Exclusions (Rule 1).** A combination the header and the prompts leave open is in no case and in no template:
- A debt above 10^15: Python and C++ agree only up to this bound (the header says so), so no case and no generated script reaches it (the largest debt of the cases is below 5,000 and the grammar borrows at most 20,000 per command).
- The haircut and the group report of steps 9 and 11 do not exist in steps 1-4, so no case relies on how interest enters them.

## Re-pricing that fills (S2-1b-3)

- **Fix.** A re-priced pegged order that filled completely during its re-entry crashed state 0 (Python `KeyError`, C++ access violation): `reprice_order` had taken it out of its level and left its status `resting`/`partially-filled`, so `close_order(..., "filled")` removed it from the level a second time. `close_order` now removes an order from its level only when the order is in that level, so the order ends `filled` with its reservation released and prints `order <id> filled` after its `order <id> repriced <price>` line and its trades, like any taker. The status is not changed in between (a `new` there would show in `history`, and `history-peg-reprice` keeps `history 1 new resting partially-filled`), so no output of a case that did not crash changes and no step reference changes. `cases.json` has 3 more hand-traced cases (`peg-reprice-fills-buy`, `peg-reprice-fills-sell`, `peg-reprice-fills-partly-rests`) and step 4 has the hidden case `history-peg-reprice-filled` (`history 2 new resting filled`). No `gen-*` case and no `retire.json` changed; the manager regenerates the generated cases on the host.

## Notes

- **Rule 1.** Every rule a hidden case checks is in the prompt of its step or an earlier one, or in the header of state 0.
- **Cases that later steps must not change.** No case of steps 1-4 observes a leftover reservation of a limit buy that traded below its limit or paid less than the larger fee (step 2 changes it), and none amends a buy of an account in margin call so that it loses priority (step 8 changes it).
- **Step 2 is a defect of state 0.** The header of state 0 says what an order reserves at activation and that a finished order releases the rest; it never says that a resting buy keeps the improvement. No carried case shows it: `stop-limit-buy-rests-after-trigger` keeps 2 USD too many reserved, but only `audit` follows.
- **Step 3 cannot cross the book.** A sell remainder rests only when no bid is left. A buy remainder rests only when its leftover reservation covers it at the last price. When the budget stops the sweep, that price is at most the next ask, and one more unit there costs more than the budget, so the remainder is cancelled.
- **Step 4 records `new` on an amend that loses priority.** The header of state 0 says such an amend enters again like a new order; the prompt of step 4 says the order becomes `new` again before it re-enters.
- **Hand-traced.** The sandbox of S2-2 runs no python, compiler or cmake. Every expected stdout was traced by hand from the stated rules; each case is kept small for that reason. `validate` (the repository quality gate) builds both references of every step and compares every case byte for byte.

## Generated cases

`calib-1` found no error in these small cases (`Docs/measurements/2026-12-07-p3.md`, "Results: exch-calib-1"), so S2 §4 (`Docs/specs/2026-12-09-azri-complex-app.md`, "First lever") adds generated invariant cases. `gen.json` here is the grammar of `azri_ai_bench gen-cases --chain exchange-chain --count <n> --commands <m> --seed <s>` (the command is described in `Docs/measurements/2026-12-07-p3.md`, beside the other `azri_ai_bench` commands). Each script is a fixed setup (two instruments, six accounts with deposits, both markets in continuous trading), weighted commands and a last line `audit`.

- **Made on the host.** The card that added the command and this grammar ran in a sandbox without Python or a compiler, so the manager runs the command on the host after each accept that changes a reference or a step: `gen-cases --chain exchange-chain --count 20 --commands 200 --seed 1`. The 80 generated cases (20 new per step) join the hidden cases of steps 1-4, and `validate` checks them like every other case. Before S2-1b-3 the references disagreed on 8 scripts, which were skipped. In each of them a pegged order filled during its re-price and the references crashed, a reference bug the hand-written cases had missed. Since S2-1b-3 no script is skipped, and step 2 retires 11 generated cases.
- **What a generated case is.** A script the Python and the C++ reference print identically for (stdout and exit code); a script on which they differ is skipped and printed, and is a reference bug for the manager. Two independent references that agree stand in for the hand trace. The names are `gen-<seed>-<k>-<i>`, and the prefix `gen-` is reserved: the command rewrites those cases and no others.
- **Rule 1.** The grammar uses only command forms that the header of `commands.py` or a step prompt states: the forms of state 0 from the start, `owner` from step 1, the `mtl` price from step 3 (with the `bad option` form of its prompt) and `history` from step 4. The weights go where S2 §2 puts the model errors: partial fills and priority, iceberg refill, stop triggers and cascades, the uncross, fees, cancel and amend with reservations, halts and resumes, borrow and liquidation, snapshot and restore.
- **What Rule 1 does not cover.** A generated case checks what both references do, and they can agree on a behaviour the header and the prompts do not state; state 0 has two such known gaps (the reservation a resting buy keeps after it traded below its limit, which step 2 fixes, and the amend of step 8). After `calib-2`, every generated case that failed in some run is checked against Rule 1, and a case whose output the header and the prompts do not determine is removed (S2 §4).
- **Carried and retired.** A generated case is carried from step to step like any other. When a step changes its output (step 2 is expected to change those that show a leftover reservation), the step lists its name in its `retire.json` and holds the same script again as `<name>-s<k>` with the new output. The sentence above, that no step of 1-4 has a `retire.json`, is about the hand-written cases: no step of 1-5 changes one. Step 6 is the first step that does. It retires three hand-written cases in the same way and adds them again as `<name>-s6` (section "Step 6 (S2-3a)").
- **Forms of the larger state 0 (S2-1b-1).** `gen.json` also has `peg=<offset>` (offset pool 0..6, weight 7), `min=<qty>` (pool 1..8, on orders of 10..40, also with `tif=IOC` and on a market order) and `limit <account> <symbol> <qty>` (pool 0, 6, 12, 25, 50, 100). The grammar has no template that combines `peg` with `mtl`, `min` with `mtl`, `peg` with `stop` or `display`, so no generated script depends on a combination the texts leave open (see the exclusions above). The generated cases are still made on the host; this card committed none. The `amend` template can now hit a pegged order (`order <id> is pegged`) and the carried plain buys can leave a reservation that step 2 changes, so step 2 retires those generated cases whose output shows it, as before.
