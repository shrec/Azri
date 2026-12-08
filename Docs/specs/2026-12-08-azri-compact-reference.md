# AZRI compact reference (C1)

Status: design, 2026-12-08. The measured next lever of `Docs/specs/2026-12-08-azri-e2-design.md` §3.7.

## 1. Why

e2-1 (`Docs/measurements/2026-12-07-p3.md`, section "Results: e2-1") left correctness at the ceiling and the cost per run unchanged. An AZRI run costs 3.4x (Sonnet) to 4.3x (Haiku, azri-mcp) a Python run, and the reference in context dominates the cost. The Sonnet azri-text medians are 33.2k cache-creation and 85.1k cache-read tokens against 2.4k output tokens. `Docs/reference/azri-mvp.md` is 44,800 bytes, about 18,500 tokens at the measured 0.4126 tokens per byte (`tests/reference_budget_test.cpp`). The first message carries it whole (`bench/ai/driver.hpp`, `first_message`), and every turn reads it again from the cache.

**Hypothesis:** a reference of at most 15,000 bytes, stating the same rules, keeps first-pass at the ceiling and cuts the cost per run by at least 25%.

The hypothesis is tested by measurement, not argued. The compact reference changes no language rule and no safety rule, only what the model reads first. `azri-mvp.md` stays the normative reference. When the two disagree, the compact one is wrong.

## 2. The document

`Docs/reference/azri-compact.md`, English, at most 15,000 bytes (CR bytes not counted, the same measure as the G11 guard).

- **Same scope and order as `azri-mvp.md` §1–§6:** lexical grammar, syntax, precedence, types, static semantics, dynamic semantics. §7–§9 become one line each that points to `azri-toolchain.md` and `azri-mvp.md`.
- **Every rule the checker enforces is one line or one table row.** Rationale, history and spec cross-references are dropped. A rule's diagnostic code is kept where `azri-mvp.md` names one, because the model sees that code in compiler output.
- **Every built-in is listed with its signature, in one table:**
  - every built-in type, constructor, function and string method that `src/azri/typecheck_builtins.cpp` accepts;
  - every keyword and reserved word of `src/azri/resolve.cpp`.
- **Code fences tagged `azri`:**
  - each is a complete module that `azri check` accepts;
  - at most one example per construct where a table cannot state it;
  - fragments go in inline code, never in an `azri` fence.

## 3. Guards (tests)

- `tests/reference_budget_test.cpp` gains a case: `azri-compact.md` is at most 15,000 bytes.
- **A names test:** every keyword, reserved word, built-in type, constructor, built-in function and string method appears in `azri-compact.md` as inline code. The list is held in the test, with a comment naming the source files it mirrors. A new built-in without a compact-reference line fails this test.
- **A fence test:** every `azri` fence of `azri-compact.md` passes the front end (parse, resolve, type check) with no error diagnostic, using the library entry points the existing tests use.

## 4. The arm

`azri-compact` is `azri-text` with the compact reference: the same tools, no MCP, and the same first message, except that the reference part is the text of `azri-compact.md`.

- **Opt-in like `azri-skel`:** it is in `known_arms` but not in `all_arms`.
- `run` and `run --chains` accept it.
- The report adds the pair `azri-compact vs azri-text` (the reference effect).
- Fake-claude tests cover:
  - `first_message` for the arm carries the compact text and not the full one;
  - a run record names the arm.

## 5. Measurement and decision

`compact-1`: `azri_ai_bench run --label compact-1 --models claude-sonnet-5-5,claude-haiku-5-5 --arms azri-compact --seed 1 --jobs 2`.

- The run covers the same 47 tasks and seed as e2-1, which supplies the azri-text side: nothing azri-text reads has changed since.
- The release build is the one after both cards land.
- Records: `bench/ai/results/compact-1/runs.jsonl`.
- Medians come from the transcript method of first-1 and e2-1.

**Adopt** the compact reference as what the AZRI arms load by default when, in each model, all three hold:

- green is 47/47;
- first-pass is at least 46/47;
- the median cost per run is at least 25% below e2-1's azri-text.

**Otherwise** the full reference stays the default. The diagnostics the compact arm hit more often than azri-text name the rules the compact text failed to carry; they go into the next revision, which is measured again. Either outcome is recorded in `Docs/measurements/2026-12-07-p3.md` and in §6 below.

## 6. As measured

compact-1, 2026-12-08: 94 runs with the release build of b418020 and `azri-compact.md` at 14,989 bytes. Details are in `Docs/measurements/2026-12-07-p3.md`, section "Results: compact-1".

