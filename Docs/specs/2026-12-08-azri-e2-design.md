# AZRI E2: string built-ins, typed holes, templates

Status: design of wave E2, dated 2026-12-08. Sources: the owner's direction of 2026-12-08, `Docs/AZRI_MANIFESTO.md` §11, the interim first-1 benchmark data below, and five owner-run evaluation sessions (Copilot, GLM 5.4, Kimi 3.1, Qwen 4 and the bench models).

## 1. Owner direction

Do not simplify the syntax or weaken a safety rule because of today's token numbers. First make the template store and the essential standard library work, then measure again.

## 2. Measurements (first-1, interim, 222 of 376 runs)

Correctness: every arm is at first-pass parity (26/27 to 34/34 per model and arm).

Cost per run, median of the provider-reported `total_cost_usd` (price-weighted, so cache reads count at their real price):

| model | python | cpp | azri-text | azri-mcp |
|---|---|---|---|---|
| claude-haiku-5-5 | 0.0038 | 0.0048 | 0.0137 | 0.0164 |
| claude-sonnet-5-5 | 0.0563 | 0.0695 | 0.1638 | 0.1679 |

Where the gap comes from (claude-sonnet-5-5, azri-text minus python, medians of the token parts): the first call's context is 26.0k tokens against 7.4k, so the reference adds about 18.6k tokens to every run. Priced at the provider's rates, cache creation adds about 22.3k tokens (≈75% of the gap), cache reads about 70.9k (≈19%), output about 0.9k (≈12%). The parts are medians, so they do not sum exactly.

Conclusion: the reference loaded into context, not syntax verbosity, is most of today's cost. Output tokens, where verbosity lives, are about one eighth of the gap.

Diagnostics in the AZRI transcripts, counted once per run: AZ-E0603 `invalid move operand` 17, AZ-E0602 (a non-copy place used by value) 12, everything else at most 4.

Helpers the models wrote themselves (once per run, 115 AZRI runs against 62 Python runs): a `split_*` function in about 15 AZRI runs and no Python run; `is_digit` 13 against 2; `contains` 2 against 0; `pad` 2 against 0. AZ-E0602 hits most often where a `String` local goes to a built-in that only reads it (`print(text: x)`, `a.concat(other: b)`).

## 3. Decisions

1. **E2-01 string built-ins and read-only built-in arguments.** Add `split`, `join`, `contains`, `starts_with`, `ends_with`, `find` and `trim` (exact rules in the card). A `String` argument that a built-in only reads takes a place without `move` or `clone` and never consumes it. This removes the AZ-E0602 class at built-in calls without weakening any rule: the built-in never keeps the value.
2. **E2-02 typed holes.** `hole` becomes an expression and a statement. `check` passes with holes and lists each one as a task: its expected type, the names in scope with their types, and the allowed effects. `run` and `test` refuse a program that still has a hole. This is the base the templates need (manifesto §11).
3. **E2-03 templates.** Designed in its own card after E2-02 lands, keeping the owner's rules of manifesto §11: a template fixes structure and the AI writes only logic; choosing and inserting a template is deterministic (`azri skeleton`), never the AI's job; the catalog stays out of the model's context; a template is ordinary tested AZRI code that the source uses, not copies.
4. **Reference budget.** The `azri-mvp.md` guard rises from 43,000 to 44,500 bytes, still inside G11 (about 44,800 bytes). E2-01 may add at most 900 bytes and E2-02 at most 600, so neither has to reword existing rules. A rewording that merges sentences with different tags promotes a [proposal] to [spec], which E1-02 showed.
5. **Measured next lever, not part of this wave.** A compact reference loaded in place of the full one, as its own bench arm, measured against the full reference. It changes no rule, only what the model reads first.

## 4. Measuring again

After E2-01..03: rebuild release, run the AZRI arms on the same tasks and seed, and report first-pass, AZ-E0602/E0603 counts, helper functions written, output tokens and cost per run against first-1. Templates get their own arm (with and without `azri skeleton`), as manifesto §11 asks.
