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

**Optimization rule (owner, 2026-12-09).** Every cost is an optimization target: model tokens, and also source bytes and lexer tokens, because a script's source is text and a leaner tokenization means less memory and less parser work on large scripts. Fewer tokens is never a goal in itself. A reduction is adopted only when it keeps the language's core design and correctness, repair rounds and bug surface do not get worse. A compression that confuses the model or widens the bug surface is rejected, whatever it saves.

- **R2, method or function:** one rule for what is called as a method (AZ-E0201 from `checked_add`).
- **G1, checked agreement:** optional restatements beyond names (an expected type or effect at a call), verified by the checker. Hypothesis: errors move from the test stage to the check stage (the stage-4 table of the chain report).
- **G2, labels only where roles could be confused:** names required only when two parameters share a type.
- **G3, effects as modifiers (P5):** `async` composes with `try` as a prefix, like `try` does today; no `async_`/`try_async_` name variants in the library. Measured when concurrency lands.

From Georgian numerals, where one root derives a closed set of regular forms: სამი (count), მესამე (position), მესამედი (fraction), სამჯერ (repetition), სამმაგი (multiple), გასამმაგდა (the state change x = 3x). These two wait for the chains-1 bug-surface table: each runs only if that table shows its bug class in AZRI runs; otherwise it is recorded as having no measured need.

- **N1, numeric roles:** a count, a position and a ratio are distinct forms of one integer, the way a number's role is part of its word. Hypothesis: off-by-one and scale errors (B2, B4) move from the hidden cases to the check stage.
- **N2, counted repetition:** a loop that runs a computed number of times without a hand-kept counter (today: `while` with a counter, since `for` takes only a `Vector`). Hypothesis: fewer boundary errors in loops (B4, B5).

Considered and not run: base-20 number words. AZRI writes numbers as decimal digits, so there is nothing for a model to derive, and decimal is the more regular system by this spec's own criterion.

- **E1, provenance (from evidentiality: მოვიდა, "came", against მოსულა, "came, as found or reported"):** a value read from input has a different form from one the program has checked, and only the checked form reaches the logic. Hypothesis: fewer error-path bugs (B3: malformed input, bad arguments). Gated on the chains-1 table like N1 and N2.
- **C2, compression (list 3): the model writes only what the checker cannot compute.** Today a `let` carries its type (AZ-E0104) and a function its `effects:` (AZ-E0102), though the checker computes both and its fixes insert them. Arm `azri-inferred`: both may be omitted and are then inferred; when written they are checked, the short and the full form again, as in `optional-names`. A human reader gets them back on demand from the tooling. **Adopt when, in each model:** first-pass, green and repair rounds are not worse than the control, the median output tokens per run fall by at least 5%, and the median cost per run is not higher. Reported alongside: source bytes and lexer tokens of the green programs, and their parse time. An adopted C2 is re-read against the chains' bug-surface table and reverted if the surface grows. Runs after R1 is decided, on the same 47 tasks with the control in the same measurement.
  - Spec, cards and measurement: `Docs/specs/2026-12-11-azri-inferred-c2.md` (2026-12-11).

### Triage of the Georgian-paradigm list (2026-12-09)

Every property of the owner's list of 30 is recorded with what AZRI does about it, so a later idea starts from this record, kept or dropped.

| property (list numbers) | AZRI form | status |
|---|---|---|
| roles in the verb, case marks (1, 5) | named arguments; the signature carries the roles | decided by R1 (§7): `named-all`, every call marks its roles |
| optional redundancy, error detection (2, 30) | `optional-names`; G1 | `optional-names` won §5 but lost the tie-break to `named-all` (R1, §7); G1 queued |
| many dimensions in one word (3) | the declaration carries types, effects and contracts; the model writes what the checker could compute | queued (C2) |
| free word order (4) | one canonical order; AZ-E0108 reorders | not run: several surface forms widen what a model can emit; G2 covers where labels are needed |
| derived actions, aspect, mood (6, 11, 12) | `try` as a modifier; `Option`/`Result` for "may not happen" | exists; G3 for `async` |
| direction, reference frame (8, 9) | the direction of ownership: `move` gives a value away, `Ref` looks, `Mut` changes in place | exists |
| for whom the action is (10) | `Mut` parameters and `effects:` say whose state changes | exists |
| delegation, reification, agent nouns (7, 23, 25) | functions as values, interfaces | P5 design input; nothing to measure in the MVP subset |
| evidentiality (13) | E1 | queued, gated |
| base-20 numbers (14) | decimal digits | not run (above) |
| operators from numbers, distribution, units (15, 17, 18) | N1, N2 | queued, gated |
| abstract nouns, purpose, ability (19, 21, 22) | capabilities derived by rule: copy and `==` of `Option`/`Result` follow from their arguments | exists in part; the rest is P5 (interfaces) |
| negation as a type (20) | `Option<T>` for absence | exists |
| state to transformation, change over time (16, 24) | assignment | not run: no bug class |
| phonemic transparency, no tones (26, 27) | one canonical text (`azri fmt`, AZ-E0007); meaning does not depend on layout | exists |
| no grammatical gender (28) | mandatory `let` types and `effects:` are what the checker could compute | measured (C2, inferred-1): optional forms not adopted; mandatory stays |
| no plural after a numeral (29) | none | not applicable |

## 7. As measured

**regular-1, 2026-12-09** (282 runs, release build of 51fe947; the numbers are in `Docs/measurements/2026-12-07-p3.md`, "Results: regular-1"):

- Both variants win in both models under §5. Green stays 47/47 in every arm, first-pass is never lower than the control's, AZ-E0107 and AZ-E0108 leave every greenfield run (control: 12 of 14 for Haiku, 6 of 14 for Sonnet), no repair round is added, and no median cost per run rises by more than 3.6%.
- Tie-break: error diagnostics per run over both models are 0.69 for `named-all` and 0.84 for `optional-names` (control 3.88). **`named-all` is adopted**; the hypothesis holds.
- Card R1-3 makes `named-all` the only call rule, converts the corpus, chains and examples with the AZ-E0107 fixes, and removes `AZRI_CALL_RULE` and the two variant arms.
- AZ-E0201 (a free function written as a method) remains in every arm, 13 times in 3 runs under `named-all`; it is R2's target.

**inferred-1, 2026-12-11** (188 runs, release build of 532007e; the numbers are in `Docs/measurements/2026-12-07-p3.md`, "Results: inferred-1"):

- C2 (optional `let` types and non-`pub` `effects:`, checked when written) is **not adopted** under its §5 rule. Green stays 47/47 in both arms, but the median output tokens per run rose by 8.5% for Haiku and 3.3% for Sonnet against the required fall of 5%.
- The models used the short form only in part: 2.8% (Haiku) and 16.5% (Sonnet) of the `let`s of the green final programs had no type, and about 10% fewer `effects:` clauses were written. AZ-E0101 appeared 68 times in 4 runs of the variant arm and never in the control.
- Row 28 keeps the mandatory forms. Card C2-3 removes `AZRI_INFER`, the variant reference and the arm.
