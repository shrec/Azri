# stock-chain

The chain `stock-chain` of `Docs/plans/2026-12-08-azri-p3-long-horizon.md` (card LH-4): six brownfield steps on the project `stock`, in the format of LH-1 (`bench/ai/chains.hpp`). Step k starts from the reference program as step k-1 left it; the chain corpus is fixed once accepted (hard-tier rule 6). The prompts state every rule their hidden cases check, including a short recap of the earlier behaviour that the step's combined cases use (hard-tier rules 1 and 3).

## Steps

| step | category | what it does | earlier code it touches | bug classes |
|---|---|---|---|---|
| `stock-chain-1` | feature | new record `damage SKU QTY`: removes stock, keeps a damaged total, shown by `levels`, `summary`, `status` and `history` | project code only (`parse_record`, `apply_movement`, `show_levels`, `show_summary`, `show_status`) | B1, B6 |
| `stock-chain-2` | feature | lost value of damaged stock: `value` prints `lost X.XX` after `total`, `status` gets a `lost X.XX` line | step 1: the `damage` branch of `apply_movement` and the `damaged` totals that `value` and `status` print; the status line of step 1 changes, so the carried case `damage-count-keeps-total` is retired and reappears with `lost 0.00` | B2, B6 |
| `stock-chain-3` | refactor | one function `take_from_hand` for the quantity arithmetic of `ship`, `damage` and `fill`, and one function `receive_into` for the arithmetic of `receive` (copied unchanged, defect included); `ship` of exactly the quantity on hand now succeeds | step 1/2: the `damage` branch (now calls `take_from_hand`); project code: the `ship` and `receive` branches and `apply_close` | B1, B4, B6 |
| `stock-chain-4` | bugfix | `receive` must not take the quantity on order below 0 | defect present in `state_3`, in code step 3 introduced: `receive_into` (step 3 moved the project's `receive` arithmetic there unchanged, so the negative `on_order` came along); it shows in `levels`, `status`, `summary` and `reorder`, also next to step 1-3 behaviour (damage, lost value, `ship` of all stock) | B4, B5, B6 |
| `stock-chain-5` | feature | partial fills `fill ID QTY` over the shared arithmetic; `cancel` releases the rest; `orders` shows the remaining quantity | step 3: `take_from_hand` (the stock check of a partial fill, `not enough SKU`); `apply_close`; the damage and ship rules still apply to the stock a fill takes | B3, B5, B6 |
| `stock-chain-6` | feature | capacity rule over all record kinds: after every record `on_hand + on_order + damaged` is at most 1000000, else `error line N: over capacity SKU` | adds `check_capacity`, wired into `apply_record`; it reads step 1's `damaged` total, and its cases depend on step 4's clamped `on_order` and step 5's partial fills (a fill lowers the position and must never trip the rule) | B1, B3, B4, B6 |

Category mix: four `feature`, one `refactor`, one `bugfix` (the plan asks for at least two, one and one).

Gate 9 needs `state_{k-1}` to fail a hidden case of step k, so the refactor cannot be a pure no-op. Step 3 keeps all behaviour except one deliberate, stated change: the `ship` check was `quantity >= on hand`, which made shipping exactly the quantity on hand fail, while `damage` and `fill` already allowed it. With the shared function every caller uses `quantity > on hand`. No carried case pins the old behaviour, so step 3 has no `retire.json`; the only `retire.json` of the chain is step 2's.

The files of this chain are in the form before the implicit carry (`bench/ai/chains.hpp`): each `hidden.json` repeats every carried case, and step 2 re-adds its retired case under the same name. The loader accepts that form (a file that lists every non-retired carried case may re-add a retired one under its name); a step written now lists its own cases only and adds a retired case as `<name>-s<k>`.

The hidden journals avoid the places where the project programs disagree with `description.md` and that no step deliberately changes: `reorder` uses a strict `<` although the description says at or below the reorder point, so no journal puts an available quantity exactly on a reorder point. The two other disagreements are changed on purpose and stated in the prompts: `ship` of exactly the quantity on hand (step 3) and a `receive` larger than the quantity on order (step 4); journals of the earlier steps do not use them. A case therefore never pins behaviour that the prompts do not state.

## Cases

Each step has one visible case and 13 new hidden cases (the visible case plus 12 more), on top of the carried ones. Hidden counts: step 1 has 33 carried (the project's `cases.json`) + 13 = 46, step 2 has 59, step 3 has 72, step 4 has 85, step 5 has 98, step 6 has 111. In every step at least 3 of the new cases combine its rule with an earlier step's rule (for example `lost-with-orders`, `take-damage-lost-value`, `onorder-value-lost`, `partial-cancel-damage`, `cap-damaged-counts`, `cap-receive-clamped`, `cap-order-fill`).

## Line counts

`main.azr` of `state_6` has 627 lines, under the 760-line limit; by inspection no function body comes near 80 statements (the largest, `apply_movement`, has about 20). The counts of `state_0` are measured on the project programs. `state_1`..`state_6` are computed from the edit blocks (replacement lines minus FIND lines of every block, added to the count of the state before), not measured by running the build; `azri_ai_bench validate` checks the programs but not these numbers.

| state | AZRI `main.azr` | Python `main.py` | C++ `main.cpp` |
|---|---|---|---|
| `state_0` (project) | 559 | 509 | 564 |
| `state_1` | 577 | 524 | 583 |
| `state_2` | 586 | 533 | 593 |
| `state_3` | 593 | 539 | 595 |
| `state_4` | 595 | 541 | 597 |
| `state_5` | 615 | 558 | 622 |
| `state_6` | 627 | 566 | 631 |
