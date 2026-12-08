# P3 long horizon — chains of brownfield steps on code the model wrote

**Goal:** measure whether models keep writing correct code when each change lands on code that earlier sessions wrote, not on a clean reference. The owner (2026-12-08) expects long-horizon brownfield work to matter more than greenfield. AZRI's claim is that explicit ownership, effects and contracts keep accumulated code correct; a single-task benchmark cannot show that.

**Why:** in first-1 every brownfield task started from the same hand-written base program, so no task ever met the model's own earlier code. A chain does: step k starts from the program as step k-1 left it.

**Format:** the formats of `Docs/plans/2026-12-07-azri-p3.md` (Contract) and `Docs/measurements/2026-12-07-p3.md` (cases, `task.json`, edit blocks, messages, rounds, records) apply unchanged unless this plan says otherwise. The design rules 1, 3, 5 and 6 of `Docs/plans/2026-12-08-azri-p3-hard-tier.md` apply to every step.

## Hypotheses

- **H-LH1 correctness over the horizon.** Per-step first-pass and green of the AZRI arms do not fall behind Python's as the step index grows.
- **H-LH2 regressions.** The AZRI arms break carried behaviour (cases an earlier step or the project established) no more often than Python.
- **H-LH3 cost over the horizon.** The ratio of AZRI to Python tokens per green step does not grow with the step index.

Each is decided by measurement on the same models, seed and arms as first-1; none is assumed.

## Corpus

```text
bench/ai/chains/<c>/chain.json                {"id": "<c>", "project": "<p>", "steps": ["<c>-1", ..., "<c>-<n>"]}
bench/ai/chains/<c>/<c>-<k>/task.json         as a brownfield task; "project" is <p>
bench/ai/chains/<c>/<c>-<k>/visible.json hidden.json
bench/ai/chains/<c>/<c>-<k>/ref/main.{azr,py,cpp}.edits
bench/ai/chains/<c>/<c>-<k>/retire.json       optional: names of carried cases this step changes
```

- `chain.json` has exactly the keys `id` (the directory name), `project` (an existing project) and `steps` (3 to 10 step ids, each `<c>-<k>` with k = 1, 2, ... in order, each a subdirectory).
- **State.** `state_0` is the project's program; `state_k` is `state_{k-1}` with step k's reference edits applied, per language. A step's edits apply to `state_{k-1}`, never to the project.
- **Carried cases.** `carried_1` is the project's `cases.json`; `carried_k` (k > 1) is step k-1's `hidden.json`. Step k's `hidden.json` must contain every case of `carried_k` with identical content, except the names in its `retire.json` (a JSON array of names, each present in `carried_k`); a retired case may reappear under the same name with its new expectation, and the prompt states that change.
- Chain steps are not tasks: `bench/ai/tasks` is unchanged and a plain `run` never schedules a step.

## Validate gates (added)

7. `chain.json` is valid as above, and every step's `task.json` is a valid brownfield task of the chain's project with `id` equal to its directory name.
8. Per step: gate 3 (visible within hidden, at least 2 more hidden cases), and the carried-case rule above.
9. Per chain and language, for k = 1..n: `state_{k-1}` fails at least one hidden case of step k, and `state_k` builds and passes every hidden case of step k. Every `state_k` has at most 2000 lines in every language and at most 760 lines in `main.azr` (the line budget under Rules for the steps); otherwise the step's edits path gets `invalid <step edits path>: state_<k> main.azr has <N> lines, more than 760` (for the other languages `state_<k> main.<ext> has <N> lines, more than 2000`). The state is still built and run.

A failing chain prints `invalid <path>: <reason>` lines like the other gates, one per step and language. Success prints `<n> projects, <m> tasks, <c> chains valid`.