| model | green | first-pass | cost per run, median USD (e2-1 azri-text) | change |
|---|---|---|---|---|
| Haiku 5.5 | 47/47 | 47/47 | 0.0108 (0.0147) | −26.5% |
| Sonnet 5.5 | 47/47 | 47/47 | 0.1169 (0.1653) | −29.3% |

**Decision: adopt.** All three conditions of §5 hold in both models. The AZRI arms load `azri-compact.md` by default. `azri-mvp.md` stays the normative reference and remains loadable for runs that reproduce earlier measurements.

Cost by task kind:

- **Brownfield:** the summed cost fell 26% (Haiku) and 31% (Sonnet).
- **Greenfield:** it fell 10% (Sonnet) and rose 15% (Haiku).

The diagnostics show why. Greenfield runs hit codes that azri-text almost never hit, in these runs out of 14 per model:

- AZ-E0107 (a user function called positionally): Haiku 9, Sonnet 4.
- AZ-E0007 (layout): Haiku 7, Sonnet 2.
- AZ-E0201: Haiku 4, Sonnet 1. The causes were a bare `Success`/`Failure` and `checked_add` written as a method.
- AZ-E0602 (a missing `move`): Sonnet 5.

The full reference teaches writing a new module by example; the compact text has no complete example. The next revision is §7.

## 7. Revision compact-2

compact-2 changes only what compact-1's diagnostics named. Nothing else in `azri-compact.md` changes. `azri-mvp.md` still governs.

1. **Calls (§2):** the call rule now carries an example of each form. A user function call names its arguments, `add(total: t, line: s)`. A built-in call is positional, `checked_add(a, b)`.
2. **One complete module, `tally.azr` (§2), in `azri fmt` layout.** It shows:
   - named and positional calls;
   - `move` of a non-copy local into a call;
   - `ExitCode.Success` and `ExitCode.Failure`;
   - `try`, and `for` over `Ref<String>`;
   - `checked_add` as a free function;
   - nested `match` with block arms.

   The fence test now checks it: `azri check` accepts it, and `azri run` prints the sum of a file of integers.
3. **The §4 table:**
   - The `ExitCode` and `IoError` variants are written qualified.
   - `checked_*` and `wrapping_*` are written as free-function calls.
   - `args` states that the program name is not included. The full reference says so; the compact text did not.

The budget becomes 16,500 bytes (`tests/reference_budget_test.cpp`). compact-2 is 16,315 bytes: the example takes 1,036 bytes, and its introduction, the fence lines and the three table fixes take the rest.

**Measurement compact-2:** the command of §5 with `--label compact-2`, against compact-1 and e2-1.

**Keep compact-2 when, in each model:**

- green is 47/47;
- first-pass is at least 46/47;
- the greenfield runs that hit AZ-E0107, AZ-E0201 or AZ-E0602 are fewer than in compact-1;
- the median cost per run stays at least 25% below e2-1's azri-text.

**Otherwise** compact-1's text is restored.

### As measured: compact-2

compact-2 was run on 2026-12-08: 94 runs, the same build as compact-1, and `azri-compact.md` at 16,315 bytes.

| model | green | first-pass | cost per run, median USD (vs e2-1) | cost of all 47 runs (vs e2-1, vs compact-1) | output tokens, median (compact-1, e2-1) |
|---|---|---|---|---|---|
| Haiku 5.5 | 47/47 | **45/47** | 0.0111 (**−24.5%**) | 0.740 (−16.6%, −10.8%) | 7,176 (7,402; 7,207) |
| Sonnet 5.5 | 47/47 | 47/47 | 0.1130 (−31.6%) | 5.986 (−28.5%, −7.2%) | 2,272 (2,822; 2,366) |

What the revision changed in greenfield runs:

- The runs that hit AZ-E0107, AZ-E0201 or AZ-E0602 fell from 14 to 7 (Haiku) and from 10 to 5 (Sonnet).
- AZ-E0201 and AZ-E0007 no longer occur.
- Greenfield cost fell 21% (Haiku) and 16% (Sonnet) against compact-1.

**Decision: compact-1's text is restored.** Haiku fails two of the four conditions: first-pass is 45/47 (two runs needed one repair round each), and the median cost is 24.5% below e2-1, short of 25%. The difference from 47/47 is inside the Wilson intervals. The rule was fixed before the run, so it is applied as written.

Sonnet improved on every measure. Its output tokens fell 19.5% against compact-1, which matters because output is the most expensive token. A later revision can start from this evidence. The next measurement is the long-horizon chains (`Docs/plans/2026-12-08-azri-p3-long-horizon.md`), not another compact revision.
