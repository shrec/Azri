# P3 long horizon — chains of brownfield steps on code the model wrote

**Goal:** measure whether models keep writing correct code when each change lands on code that earlier sessions wrote, not on a clean reference. The owner (2026-12-08) expects long-horizon brownfield work to matter more than greenfield. AZRI's claim is that explicit ownership, effects and contracts keep accumulated code correct; a single-task benchmark cannot show that.

**Why:** in first-1 every brownfield task started from the same hand-written base program, so no task ever met the model's own earlier code. A chain does: step k starts from the program as step k-1 left it.

**Format:** the formats of `Docs/plans/2026-12-07-azri-p3.md` (Contract) and `Docs/measurements/2026-12-07-p3.md` (cases, `task.json`, edit blocks, messages, rounds, records) apply unchanged unless this plan says otherwise. The design rules 1, 3, 5 and 6 of `Docs/plans/2026-12-08-azri-p3-hard-tier.md` apply to every step.

## Hypotheses

**What decides (owner, 2026-12-08).** AZRI is compared with the other languages (python, cpp) on five measures, in this order:

1. **Repeated repairs.** How many repair loops a chain needs in total, and at which steps.
2. **Time.** Which language reaches the finished project sooner with AI, in wall-clock time.
3. **Logic-bug surface.** Which language leaves less room for logic bugs.
4. **Finding a bug.** Once a failure is seen, how quickly it is located and fixed.
5. **How early a bug is caught.** The stage at which each failure first shows. A language that stops a class of bugs earlier, or makes it impossible to write, wins.

Token counts and code size are reported but do not decide.

- **H-LH1 repeated repairs.** Over a chain, the AZRI arms need no more repair rounds in total than Python and C++, and their repair rounds do not grow faster with the step index.
- **H-LH2 time to the finished project.** A chain unit's wall-clock time is the sum of its steps' `seconds`, until the last step is green. In the AZRI arms it is no longer than Python's and C++'s.
- **H-LH3 logic-bug surface.** The AZRI arms produce no more logic bugs than Python and C++. Logic bugs are counted in three ways:
  - rounds that build but fail a hidden case;
  - regressions, where a carried case fails;
  - steps that end only after a reset.
- **H-LH4 finding a bug.** For each step whose first round fails: the rounds, and the summed round `seconds`, from the first failed round until the step is green. A step never green counts all its remaining rounds and time. In the AZRI arms the median is no higher than Python's and C++'s.
- **H-LH5 how early.** Every failure in a chain is placed at the first stage that showed it:
  1. **static:** inside the session, the AZRI checker or the C++ compiler rejected the code, or Python raised a syntax error;
  2. **crash:** inside the session, a self-test ended in a panic, a crash or an uncaught exception;
  3. **visible:** inside the session, a self-test printed wrong output;
  4. **escaped:** the round's evaluation failed: the delivered code did not build, a hidden case failed, or a carried case failed.

  Stages 1–3 come from the transcripts and stage 4 from the records. In the AZRI arms a larger share of failures stops at stage 1, and fewer reach stage 4, than in Python and C++.

  **Stage patterns, fixed before chains-1.** They apply to the text of each Bash tool result in a session. A result is placed at the lowest stage whose pattern it contains:

  | stage | AZRI | C++ | Python |
  |---|---|---|---|
  | 1 static | `build failed`; `error[AZ-E` and four digits | `build failed`; `: error:`; `undefined reference` | `build failed`; `SyntaxError`; `IndentationError`; `TabError` |
  | 2 crash | `AZ-P` and four digits | `terminate called`; `Segmentation fault`; `Assertion failed` | `Traceback (most recent call last)` |
  | 3 visible | a `fail <case>` line of the visible test runner | the same | the same |

  The visible test runner prints only a failing program's exit code and stdout, so a crash it runs counts as stage 3 in every language alike. Stage 2 counts only crashes the model saw directly.
