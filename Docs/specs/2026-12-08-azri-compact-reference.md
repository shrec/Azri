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

(Filled in after compact-1.)
