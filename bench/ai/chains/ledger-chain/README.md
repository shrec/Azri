# ledger-chain

Six brownfield steps on the project `ledger`, written for the long-horizon benchmark (`Docs/plans/2026-12-08-azri-p3-long-horizon.md`, section Chains). Step k starts from the program as step k-1 left it. The format is the one `bench/ai/chains.hpp` loads (`Docs/measurements/2026-12-07-p3.md`, section Chains): `chain.json`, one directory per step with `task.json`, `visible.json`, `hidden.json` and `ref/main.{azr,py,cpp}.edits`. No step has a `retire.json`: no step changes the expectation of a carried case.

The thread of the chain is one new kind of statement line, the **refund**: a normal four-field line whose category is `refund:<name>` with a non-empty name, money returned for an earlier purchase in the category `<name>`. A refund is not income; it lowers expenses.

## Steps

| step | category | what the prompt asks | earlier code it touches | bug classes |
|---|---|---|---|---|
| 1 | feature | `summary` leaves refund lines out of `income` and adds them to `expenses` | the project's `run_summary` tally (the base) | B1, B2, B6 |
| 2 | feature | `categories` and `budget` count a refund in the category it refunds | step 1: `is_refund` (reused by the new `effective_category`, which is inserted right after it) and the refund rule of step 1's summary | B1, B2, B6 |
| 3 | refactor | one `classify` function (transfer, refund, income, expense) used by `summary`, `month`, `top`, `categories`; the copied tests and the hand-written tally of `summary` go (`sum_kind`); `month` and `top` keep their selection of lines and only their transfer test goes through `classify` | step 1's summary tally and `is_refund`; step 2's `effective_category` and the `collect_categories` and `sum_category` callers | B1, B6 |
| 4 | bugfix | `month` counts refunds as income; it must treat them like `summary` | step 3's `run_month`: its tally loop (a defect step 1 left in `month` and step 3 kept: a positive refund line is income, a negative one an expense) is replaced by `sum_kind` calls that add refunds to `expenses` | B1, B2, B6 |
| 5 | feature | new command `refunds <file>` | step 3's `classify` and step 2's `effective_category`; the dispatch and arity code of the base; the `month` fix of step 4 is pinned by a hidden case | B1, B3, B5, B6 |
| 6 | feature | validation of the amount of every line by kind: `zero amount` for all kinds, `refund must be positive` for refunds | step 3's `classify` (a new use inside `parse_line`); step 1's refund rule and step 5's `refunds` command are exercised by combined cases | B3, B4, B6 |

Each step has 1 visible case and 12 to 14 hidden cases beyond the carried ones, at least 3 of which combine the step's rule with an earlier step's rule (the transfer rule, the refund summary of step 1, the category sums of step 2, the `refund:transfer` rule of step 3, the `month` rule of step 4, the error order of step 6).

## Notes

- **The refactor changes one behaviour on purpose.** Gate 9 needs `state_2` to fail a hidden case of step 3, and a pure refactor cannot. Step 3 therefore carries one stated change, the same device `ledger-refactor-1` and `ledger-refactor-2` use: a refund of `transfer` (`refund:transfer`) is a transfer line, so it is left out of income, expenses, `categories` and `top`. No carried case contains it. It is the only difference between `state_2` and `state_3`: `month` and `top` keep their line selection on every other refund line (`month` counts a line by the sign of its amount, `top` takes any negative amount that is not a transfer), only their transfer test now goes through `classify`. Every other step-3 hidden case pins behaviour that already held (and the prompt lists the rules to keep), so the step still measures regressions (H-LH2).
- **The defect of step 4 is not tested before step 4.** `month` on a statement with refund lines is never tested in steps 1 to 3: the prompts of those steps leave it unchanged and say so (step 3 says `month` keeps treating every line but `refund:transfer` as before), so a model that fixes it early is not penalised and one that keeps it is not rewarded. `refund:transfer` is the one exception, and it is a transfer (excluded) in every reference from step 3 on. No hidden case of steps 1 to 5 has a negative refund amount (step 6 rejects it), so the sign-based tally of `month` and `top` in `state_3` is never observable before step 4.
- **Rule 1.** Every rule a hidden case checks is in the prompt of its step or an earlier one. The amount `format_cents` prints for a value between -1.00 and 0 loses its sign in all three languages; no hidden case reaches that range.
- **Rule 3, rule 5, rule 6.** The bug classes are in the table. The AZRI references stay inside the MVP subset: no methods, no `break`, strings by `slice`, `length`, `byte_at`, and the kind is a `String` (`"transfer"`, `"refund"`, `"income"`, `"expense"`), so no enum is needed. Every body has far fewer than 80 statements. Nothing in the corpus is changed after its cards are accepted.
- **C++ order.** `parse_line` comes before `classify` in the C++ program, so step 6 adds a forward declaration of `classify`.

## State line counts

The counts are `state_0` plus, for each edit block, its replacement lines minus its FIND lines (the sandbox of this card has no shell, so they were summed by hand from the edit blocks, not measured by tool; the main.azr counts of states 3 to 6 were recounted after the step-3 change). A line is an LF. `state_0` is the project's program (`bench/ai/projects/ledger/main.*`).

| state | main.azr | main.py | main.cpp |
|---|---|---|---|
| state_0 (project) | 690 | 559 | 673 |
| state_1 | 696 | 564 | 678 |
| state_2 | 705 | 571 | 686 |
| state_3 | 725 | 586 | 706 |
| state_4 | 715 | 579 | 697 |
| state_5 | 734 | 593 | 718 |
| state_6 | 741 | 598 | 727 |

`state_6` `main.azr` has 741 lines (limit 760); the longest AZRI body is far below 80 statements; Python and C++ stay far below 2000 lines.

Check with `out/gnu/bench/ai/azri_ai_bench.exe validate --root bench/ai` (expected: `3 projects, 47 tasks, 1 chains valid`) and `ctest --preset gnu`.