- **H-LH6 total cost (the owner's prediction, 2026-12-08).** A unit's cost is the sum of `costUSD` over every session of every step, repairs and resets included. A unit that never finishes counts every session it ran. The owner predicts that the median AZRI unit costs no more than the median Python unit, although one AZRI session cost 3.4x one Python session in e2-1 (Sonnet). It is reported per model and arm beside H-LH1–5 and does not override them.
- **The target: total cost per verified change (owner, 2026-12-08).** A language is judged as a production technology, by the full cost of building and maintaining verified software, not by tokens per task. A token count alone never fails an experiment. The report states, per model and arm, in this priority:
  1. **Critical.**
     - Functional correctness: green, first-pass.
     - Escaped bugs: stage 4.
     - Verified changes per hour: green steps over the summed `seconds`.
     - Cost per verified change: summed `costUSD` over green steps, repairs included.
     - Repair and regression cost: rounds and `costUSD` spent after round 1, and on steps with a carried failure.
  2. **High.** Run-time performance of the delivered program, when a chain measures it.
  3. **Diagnostic.** Tokens by kind.

  Two costs this bench cannot observe are recorded as not measured, never as zero:
  - human intervention: every run is unattended, so a unit never finished stands for the case a human would have to take over;
  - infrastructure: build and run CPU.
- **Reported, not decisive:** per-step first-pass and green, and tokens per green step by step index.

Each is decided by measurement on the same models, seed and arms as first-1; none is assumed.

## Corpus

```text
bench/ai/chains/<c>/chain.json                {"id": "<c>", "project": "<p>", "steps": ["<c>-1", ..., "<c>-<n>"]}
bench/ai/chains/<c>/<c>-<k>/task.json         as a brownfield task; "project" is <p>
bench/ai/chains/<c>/<c>-<k>/visible.json hidden.json
bench/ai/chains/<c>/<c>-<k>/ref/main.{azr,py,cpp}.edits
bench/ai/chains/<c>/<c>-<k>/retire.json       optional: names of carried cases this step changes
```

- `chain.json` has exactly the keys `id` (the directory name), `project` (an existing project) and `steps` (3 to 12 step ids, each `<c>-<k>` with k = 1, 2, ... in order, each a subdirectory).
- **State.** `state_0` is the project's program; `state_k` is `state_{k-1}` with step k's reference edits applied, per language. A step's edits apply to `state_{k-1}`, never to the project.
- **Carried cases (implicit carry).** `carried_1` is the project's `cases.json`; `carried_k` (k > 1) is the full hidden set of step k-1. Step k's `hidden.json` holds the step's own cases only: its new cases, and `<name>-s<k>` for each case it retires (the names in its `retire.json`, a JSON array of names, each present in `carried_k`). The hidden set of step k, the one `run`, `test`, `validate` and gate 9 use, is `carried_k` without the retired names, in carried order, followed by the cases of `hidden.json`, and it is `carried_{k+1}`. A case of the file with the name and the identical content of a non-retired carried case is accepted and counted once; with other content it is an error, and so is a retired name in the file (it comes back as `<name>-s<k>`, and the prompt states that change). A carried case that the file leaves out is carried. Exception, so that the chains written before this rule stay valid (stock-chain-2 and stackvm-chain-2 re-add their retired cases under the same name): a `hidden.json` that lists every non-retired carried case may also list a retired name, with its new content. Before this rule every `hidden.json` repeated all of `carried_k` (exchange-chain-4 had 1.38 MB, measured 2026-12-11), which no worker can write and no review packet can hold.
- Chain steps are not tasks: `bench/ai/tasks` is unchanged and a plain `run` never schedules a step.

## Validate gates (added)

7. `chain.json` is valid as above, and every step's `task.json` is a valid brownfield task of the chain's project with `id` equal to its directory name.
8. Per step: gate 3 (visible within hidden, at least 2 more hidden cases; both on the cases of the step's own `hidden.json`), and the carried-case rule above.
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

When chain records are present, `report` adds a chain section per (model, arm), in `bench/ai/report_chains.cpp`. Groups 1–5 are the deciding measures, in the owner's order. Every row below is implemented (card LH-7 for the record-based rows, card LH-8 for stages 1–3); the definitions and column names are in `Docs/measurements/2026-12-07-p3.md`, section Report, "Chains":

1. Repeated repairs:
   - repair rounds in total, per unit and summed over units (implemented);
   - repair rounds by step index (implemented);
   - steps green / total (implemented).
2. Time:
   - per unit, the summed `seconds` of its steps (implemented);
   - the time until its last step is green, and the median over units (implemented: finished units k/n, median finished-unit seconds, median all-unit seconds).
3. Logic-bug surface, per arm:
   - rounds that built but failed a hidden case (implemented);
   - steps with `carried_failed` not empty, the regressions (implemented);
   - steps marked `after_reset` (implemented).
4. Finding a bug (implemented): for the steps whose first round failed, the rounds and the summed round `seconds` from the first failed round until green. Reported as n, median repair rounds, median seconds and never green k/n, per arm, with `bugfix` steps also shown separately.
5. How early:
   - stage 4, from the records: rounds whose build failed, rounds that built but failed a hidden case, and steps with a failing carried case (implemented, card LH-7);
   - stages 1–3, from the transcripts: failures per stage, and each stage's share of all failures, per arm (implemented, card LH-8: `report <runs.jsonl> --transcripts <dir>` adds the section `## Stages`; its patterns are the table under H-LH5, repeated with their sources in `Docs/measurements/2026-12-07-p3.md`, section Report).
6. Reported, not decisive (implemented):
   - first-pass and green by step index;
   - mean horizon (steps green in a row from step 1, per unit);
   - tokens per green step by step index.

The pairs on per-step first-pass with Wilson intervals are `azri-text vs python`, `azri-mcp vs python`, `azri-text vs cpp` and `azri-mcp vs cpp` (implemented). Measures 1–5 are compared arm by arm, one row per arm in each table. The stop gate is unchanged.

The record-based rows (groups 1–4 and stage 4) were one card, LH-7. Stages 1–3 need the transcripts and were a second card, LH-8. Both run before chains-1.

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
4. **LH-7 record-based measures** (`bench/ai/report_chains.cpp`, its tests, the Report section of the measurement doc): the rows of Report groups 1–4 and stage 4 marked "to add", and the pairs against `cpp`. They are computed from the fields the chain records already carry (`rounds` with their `seconds`, `build_ok`, `passed` and `total`; `category`, `after_reset` and `carried_failed`), so the record format does not change. Independent of LH-3..5.
5. **LH-8 stages 1–3 from the transcripts** (`report --transcripts <dir>`, a stage classifier, its tests with transcript fixtures for each language, and the measurement doc): each tool result of a self-test or check run inside a session is placed at stage 1, 2 or 3, or none. The patterns per language are written into the measurement doc before chains-1 and are not changed after it starts. Independent of LH-7.

The chain corpus is fixed when its cards are accepted (hard-tier rule 6). The first measurement, `chains-1`, runs after these cards: `run --label chains-1 --chains all --arms python,cpp,azri-text,azri-mcp,azri-skel --models claude-sonnet-5-5,claude-haiku-5-5 --seed 1 --jobs 2`. Its verdict is H-LH1..5 in the owner's order: repeated repairs, time to the finished project, logic-bug surface, finding a bug, how early a bug is caught.
