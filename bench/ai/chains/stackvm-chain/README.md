# stackvm-chain

The chain `stackvm-chain` of `Docs/plans/2026-12-08-azri-p3-long-horizon.md` (card LH-5): six brownfield steps on the project `stackvm`, in the LH-1 format (`Docs/measurements/2026-12-07-p3.md`, section Corpus). Step k starts from the program as step k-1 left it; `state_0` is the project program. The corpus is fixed once the card is accepted (hard-tier rule 6).

Layout: `chain.json`, and per step `stackvm-chain-<k>/` with `task.json`, `visible.json` (1 case), `hidden.json`, `ref/main.{azr,py,cpp}.edits` and, where the step changes a carried case, `retire.json`. The carry is implicit in the loader (`bench/ai/chains.hpp`): a `hidden.json` may list only its own cases. The files of this chain are in the earlier, full form (each repeats every carried case, and step 2 re-adds its retired cases under their names), which the loader still accepts; a step written now lists its own cases only and adds a retired case as `<name>-s<k>`.

## Steps

| k | category | what the prompt asks | earlier code it touches | bug classes |
|---|---|---|---|---|
| 1 | feature | new instructions `inc <cell>` and `dec <cell>` through the assembler (`operand_kind`), `check`, `dump`, `fmt` and the VM (`step_memory`) | project code only: `operand_kind`, `step_memory` | B1, B3, B6 |
| 2 | feature | new command `trace <file>`: one line per executed instruction, `inc`/`dec` with ` ; <old> -> <new>`; usage text lists `trace` | step 1: the `inc`/`dec` block of `step_memory` (it now records the old and new cell value in `Machine.note`), the instruction table through `format_instr`; project: `run_program`, `command_run`, `main` | B1, B3, B5, B6 |
| 3 | refactor | one shared load-and-report function for the six commands, one number-operand parser for every instruction with a number operand; one deliberate change (see below) | step 2: `command_run` and the `trace` path; step 1: the `inc`/`dec` operand parse in `parse_instruction`; project: the other four commands, `is_name` | B3, B6 |
| 4 | bugfix | `inc` and `dec` ignore int64 overflow; the right behaviour is `error: line <n>: overflow` | step 1: the `inc`/`dec` block of `step_memory` (defect, see below); step 2: its trace note | B4, B6 |
| 5 | feature | named constants `.const NAME VALUE`, usable as number operand of `push`, `load`, `store`, `inc`, `dec` and as the value of a later `.const` | step 3: `parse_operand` and `is_name` (digits in names), `parse_instruction`; step 1: `inc`/`dec` as number-operand instructions; step 2: `trace` prints values, not names | B1, B3, B6 |
| 6 | feature | validation rule for every cell instruction (`load`, `store`, `inc`, `dec`): a cell outside 0 to 7 is `error: line <n>: bad address <value>` at assembly time, in every command | step 5: the resolved operand in `parse_instruction`; step 1: `inc`/`dec`; step 2: `trace` prints nothing for a rejected program; project: the run-time check in `step_memory` is removed | B1, B3, B4, B6 |

Per step: 1 visible case; hidden cases beyond the carried ones: 18, 19, 19, 15, 24, 19; in each step at least 3 of them combine its rule with a rule of an earlier step (for example step 2: `trace` of `inc`/`dec` and of `call`/`ret`; step 4: `trace` of an overflowing `inc`; step 5: a constant as the cell of `inc`, a counting loop built from constants; step 6: `trace` and `check` of a bad cell, a bad cell behind a jump).

## Deliberate decisions

- **Step 2 retires three cases.** The usage text becomes `usage: stackvm run|check|dump|labels|fmt|trace <file>`; `no-arguments`, `run-missing-path` and `dump-extra-argument` are listed in `retire.json` and reappear with the new text.
- **Step 3 is a refactor with one deliberate behaviour change** (needed by gate 9: `state_2` must fail a hidden case of step 3). The prompt states it: a label name may contain digits after its first character, as `description.md` says and as the project program (`is_name` accepts letters and `_` only) did not do. No case of steps 1 and 2 uses a label with a digit, so no carried case pins the old behaviour. Everything else in step 3 is pinned by the carried cases plus cases that fix existing behaviour (errors of `labels`, `fmt`, `dump`, `trace`, missing files, comment-only files).
- **The defect of step 4 is in the reference of step 1.** The `inc`/`dec` block adds with the plain operator (Python: no range check, C++: plain `+`, AZRI: `+`, which panics). The prompt of step 1 does not state overflow behaviour for `inc`/`dec` and no hidden case of steps 1 to 3 tests it, so those states are consistent; step 4 states the right behaviour. A model that wrote the overflow check in step 1 starts step 4 already correct, which is a measured outcome, not an error of the corpus.
- **Step 6 changes when `bad address` is found**, not its text. Cases of steps 1 to 5 that expect `bad address` have no output or trace line before the bad instruction, so they keep passing; no case of steps 1 to 5 checks an out-of-range cell with `check`, `dump`, `fmt` or `labels`, or one that is never reached.
- **Stated limits of the corpus.** The cases do not use tabs, comments after an instruction, or an alphabetic text as a bad number before step 5 (the project program does not implement tabs and trailing comments, although `description.md` mentions tabs); from step 5 a name-like operand is a constant, so earlier bad-number cases use `1x`. Errors that depend on assembly order (an unknown label against another error) are not tested: `resolve_targets` runs after all lines are read.

## Line counts of state_0 .. state_6

These counts are derived, not measured: this card was written without a shell, so each count is the project program's line count plus, per step, the sum over the edit blocks of (replacement lines minus FIND lines). The manager's `azri_ai_bench validate` run checks the gates; the 760-line gate for `main.azr` is the card's own limit.

| state | main.azr | main.py | main.cpp |
|---|---|---|---|
| state_0 (project) | 651 | 512 | 617 |
| state_1 | 662 | 521 | 628 |
| state_2 | 668 | 527 | 635 |
| state_3 | 675 | 531 | 642 |
| state_4 | 675 | 533 | 645 |
| state_5 | 703 | 553 | 670 |
| state_6 | 704 | 555 | 672 |

`state_6` `main.azr` is 704 lines (limit 760); Python and C++ stay below 2000. Every AZRI function body stays far below the limit of 80 statements; no body was counted with a tool in this card.
