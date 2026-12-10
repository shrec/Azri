# AZRI compression C2: the model writes only what the checker cannot compute

Status: design, 2026-12-11. An experiment, decided by measurement only. It is item C2 of `Docs/specs/2026-12-09-azri-regularity.md` §6 (list 3: "many dimensions in one word", and "no grammatical gender"). That item runs after R1 is decided; R1 was decided on 2026-12-09 (`named-all`, regularity §7).

## 1. Why

Today two forms are mandatory even though the checker computes them:

- the type of every `let` (AZ-E0104; its fix inserts the computed type);
- the `effects:` clause of every function and `entry` (AZ-E0102; its fix inserts the computed set).

A model pays output tokens for both, and every omission costs a repair round. Georgian gives the model of the alternative: the short form „გწერ“ and the full form „მე შენ გწერ“ are both valid, and the full form is checked when it is written. R1 measured the same idea for call arguments, and `optional-names` beat the control there.

**Owner's optimization rule (regularity §6).** A reduction is adopted only when correctness, repair rounds and the bug surface do not get worse. A saving that confuses the model is rejected, whatever it saves.

**Hypothesis:** when both forms may be omitted and are inferred, output tokens per run fall by at least 5%. First-pass, green and repair rounds stay the same.

## 2. Variant

One environment variable, `AZRI_INFER`, read once at start-up by the `azri` CLI like R1's former `AZRI_CALL_RULE`:

| value | rule | arm |
|---|---|---|
| unset or `off` | today's: both forms mandatory | `azri-compact` (control) |
| `on` | both forms may be omitted under §3; when written they are checked as today | `azri-inferred` |

An unknown value is a usage error with the CLI's usage-error exit code. The variable exists only for this experiment; the decision (§5) removes it either way.

## 3. Compiler (card C2-1)

**One reading point.** The CLI passes the rule to the type checker as an option, with no global state. Every entry point that type-checks uses it: `check`, `run`, `test`, the MCP server and the module graph cache of M1-6. A cache entry written under one value is never read under the other.

**`off`.** The behaviour is identical to today, byte for byte. Every existing test passes unchanged.

**`on`, `let` without a type:**
- The local's type is the initializer's type, when that type is known without an expected type. These are exactly the cases where today's AZ-E0104 carries a fix.
- One addition: an initializer that is a bare INT literal, optionally negated (`let mut count = 0`), is `Int64`.
- Any other initializer whose type needs an expected type stays AZ-E0104 without a fix. Examples: a bare `None`, `Some(x)`, `Ok(x)`, `Error(x)`, or an INT literal inside a larger expression with no typed operand. The AZ-E0306 of today's rule is not added next to it.
- A written type is checked exactly as today.

**`on`, function without `effects:`:**
- The function's effect set is the least fixpoint over the module's call graph: its own built-in effects plus those of every function it calls. Functions in one strongly connected component share the union.
- `entry main` may omit the clause too.
- A `pub fn` must keep its clause, else AZ-E0102 as today. A module's interface stays textual, so the M1 interface hash and the module graph cache stay correct. A change inside a private body that changes a private function's inferred set never changes a dependent module's interface.
- Where an effect set is required, an omitted clause takes the inferred set: in `requires:`/`ensures:` callees (AZ-E0504), in a caller's own check (AZ-E0501), and in test bodies (`process` is still refused).
- A written clause is checked exactly as today: AZ-E0501, AZ-E0502, AZ-E0503.

**Unchanged:** parameter and return types (G2), struct fields, enum payloads, and everything outside `let` types and `effects:` clauses.

**Variant reference.** `Docs/reference/azri-compact-inferred.md` is a copy of `Docs/reference/azri-compact.md` that changes only:
- the `let` rule and the `effects:` rule;
- its examples, which use the short form where §3 allows it.

It states the two rules in one place, with the one case that needs a type (a bare `None`/`Some`/`Ok`/`Error`). The fence test checks its `azri` fences under `on`.

**Tests**, each under both values:
- the cases above, accepted or rejected with the stated codes;
- the fixpoint over a recursive pair;
- the `pub fn` rule;
- for every project program under `bench/ai/projects/`, the program with every determinable `let` type and every non-`pub` `effects:` clause deleted checks under `on` and runs with the same output.

**`Docs/reference/azri-toolchain.md`** states the variable and its values in one paragraph marked experiment-only.

## 4. Bench (card C2-2, after C2-1 is accepted)

- **Arm `azri-inferred`:** `azri-compact` with the variant reference, and `AZRI_INFER=on` set for the model's process, its tools and the grading. It is opt-in like `azri-compact`: in `known_arms`, not in `all_arms`.
- **Starting code:** unchanged. The full form is valid under `on`.
- **Report:**
  - the pair `azri-inferred vs azri-compact`;
  - per arm and model, the median output tokens per run;
  - per arm and model, for the green final programs: the median source bytes, the median lexer token count, and the median lex-plus-parse time over 20 repetitions of each program.
- **Fake-claude tests:** the arm's first message carries the variant reference, the run record names the arm, and the model's environment carries `AZRI_INFER=on`.

## 5. Measurement and decision

The measurement is `inferred-1`:

```
azri_ai_bench run --label inferred-1 --models claude-sonnet-5-5,claude-haiku-5-5 --arms azri-compact,azri-inferred --seed 1 --jobs 2
```

It runs after both cards land, with that release build. The control runs in the same measurement. Records go to `bench/ai/results/inferred-1/runs.jsonl`.

**Adopt when, in each model, against the control:**

- green, first-pass and repair rounds are not worse;
- the median output tokens per run fall by at least 5%;
- the median cost per run is not higher.

**If adopted:**
- A follow-up card makes the short form the language rule. The full form stays valid and checked.
- It adds a tool that writes the inferred forms back for a human reader on demand.
- It removes the variable and the arm.
- An adopted C2 is re-read against the bug-surface table of the long chains (S2) and reverted if the surface grows.

**If not adopted:** today's rule stays, and a card removes the variable and the arm.

Either outcome is recorded with its numbers in `Docs/measurements/2026-12-07-p3.md`, in regularity §7, and as a lesson in AIWorkHub AI Memory.

**Known limit:** the 47 tasks are at the correctness ceiling, so a bug that an omitted type hides may not show here. The S2 chains are where it would.
