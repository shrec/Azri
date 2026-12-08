# AZRI regularity: one rule instead of a list (R1)

Status: design, 2026-12-09. An experiment, decided by measurement only.

## 1. Why

A model learns AZRI from the reference in its context; it has seen no AZRI in training. A rule it can apply everywhere costs one line and no errors. An exception costs reference bytes and errors, because the model applies the rule where the language does not. Georgian declension is the model: once a word is known to be a noun, every case form follows from the rule, with nothing to memorize per word. AZRI should work the same way: a new declaration's forms follow from rules, never from a per-item list.

The evidence is the call rule. User functions take only named arguments; other built-ins take only positional ones (`Docs/reference/azri-mvp.md`, AZ-E0107). compact-1 (`Docs/measurements/2026-12-07-p3.md`, "Results: compact-1") recorded:

- AZ-E0107, a user function called positionally: 199 times; in 9 of 14 greenfield runs for Haiku and 4 of 14 for Sonnet. The model learns positional calls from the built-ins and carries them over to user functions.
- AZ-E0201 from `checked_add` written as a method: a second item to memorize, method or free function.

compact-2 taught the exception with examples. The runs that hit AZ-E0107, AZ-E0201 or AZ-E0602 halved but did not vanish, and Haiku's first-pass fell to 45/47. Teaching an exception does not remove it.

**Hypothesis:** one call rule for every function removes AZ-E0107 without costing correctness, repairs or more than 5% of cost per run.

## 2. Variants

Three call rules, chosen per run by the environment variable `AZRI_CALL_RULE`:

| value | rule | arm |
|---|---|---|
| unset or `named-user` | today's: user functions and `create` named, other built-ins positional | `azri-compact` (control) |
| `named-all` | every call names its arguments, built-ins and methods included | `azri-named-all` |
| `optional-names` | any call may be positional or named; given names must match the parameters, in order | `azri-optional-names` |

`named-all` is the strict variant: roles are always marked. `optional-names` is the Georgian one: the short form („გწერ“) and the full form („მე შენ გწერ“) are both valid, and the checker verifies the full form against the signature. It gives up the forced role marking that guards against swapped arguments; the measurement shows whether that costs bugs.

The variable exists only for this experiment. The decision (§5) removes it either way.

## 3. Compiler (card R1-1)

- **One reading point.** The `azri` CLI reads `AZRI_CALL_RULE` once at start-up and passes the rule to the type checker as an option; no global state. Every entry point that type-checks uses it (`check`, `run`, `test`, the MCP server). An unknown value is a usage error with the CLI's usage-error exit code.
- **`named-user`:** behaviour identical to today, byte for byte; every existing test passes unchanged.
- **`named-all`:** every call to a user function, built-in function, built-in method or string method takes named arguments in declaration order. A positional argument is AZ-E0107 and carries the existing fix (add the parameter names when the count matches). Missing, unknown, duplicate or misordered names are AZ-E0108 with its existing fix.
  - Built-in parameter names: the names `azri-mvp.md`'s built-in tables give. Where a table gives none: one parameter is `value`; two operands of one type are `left`, `right`; any other parameter gets a name stated in the variant reference.
  - Unchanged: enum variant constructors and patterns (`Some(x)`, `Ok(x)`, `Error(e)`, `Enum.Variant(x)`); their one payload has no role.
- **`optional-names`:** a call is all positional or all named. All named follows today's AZ-E0108 rules; a mix is AZ-E0107. Built-ins accept names under the same naming rule as `named-all`.
- **Variant references,** each a copy of `Docs/reference/azri-compact.md` that changes only the call rule and the built-in signatures:
  - `Docs/reference/azri-compact-named-all.md`;
  - `Docs/reference/azri-compact-optional-names.md`.
  - The fence test checks each variant's `azri` fences under that variant's rule.
