# AZRI scale chains (S1)

Status: design, 2026-12-08. Follows chains-1 (`Docs/measurements/2026-12-07-p3.md`, section "Results: chains-1"). The measures, their order and their rules are those of `Docs/plans/2026-12-08-azri-p3-long-horizon.md`, H-LH1–6, and nothing here changes them. On 2026-12-09, `Docs/specs/2026-12-09-azri-complex-app.md` (S2) replaced the project `depot` with `exchange`. The rest of this spec (B1, the step kinds, the case rules, the ceiling rule) stays in force.

## 1. Why

chains-1 put every arm at the ceiling: 108 of 108 steps were green on the first round, with no repair, no regression and no escaped bug. Three things made the steps easy:

- **Size.** The programs had 500–740 lines.
- **Scope.** Each step changed 5–20 lines.
- **Locality.** Each prompt named every rule its hidden cases checked and every command the change touched, so the model never had to find where a change propagates.

At that size nothing separates the languages on H-LH1–5, and only AZRI's cost shows. The owner's experience is that the pain of development starts once a project grows large. S1 measures that regime.

**Hypothesis H-S1 (the owner's).** On a larger program, with changes that cut across it, Python and C++ need more repair rounds and leave more escaped and regressed failures than AZRI. AZRI's checker stops a larger share of failures before any test runs. The verdict is H-LH1–6, in the plan's order.

## 2. The project `depot`

**Prerequisites.** A large AZRI program cannot be written today. AZRI caps a file at 800 lines (AZ-E0704, `max_lines` in `src/azri/typecheck.cpp`), and an MVP program is one module with no imports. The cap is part of the design: small files, with every name resolved at compile time. A large program is therefore several files. S1 needs two things first:

- **M1, AZRI modules** (`Docs/specs/2026-12-08-azri-modules-m1.md`). A program is several `.azr` files. A module names the modules it uses and qualifies every item it takes from them, and every name still resolves at compile time.
- **B1, multi-file benchmark projects.** A project, a step's reference edits and a session's program are a set of files, not one `main.<ext>`.

**The project.**

- It joins the validated `stock` and `ledger` projects into one warehouse-and-books program and links them:
  - a `receive` at a price posts an expense;
  - a `ship` at a price posts income;
  - `summary` and `levels` read the same journal.
- It is split into the same modules in every language: the journal, stock, books, the link and the command line. Each file stays under 800 lines.
- At state 0 it holds every command of both projects plus the link: about 1,200 lines of Python.
- It is a project of `bench/ai/projects/` like the others, with `cases.json` and `description.md`, and passes the same validate gates.

## 3. The chain `depot-chain`

Ten steps, in this fixed mix. The mix is fixed before any step is written and is not tuned to any language:

| kind | steps | what makes it a scale step |
|---|---|---|
| cross-cutting rule | 3 | one stated rule that changes the output of at least five commands; the prompt states the rule once and does not list the commands |
| representation change | 2 | a refactor that touches at least ten functions, with one stated behaviour change so that hidden cases can see it |
| interacting feature | 2 | a new command or option whose result depends on at least two earlier steps' rules |
| bugfix by symptom | 2 | a defect in a helper that at least three commands share; the prompt gives the wrong output of one command, not the location |
| requirement change | 1 | an earlier step's rule changes; the carried cases that pinned the old rule are retired (`retire.json`) |

**Cases.**

- Two visible cases per step.
- At least 20 hidden cases per step, at least 8 of which run commands the prompt does not name.
- The carried cases of every earlier step.

**What a hidden case may check.** Only a rule stated in this step's prompt or an earlier one, the chain format's Rule 1. A rule may be stated once and still bind every command. That is the difference from chains-1: the model has to find where a rule applies.

## 4. Measurement and decision

- `scale-1`: `run --chains depot-chain --models claude-sonnet-5-5,claude-haiku-5-5 --arms python,cpp,azri-compact --jobs 3`, three times, with `--seed 1`, `2` and `3`, under the labels `scale-1a`, `scale-1b` and `scale-1c`. That gives 18 units of 10 steps.
- The stage patterns are those fixed in the plan (ed5b65c). The report is `report --transcripts`, with cards LH-7 and LH-8.
- **Verdict:** H-LH1–6, per model, over the three labels.
- **Ceiling rule.** If every arm of a model is first-pass green on at least 95% of its steps, S1 is at the ceiling too. That is recorded as the finding for that model, and the next lever is size (a project several times larger), not easier or harder prompt wording.

## 5. Order of work

1. **M1, AZRI modules.** This is a language change, so it gets its own design spec before any card: the syntax, the resolution and visibility rules, the diagnostics, and what `azri check`, `run`, `test` and `fmt` take. It is decided by the owner and measured like every other rule.
2. **B1, multi-file benchmark projects.** The chain format, the edits, `test.sh` and `validate` take a set of files per language.
3. **S1-1:** the project `depot` in three languages, with its cases and description, joining `stock` and `ledger` and adding the link.
4. **S1-2:** steps 1–5 of `depot-chain`.
5. **S1-3:** steps 6–10 of `depot-chain`.

Each card declares `git diff --check` as its validation. The repository quality checks are the build and test gate, `ai-validate` included. The chain README gives each step's kind from the table in §3 and the commands its hidden cases reach.