Gate 9 runs on the validate worker pool, per state and not per chain: per chain and language only the state texts `state_1..state_n` are computed one after the other (each is the one before it with a step's edits applied: cheap, no build, and an edit block that does not apply ends that chain and language at that step). Then every `state_k` is built as a job of its own (`state_0` is the project base that gate 1 built), and, after all builds, each step's no-op check and its reference check run as jobs of their own, each in its own cases directory because `state_k` is run by step k and by step k+1. The report lines, their texts and their order do not depend on the worker count. The cases of one job stay sequential.

`validate --part tasks` runs gates 1-6 and prints `<n> projects, <m> tasks valid`; `--part chains` runs gates 1 and 7-9, does not apply `--min-tasks`, and prints `<n> projects, <c> chains valid`; without `--part` all gates run as before. Any other value is a usage error (exit 2). ctest `azri_ai_validate` runs `--part tasks` and `azri_ai_validate_chains` runs `--part chains`, so each stays within AIWorkHub's 300 s limit per check.

## Protocol (`run --chains`)

- `run --chains <c,...>` (or `--chains all`) schedules models × arms × chains instead of tasks; `--chains` with `--tasks` is a usage error (exit 2). Without `--chains` nothing changes.
- A **chain unit** is one (model, arm, chain). Units are sorted and shuffled exactly like triples today (the Fisher–Yates over `mt19937_64(seed)`); `--jobs` runs units in parallel, the steps of one unit run in order.
- A unit has one workspace for all its steps. Before step 1 it holds the project's base file for the arm, as a brownfield run. Before each step `visible.json` is replaced with that step's visible cases and `test.sh` stays as it is.
- **Each step is a fresh claude process** (a new session; nothing of the earlier conversation is carried): its messages and rounds are exactly those of a brownfield run of that step, with the step's prompt and visible cases, and its hidden cases are evaluated the same way after each round.
- **Carry and reset.** When a step ends green, the workspace program as the model left it is the start of the next step. When it ends without green (also `timeout` or `error`), the workspace program is replaced with `state_k` of the arm's language, and every later step of the unit is marked `after_reset`.
- After each step the program as the step left it (before any reset) is saved next to the transcript as `<transcripts>/<key with / replaced by _>.<ext>`, so the evolution of the code stays available for analysis.
- **Records.** One record per step, the run record of today with key `<model>/<arm>/<c>-<k>`, `task` `<c>-<k>`, `kind` `brownfield`, plus `chain` (`<c>`), `step` (k), `after_reset` (bool) and `carried_failed` (the names, in hidden order, of the failing hidden cases of the last round that are in `carried_k`). Records without these fields stay valid.
- **Resume.** A unit whose steps are all recorded is skipped. A unit with steps 1..j recorded restarts at step j+1 from step j's saved program when step j was green, else from `state_j`; `after_reset` continues from the records.

## Report

When chain records are present, `report` adds a chain section per (model, arm): steps green / total; first-pass and green by step index; mean horizon (steps green in a row from step 1, per unit); steps with `carried_failed` not empty (regressions); tokens per green step by step index; and the pairs `azri-text vs python`, `azri-mcp vs python` on per-step first-pass with Wilson intervals as today. The stop gate is unchanged.

## Chains (3)

One chain per project, 6 steps each, so a unit is 6 sessions and the full run is 3 chains × 5 arms × 2 models = 30 units, 180 steps.

| chain | project | shape of the steps |
|---|---|---|
| `ledger-chain` | ledger | a new transaction kind, then a report that must handle it, then a refactor of the parser both use, then a bug fixed in code a previous step added, then a feature over the refactored parser, then a validation rule across all kinds |
| `stock-chain` | stock | the same pattern over items, orders and reservations |
| `stackvm-chain` | stackvm | the same pattern over instructions, the assembler and the trace output |

Rules for the steps:
- Every step from 2 on changes or extends code that an earlier step of the chain introduced (named in the step's design note in its card), so a model must work with code it or another session wrote.
- Categories across a chain: at least two `feature`, one `refactor` and one `bugfix` of a defect present in `state_{k-1}`. A refactor step cannot leave behaviour fully unchanged: gate 9 needs `state_{k-1}` to fail a hidden case of step k. So each refactor states exactly one deliberate behaviour change in its prompt, one that no carried case pins (stackvm-chain step 3: digits allowed in label names). Everything else in the step is pinned by the carried cases plus cases that fix existing behaviour.
- Each step has 1 visible case and at least 12 hidden cases beyond the carried ones; at least 3 of them combine the step's rule with a rule of an earlier step.
- `state_n` stays within the 2000-line project limit in every language and within the AZRI limits: 80 statements per body, and at most 760 lines in `main.azr`, which leaves 40 lines below AZ-E0704's 800 for a model's own style. The AZRI projects measure 690 (ledger), 651 (stackvm) and 559 (stock) lines, so the ledger chain grows by at most 70 lines over six steps and the stackvm chain by at most 109: refactors that remove duplication pay for features. A model program that crosses 800 lines fails its build with AZ-E0704; that is a measured limit of the MVP's single-file programs, reported, not avoided. Gate 9 enforces the line limits on every `state_k` (not only `state_n`), against the step's edits path.

## Cards

1. **LH-1 corpus and validate** (bench/ai corpus loader and validate, tests, the Corpus and validate sections of the measurement doc): gates 7-9, with fixture chains under `tests/ai_fixtures` (one valid, one per gate failure).
2. **LH-2 driver and report** (`run --chains`, chain records, resume, the report section, the fake-claude fixture chain, the Protocol and Report sections). Depends on LH-1.
3. **LH-3..5 data**: one card per chain, each passing `azri_ai_validate`. Depend on LH-1; independent of each other and of LH-2.

The chain corpus is fixed when its cards are accepted (hard-tier rule 6). The first measurement, `chains-1`, runs after all five cards: `run --label chains-1 --chains all --arms python,cpp,azri-text,azri-mcp,azri-skel --models claude-sonnet-5-5,claude-haiku-5-5 --seed 1 --jobs 2`.