- **Tests:** each variant accepts and rejects the calls above with the stated codes and fixes; applying the AZ-E0107 fixes to each project program under `named-all` yields a program that `azri check` accepts under that rule.
- `Docs/reference/azri-toolchain.md` states the variable and its values in one paragraph marked experiment-only.

## 4. Bench (card R1-2, after R1-1 is accepted)

- Arms `azri-named-all` and `azri-optional-names`: `azri-compact` with the variant reference and `AZRI_CALL_RULE` set for the model's process, its tools and the grading. Opt-in like `azri-compact`: in `known_arms`, not in `all_arms`.
- **Starting code:** for `azri-named-all`, every starting `.azr` file is converted mechanically by applying the AZ-E0107 fixes the checker emits under the rule, until none remains. No hand edits. `azri-optional-names` needs no conversion.
- The report adds the pairs `azri-named-all vs azri-compact` and `azri-optional-names vs azri-compact`.
- Fake-claude tests: each arm's first message carries its variant reference; the run record names the arm; the model's environment carries the rule.

## 5. Measurement and decision

`regular-1`: `azri_ai_bench run --label regular-1 --models claude-sonnet-5-5,claude-haiku-5-5 --arms azri-compact,azri-named-all,azri-optional-names --seed 1 --jobs 2`, after both cards land, with that release build. The control runs in the same measurement, so the build and day are shared. Records: `bench/ai/results/regular-1/runs.jsonl`.

**A variant wins when, in each model, against the control:**

- green and first-pass are not lower;
- fewer greenfield runs hit AZ-E0107 or AZ-E0108;
- repair rounds in total are not higher;
- the median cost per run is at most 5% higher.

If both variants win, the one with fewer error diagnostics per run in total is adopted; a tie goes to `named-all`, the stricter one. A follow-up card then makes the winner the language rule, converts the corpus and examples with the same fixes, and removes the variable. If neither wins, today's rule stays and a card removes the variable and the arms.

Known limit: the 47 tasks are at the correctness ceiling, so swapped-argument bugs under `optional-names` may not show here. The long-horizon chains' bug-surface table is where they would; an adopted `optional-names` is re-read against it.

Either outcome is recorded with its numbers in `Docs/measurements/2026-12-07-p3.md`, in §7 below, and as a lesson in AIWorkHub AI Memory, so a dropped variant still serves later decisions.

## 6. Queue: the same principle, later experiments

Each runs only after its own spec states hypothesis, arms and decision rule.

- **R2, method or function:** one rule for what is called as a method (AZ-E0201 from `checked_add`).
- **G1, checked agreement:** optional restatements beyond names (an expected type or effect at a call), verified by the checker. Hypothesis: errors move from the test stage to the check stage (the stage-4 table of the chain report).
- **G2, labels only where roles could be confused:** names required only when two parameters share a type.
- **G3, effects as modifiers (P5):** `async` composes with `try` as a prefix, like `try` does today; no `async_`/`try_async_` name variants in the library. Measured when concurrency lands.

From Georgian numerals, where one root derives a closed set of regular forms: სამი (count), მესამე (position), მესამედი (fraction), სამჯერ (repetition), სამმაგი (multiple), გასამმაგდა (the state change x = 3x). These two wait for the chains-1 bug-surface table: each runs only if that table shows its bug class in AZRI runs; otherwise it is recorded as having no measured need.

- **N1, numeric roles:** a count, a position and a ratio are distinct forms of one integer, the way a number's role is part of its word. Hypothesis: off-by-one and scale errors (B2, B4) move from the hidden cases to the check stage.
- **N2, counted repetition:** a loop that runs a computed number of times without a hand-kept counter (today: `while` with a counter, since `for` takes only a `Vector`). Hypothesis: fewer boundary errors in loops (B4, B5).

Considered and not run: base-20 number words. AZRI writes numbers as decimal digits, so there is nothing for a model to derive, and decimal is the more regular system by this spec's own criterion.

## 7. As measured

Not yet run.
