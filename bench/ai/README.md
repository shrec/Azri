# bench/ai: the AI benchmark harness

`azri_ai_bench` (built from this directory) validates the task corpus, tests a program on
its cases, runs the model arms and reports on them. The plan is
`Docs/plans/2026-12-07-azri-p3.md` and the method is `Docs/measurements/2026-12-07-p3.md`.
This file documents the model's session and the external suites.

## The model's session

Every claude process of a task, a chain step or a suite step is started by `claude_argv`
(`bench/ai/driver.cpp`) as `claude -p --input-format stream-json --output-format stream-json
--verbose --model <m> --restricted --strict-mcp-config --permission-prompts none
--no-session-persistence --max-turns <n> --tools <tools> --allowedTools <rules>`, plus
`--mcp-config` with the azri server in the mcp and skel arms. Its cwd is the unit's workspace
under `--work` (by default under `.scratch/ai-bench/<label>/`).

The workspace is its own empty git repository (card HARN-2). Before the first conversation of
every task run and suite or chain step opens, `open_conversation` gives the workspace a
`.git` unless one is already there (an existing one is kept). The same happens for every arm
and for opencode. It is the minimal repository git recognizes, written without a git
executable: `HEAD` holding `ref: refs/heads/main`, `objects/`, `refs/heads/`, `refs/tags/`
and a `config` with `repositoryformatversion = 0`. When it cannot be written, the run fails
with `the workspace is not its own git repository: <reason>`.

Why: the workspace lies inside the AZRI repository, and Claude Code puts the git status and
the recent commit subjects of the repository around its cwd into the model's system prompt.
The manager measured this on 2026-12-14 with the bench's own flags in a workspace under
`.scratch/ai-bench`:

- Without a repository of its own, the model quoted the AZRI repository's untracked and
  modified files, among them `bench/ai/results/...`, and its commit subjects. Those subjects
  describe suites, checkpoints and harness rules.
- `GIT_CEILING_DIRECTORIES` on the claude process did not help: git then said "not a git
  repository", but Claude Code still reported the outer status.
- After `git init` in the workspace, the model saw only branch `master`, `?? main.py` and no
  commits.

`--restricted` loads no CLAUDE.md, no hooks and no MCP server but the azri one in the mcp
arms, so the git context was the only thing that leaked. Runs before HARN-2 gave the model a
different system prompt (the outer status and subjects) from runs after it.

The `.git` is never part of a program. A session program is the regular files of the
language directly in the workspace (`program.hpp`). So a saved step program
(`out/ai-bench/<label>/transcripts/<unit>-<k>/`), the copy that is judged or evaluated, and
`program_lines` never hold or count it.

## Suites

A suite is a pinned problem of an external multi-step benchmark whose published tests are
pytest files. The first one is SlopCodeBench (github.com/gabeorlanski/scb-problems,
Apache-2.0). Those tests call the program through `--entrypoint "<cmd>"` and check JSON
fields, so they are not exact stdout cases. `judge` runs the published pytest files
unchanged instead of converting them. Step k is judged on `tests/test_checkpoint_1.py` ..
`test_checkpoint_k.py`: its own tests plus every earlier step's tests as regression. That is
the published method, so the numbers can be compared with the published ones.

### suite.json

`bench/ai/suites/<id>/suite.json` of a fetched suite holds exactly these keys, and may hold
`stdin` (the local form is in "Local suites" below):

```json
{
  "id": "scb-circuit_eval",
  "source": "https://github.com/gabeorlanski/scb-problems",
  "commit": "9cd9ca3a51c3d3e2a99d2488a25baf73a2204451",
  "problem": "circuit_eval",
  "command": "circopt",
  "steps": 8
}
```

- `id` is the name of the directory.
- `source` is an https URL.
- `commit` is 40 lowercase hex digits.
- `problem` and `command` are plain names: not empty, with no `/`, `\`, `:` or `..`.
- `steps` is an integer from 1 to 16.
- `stdin` is optional and a boolean (`key 'stdin' is not a boolean` otherwise); absent means
  false. `true` says the program reads standard input, and the first message of each step
  then says how to feed it through `run.sh` (see "run --suites").

Any other shape is refused as `<path>: <reason>` (`bench/ai/suites.cpp`, `load_suite`).

The tracked suites, all of SlopCodeBench at the commit above. The command and step count of
each come from the problem's `config.yaml` and `checkpoint_k.md` files at that commit:

| suite | problem | command | steps | stdin |
|---|---|---|---|---|
| `scb-circuit_eval` | `circuit_eval` | `circopt` | 8 | no |
| `scb-etl_pipeline` | `etl_pipeline` | `etl_pipeline` | 5 | yes |
| `scb-log_query` | `log_query` | `logql` | 5 | no |

`etl_pipeline` reads its pipeline specification as JSON from stdin, and `log_query` takes
`--log-file <path>` and `--query "<sql>"` and reads no stdin.

### Local suites

A suite of our own lives in the source tree, in SlopCodeBench's layout, and is never fetched
(card OWN-1). Its suite.json has `local` in place of `source`, `commit` and `problem`: it
holds exactly `id`, `local`, `command` and `steps`, and may hold `stdin`, with the same
rules and refusals as above, and `start` (see "Start suites" below). The local form is chosen
by the presence of `local`, so a `source`, `commit` or `problem` next to it is an unknown key.

```json
{
  "id": "azri-objgraph",
  "local": "bench/ai/problems/azri-objgraph",
  "command": "objgraph",
  "steps": 6,
  "stdin": true
}
```

- `local` is a directory of the source tree, relative to it: plain names joined by `/`
  (`local '<text>' is not a relative path of plain names joined by /` otherwise). The
  directory must exist; an absent one is a load error,
  `local directory '<text>' does not exist`.
- The judge reads the problem from `<source tree>/<local>/`, and `--data` is not used. The
  fetched-data rule below does not apply, so a local suite is never `not fetched`.
- A step can be listed in `steps` before its tests exist. Judging step k needs
  `tests/conftest.py` and `tests/test_checkpoint_1..k.py` (with `--reference`, also
  `solutions/checkpoint_k/<command>.py`). Without them the step is refused by name before
  anything runs: `<id> step <k>: no <file>`, exit 2. `run --suites` records such a step with
  status `error`.

The tracked local suite is `azri-objgraph` (problem `bench/ai/problems/azri-objgraph`,
command `objgraph`, 6 steps, `"stdin": true`). `objgraph` reads a command script on stdin and
writes deterministic text, and each step forces one ownership or lifetime case: stale handles
with id reuse, non-owning references with cycles, deletion during traversal and subtree
moves, snapshots of cyclic graphs, watchers that delete nodes, and 200,000-command scripts.
All six specs are written, and since card OWN-2 all six steps have their tests and Python
reference (standard library only), so all six are judged. The rationale is in
`Docs/measurements/2026-12-07-p3.md`, section "Suite units".

Step 6 runs scripts of up to 200,000 lines. Every test whose script is over 10,000 lines
carries the marker `scale` (registered in the suite's `tests/conftest.py`). By the owner's
decision speed is not a current target, so `scale` tests count as speed, separately from
correctness. They have a marker, so they are never core tests, and the per-test record keeps
the marker, so a failed `scale` test (in practice a timeout at the 10 s case limit) can be
told apart from a wrong output. Strict green still needs them.

### Start suites

A local suite.json may also hold `start` (card OWN-5). The suite's units then begin at step s
from a given program per language instead of at step 1 with an empty directory:

```json
{
  "id": "azri-objgraph-bf",
  "local": "bench/ai/problems/azri-objgraph",
  "command": "objgraph",
  "steps": 5,
  "stdin": true,
  "start": {"step": 4, "dir": "starts"}
}
```

- `start` holds exactly `step` and `dir`. `step` is an integer s from 2 to `steps`. `dir` is
  plain names joined by `/`, relative to the problem directory (`local`), and must name a
  directory there. `<problem>/<dir>/` holds one subdirectory per language, `python`, `cpp`
  and `azri`, with that language's program files, read like a saved step program. The arm `c`
  needs a `c` subdirectory too (section "The C arm"); the other arms never read it.
- Each refusal names the field and its value: `start 2 is not an object`, `start: missing key
  'dir'`, `start: unknown key '<key>'`, `start step "2" is not an integer`, `start step 1 is
  outside 2..<steps>`, `start dir 3 is not a string`, `start dir '../x' is not a relative path
  of plain names joined by /`, `start directory '<dir>' does not exist in '<local>'`. In a
  fetched suite.json `start` is `unknown key 'start'`, as before. A suite without `start`
  behaves exactly as before.
- `run --suites` never runs or records a step before s. The first pending step of a unit is
  the larger of s and the step after its last recorded one. When it is s, the workspace starts
  with `<problem>/<dir>/<lang>/` of the arm's language. A start directory that is missing or
  cannot be read, or that has no `main.<ext>`, ends `run` with exit 2 before any model runs:
  `<id>: cannot read the start program directory <path>`, or `<id>: the start program
  directory <path> holds no main.<ext>`. A resume after step s starts from the saved program
  of the last recorded step, as in any suite.
- Steps keep their checkpoint numbers. Step k is judged on the tests of checkpoints 1..k, its
  task key is `<id>-<k>` and its record's `kind` is `brownfield`. Its first message is byte for
  byte that of step k of the same suite without `start`: the fixed part already says "Earlier
  parts are already in this directory."
- `judge --suite <start suite> --step k`, with or without `--probe`, works for k >= s. For
  k < s it is refused by name before anything runs, exit 2: `step <k> is before the start
  step <s> of <id>`.
- The report counts the steps that ran: a unit of a start suite has the rows of steps s..n in
  `## Suites`, and its totals row counts only those.

Why (manager measurement, 2026-12-14): `azri-objgraph` was built to force ownership work:
stale handles, cycles of non-owning refs, deletes during walks, watchers that delete. Over 2
Sonnet seeds and 1 Haiku seed, every C++ program chose an index design on its own: nodes in a
vector or map, links as node ids (-1 for null). The result was 0 sanitizer failures in all C++
steps, and `judge --probe` of all 48 Sonnet step programs (200 scripts each) gave 9600/9600 ok.
Mutants of the reference (a stale handle accepted; a deleted node's incoming refs not cleared)
were caught by the probe 200/200 and by the tests, so the probe is not blind. A greenfield spec
cannot force the pointer design; an existing program can. So a start suite measures something
a greenfield suite cannot: extending an existing codebase written in a stated design.

The tracked start suite is `azri-objgraph-bf` (the JSON above): the problem of `azri-objgraph`
with 5 steps. Each language begins at step 4 from a program of checkpoints 1-3 written in a
stated design, and the model writes checkpoint 4 (snapshot and restore of a cyclic graph) and
checkpoint 5 (watchers that delete). The start programs,
`bench/ai/problems/azri-objgraph/starts/<python|cpp|azri>/`, come from cards OWN-4a and OWN-4b.
Until `starts/` exists, loading the suite is refused with `start directory 'starts' does not
exist in 'bench/ai/problems/azri-objgraph'`, so neither `run` nor `judge` takes it yet.

### The data directory

The data of a fetched suite is `<data>/<commit>/<problem>/`. The default `<data>` is
`out/suites` of the source tree, which git ignores. A suite counts as fetched when all of
these exist:

- `tests/conftest.py`;
- for every k in 1..steps: `checkpoint_k.md`, `tests/test_checkpoint_k.py` and
  `solutions/checkpoint_k/<command>.py`.

Otherwise `judge` exits 2 with
`<id>: not fetched: run python bench/ai/fetch_suite.py <suite dir> <data>`.
Nothing is fetched at configure or build time.

### fetch

```sh
python bench/ai/fetch_suite.py bench/ai/suites/scb-circuit_eval [out/suites]
```

It reads the six keys of suite.json and accepts the optional `stdin`, which the fetch does not
use. A suite.json with `local` is refused first, with exit 1 (`a local suite is read from the
source tree ('<local>') and never fetched`). It uses only the Python standard library and git,
and it works in `<data>/<commit>`:

- Without a `.git` there, it runs `git init` and `git remote add origin <source>`. A sparse
  checkout that is not set yet gets `git sparse-checkout set --cone <problem>`; otherwise the
  problem is added with `git sparse-checkout add <problem>`.
- It runs `git fetch --depth 1 --filter=blob:none origin <commit>` and
  `git checkout --detach FETCH_HEAD`.
- It checks that `git rev-parse HEAD` is the commit and prints the problem directory.

A second run, or a run for another problem of the same commit, reuses the checkout. Any git
failure exits non-zero with git's message.

### judge

```sh
azri_ai_bench judge --suite <dir> --step <k> (--lang azri|python|cpp|c --program <dir> | --reference)
                    [--data out/suites] [--scratch .scratch/ai-bench-judge] [--sanitize <list>]
                    [--azri <path>] [--cxx <path>] [--python <path>] [--probe <n>]
```

It judges in `<scratch>/<id>-step-<k>-<lang|reference>` and removes that directory
afterwards. Nothing is written into the data directory.

1. The program directory is copied recursively into `<eval>/program`, without `__pycache__`
   and symbolic links. `--reference` copies `solutions/checkpoint_k` of the data instead.
   The existing `build()` builds it there. A failed build means no pytest run, and exit 1.
2. The entry argv uses absolute paths with `/`:
   - python: `<python> <eval>/program/main.py` (the reference: `<command>.py`)
   - cpp and c: `<eval>/program/main.exe`
   - azri: `<azri> run <eval>/program/main.azr`

   Each element is single-quoted for POSIX `shlex.split` (the conftest's
   `entrypoint_argv`), with `'` written as `'"'"'`.
3. pytest runs once, sequentially, with cwd `<eval>` and a wall limit of 3600 s:

   ```sh
   <python> -m pytest <tests/test_checkpoint_1.py> .. <_k.py> --entrypoint <quoted argv> \
     --checkpoint checkpoint_<k> -p no:cacheprovider -p azri_judge \
     --basetemp <eval>/pytest-tmp -q
   ```

   The environment adds `PYTHONPATH=bench/ai/pytest` (absolute), `PYTHONDONTWRITEBYTECODE=1`
   and `AZRI_JUDGE_OUT=<eval>/results.jsonl`. pytest-xdist is not installed on the host.
   There, on 2026-12-11, the reference of circuit_eval step 8 (566 tests) took 87 s in one
   process.
4. The plugin `bench/ai/pytest/azri_judge.py` writes one JSON line per test after its
   teardown. The fields are `nodeid` (the file's basename, `::`, the rest), `outcome`,
   `markers`, `longrepr` and `sanitizer`.

The judge prints `FAIL <name> [core|<markers>] <reason>` for each failing test, in pytest
order. Then it prints one summary line:

```text
<id> step <k> <lang|reference>: passed <p>/<t>, core <p>/<t>, carried <p>/<t>, skipped <n>, sanitizer <n>
```

Exit codes: 0 when every test passed; 1 when a test failed or the build failed; 2 for a
usage, load, not-fetched or harness error. Harness errors are no Python, pytest not
importable, a collection error, any pytest exit but 0 or 1, a missing or malformed results
file, and a timeout. A harness error carries the tail of pytest's output and is never
counted as a program failure.

The library function `judge_suite` (`bench/ai/suites.hpp`) returns the `Evaluation` of
`driver.hpp`, with one `CaseResult` per test named `test_checkpoint_<j>.py::<test>`. Next to
it is a per-test record with the checkpoint j, the markers, pytest's outcome and the longrepr.

### What the counts mean

- **passed**: pytest passed or skipped the test, and no sanitizer report appeared while it
  ran.
- **core**: the tests without a marker. SCB calls them core; its other tests are marked
  `functionality` or `error`. `azri-objgraph` also marks its long-script tests `scale`
  (see "Local suites").
- **carried**: the tests of earlier steps (j < k), the regression part of step k.
  `carried_failed` lists the carried tests that failed.
- **skipped**: pytest skipped them. They count as passed, with reason `skipped`.
- **sanitizer**: tests failed by a sanitizer report. The reason is `sanitizer: <SUMMARY line>`
  and `CaseResult::sanitizer` holds the report, cut to 2000 bytes. The plugin cuts first, so
  a long report can lose its SUMMARY line, which comes after the stack traces. Then the
  reason is the rest of the report's first `ERROR: ` line. A failed test's reason is
  `failed: <first longrepr line starting with "E ", without the E, trimmed>`.

### Sanitizers

With `--sanitize <list>` on a cpp or c program, the build adds the flags of `sanitize.hpp`. The
judge sets `AZRI_JUDGE_SANITIZER_DIR=<eval>/sanitizer`, and it sets both `ASAN_OPTIONS` and
`UBSAN_OPTIONS` to `log_path='<eval>/sanitizer/report'`. The SCB tests capture the
program's stderr themselves, so a report reaches the judge only through these log files. The
plugin gives each test the files that appeared while it ran.

The quoting rule was measured on the host with llvm-mingw clang 22.1.8:

- `log_path=D:/x/rep` aborts with `AddressSanitizer: ERROR: expected '=' in ASAN_OPTIONS`,
  because the drive colon is an option separator.
- `log_path='D:/x/rep'` works and writes `D:/x/rep.<pid>`.

ctest `azri_tests_suites` checks the quoted form on a path that holds a space. Without
`--sanitize` no sanitizer variable is set, and nothing about sanitizers changes.

### Probe

```sh
azri_ai_bench judge --suite bench/ai/suites/azri-objgraph --step <k> --lang <l> --program <dir>
                    --probe <n> [--sanitize <list>] ...
python bench/ai/probe_run.py --label <l> --suite azri-objgraph --seeds <n>
                             [--sanitize address,undefined] [--bench <azri_ai_bench>] [--azri <azri>]
```

Why it exists (card OWN-3): tests judge only the paths they run, and so do the sanitizers,
since ASan and UBSan report only a bad access that executes. In `scb-etl-h1-1` (Sonnet 5.5)
the C++ program of `etl_pipeline` step 3 dereferenced a null pointer on a `rename` given as
from/to, and UBSan caught it only because one hidden test took that path. The probe measures
how much memory and lifetime bug surface is left in programs that already pass, per
language: it runs n seeded random scripts on a finished program and compares each with the
Python reference of the same checkpoint. It is post-hoc: it never runs during `run` and never
feeds a repair message.

- `--probe <n>` (1 to 10,000) runs `<problem>/probe/test_probe.py` instead of
  `tests/test_checkpoint_1..k.py`, with `--probe-seeds <n>` after `--checkpoint`: one test
  per seed 1..n. The program copy, the build, `--sanitize` and the sanitizer report per case
  are the judge's.
- `probe/gen.py` of `azri-objgraph`: `script(seed, k)` is a well-formed script of parts 1..k
  (never a malformed line), at most 300 lines and 60 live nodes, whose first line is
  `# probe seed <seed> checkpoint <k>`. It is biased toward stale and unknown handles and ids
  reused after a delete, refs to nodes that are then deleted and ref cycles, moves into a
  descendant and deep moves, prune, snapshot and restore after deletes and id reuse (part
  4), and watchers that delete their own node, other watchers' nodes or whole subtrees (part
  5). It draws from splitmix64, never from `random` or hash order, so a seed gives the same
  script on every OS and Python 3.10 and later.
- Each case runs the reference `solutions/checkpoint_k/objgraph.py` and the program on the
  same stdin, each with the 10 s limit, and asserts the same stdout (CR LF read as LF) and
  exit code. A failure's message starts with its class, the first that applies: `TIMEOUT`,
  `PANIC` (exit 4 and an AZRI `panic[...]` report on stderr), `EXCEPTION` (a Python traceback
  on stderr), `CRASH` (an exit code other than 0, 1 and 2, or killed), `MISMATCH`.
- The judge prints the FAIL lines as above and then one summary line:

  ```text
  <id> step <k> <lang|reference> probe: cases <n>, ok <a>, mismatch <b>, crash <c>, sanitizer <d>, panic <e>, exception <f>, timeout <g>
  ```

  A case with a sanitizer report counts as `sanitizer` whatever its message. Exit 0 when
  every case is ok, 1 otherwise, 2 as for judge. A case that failed without a class word
  (the reference itself failed) is a harness error, never a count of the program.
- Refusals, by name: `<id> step <k>: no probe/` for a suite without a probe directory (every
  fetched suite), and `<id> step <k>: no solutions/checkpoint_<k>/<command>.py` for a step
  without its reference, for a program as well. Without `--probe` judge is byte for byte
  what it was.
- Reading the counts: `crash` and `sanitizer` are a crash or undefined behaviour of C++ or C,
  `panic` is AZRI's safe failure (a checked index or contract, never undefined behaviour),
  `exception` is Python's. `mismatch` also catches plain spec divergence, which shows in every
  arm alike; report it apart from the memory classes.
- What it cannot see: leaks. Windows ASan has no LeakSanitizer, so the host cannot see a
  leak of a C++ or C program; a Linux run comes later.
- `python bench/ai/problems/azri-objgraph/probe/selftest.py [--seeds <n>]` (default 10)
  checks that the generator is deterministic, also in two other processes with
  PYTHONHASHSEED 0 and 1, that every line is a command of the script's parts, and that each
  reference exits 0, never prints `malformed line`, agrees with itself on a second run and
  shows the lifetime cases of its parts. A checkpoint without a reference is named as
  skipped.
- `probe_run.py` runs `judge --probe` on every saved step program
  `out/ai-bench/<l>/transcripts/<model>_<arm>_<suite>-<k>/` (the arm gives the language;
  `--sanitize` goes to cpp and c only) and prints, per model, a markdown table with one row per arm
  and step and a total row per arm. A step without `main.<ext>`, with a failed build or a
  refusal shows it in its note and adds nothing to the totals. `--bench` defaults to
  `out/gnu/bench/ai/azri_ai_bench(.exe)` when it exists. Standard library only.

### run --suites

```sh
azri_ai_bench run --label <l> --claude <path> --suites <id>[,<id>...] [--data out/suites]
                  [--models <m,...>] [--arms <a,...>] [--seed 1] [--jobs 1] [--keep] ...
```

`run --suites` measures the arms on the suites step by step (card SCB-2). The protocol is the
section "Suite units" of `Docs/measurements/2026-12-07-p3.md`; the code is `suite_run.hpp`.

- Suite `<id>` is `<root>/suites/<id>/suite.json`, and `--data` is the data directory of
  `judge`. An unknown suite (`<path>: <reason>`) or one that is not fetched (the fetch
  command above) ends `run` with exit 2 before any run. `--suites` cannot be combined with
  `--tasks` or `--chains`, and suite mode reads no corpus.
- A unit is one (model, arm, suite), scheduled, seeded and resumed like a chain unit. Its key
  is `<model>/<arm>/<suite>` and the key of step k is `<model>/<arm>/<suite>-<k>`.
- The unit has one workspace for all its steps and one fresh model process per step. There
  is no `test.sh` and no `visible.json`; the bench writes `run.sh` into it before every step.
- `bash run.sh <args...>` lets every arm run its program on its own inputs (`azri-mcp` also
  has `mcp__azri__run`). Its one line is `exec '<bench>' exec --lang <l> --dir .
  [toolchain options] [--sanitize <list>] -- "$@"`. `azri_ai_bench exec` builds the
  workspace program as the judge does (directory form, `build()`, the run's toolchain and
  sanitizers) in `.azri_ai_run` of the workspace, which is never a program file and is
  removed afterwards. A failed build prints `build failed` and the build output and exits 1.
  Otherwise it runs the program with exactly the given args in the current directory and the
  10 s case limit, and passes stdout, stderr and the exit code through.
- `exec` passes its own standard input to the program, byte for byte: `bash run.sh <args> <
  <file>` feeds the program the file. On Windows exec's stdin is switched to binary first, as
  its stdout and stderr are, so CR LF stays CR LF and a Ctrl-Z (0x1A) byte does not end the
  input. An empty or closed stdin gives the program an empty stdin, as before. exec reads its
  stdin to the end before it builds, so a stdin that is never closed blocks exec itself (the
  10 s limit covers only the program). More than 64 MiB of stdin is refused: `exec: standard
  input is over 67108864 bytes`, exit 2. Claude Code measured on 2026-12-13 (manager, `claude
  -p` with `--allowedTools 'Bash(bash run.sh:*)'`): `bash run.sh < in.txt` and `bash run.sh a
  b < in.txt` both ran without a permission denial, so the rule below needs no change.
- A suite step's claude may run it: `Bash(bash run.sh:*)` replaces `Bash(bash test.sh)` in
  `--allowedTools` for every arm (text arms `Read,Edit,Write,Bash(bash run.sh:*)`; mcp and
  skel arms keep their azri tools). Tasks and chains keep their argv byte for byte. opencode
  permissions are unchanged and allow only `bash test.sh`.
- Step k's first message is `checkpoint_k.md` verbatim, then a fixed part that names the
  program, its run command, its flat directory, the rule that earlier parts must keep
  working, and the shell rule of the session (HARN-1), the same for every arm: ``Run the
  program only with `bash run.sh <args>` as a whole command on its own: it builds the program
  first and prints the build errors when the build fails. A command that joins commands
  (`;`, `&&`, `|`), changes directory, uses a variable or `$?`, or starts another program
  (the compiler, an interpreter, sed) is denied, and a denial never takes `bash run.sh` away:
  build and run the program with it after each change and before you finish. Create input
  files with a file tool, not the shell.`` When the suite has `"stdin": true` the fixed part
  ends with one more sentence after it: ``The program reads standard input: feed it with
  `bash run.sh <args> < <file>`.`` AZRI arms get their reference first and every arm its
  tool line, as in a chain step.
- After each round the program files of the workspace are judged by `judge_suite` on the
  tests of checkpoints 1..k. A round is green when every test passed (strict). A step has up
  to 4 rounds.
- The repair message lists at most 3 failing tests (name, `core` or markers, reason, and the
  failure text cut to 1,500 bytes), then the count of the rest, or the build output. Its last
  part is two lines, in both forms: ``Build and run it with `bash run.sh <args>` (a command on
  its own; an earlier denied command never blocks it) before you finish.`` and ``Fix the
  program. The tests of every part so far are run again after this round.``
- Why HARN-1 (manager, 2026-12-14, transcripts of `scb-circuit-1`, `scb-circuit-2` (Sonnet
  5.5), `scb-circuit-haiku-1` (Haiku 5.5) and `scb-etl-1`): the old fixed part said only "Run
  your program with `bash run.sh <args>` (it builds the program first)", so models tried
  `azri check`, `python -`, `sed -i`, `cat >>` or compound commands. Claude Code denies them
  with "... this action, and anything else that requires approval, will be denied the same
  way for the rest of this session", and the model concluded that it could not build at all,
  although a later plain `bash run.sh ...` is allowed. Every round in which an AZRI text arm
  handed in a program that does not build had no build in it: `scb-circuit-2` azri-text step
  4, `scb-circuit-haiku-1` azri-text step 5 and step 6 rounds 1 and 2, `scb-etl-1` azri-text
  step 1 rounds 1 and 3 (that step ended 39/41 after 4 rounds). `azri-mcp`, whose check, run
  and test tools are not shell commands, handed in no unbuildable program in these runs.
  Since HARN-1 the fixed part and the repair message differ from those runs' for every suite,
  so suite runs before and after it are not byte-comparable in these parts.
- Nothing is reset: every step continues from the program the step before it left, which is
  saved next to its transcript. Resume restarts a unit from the saved program of its last
  recorded step. A start suite begins at its start step from its start program instead of
  at step 1 (see "Start suites").
- A suite step's round limit is 3600 s, and claude runs with `--max-turns 200`, for every
  arm. Tasks and chains keep 900 s and 40.
- Each step's record has the chain fields: `chain` is the suite id, `carried_failed` lists
  the failing tests of checkpoints before k in the last round, and `category` is `suite`.
  Each round has `suite_counts`: passed/total, core, carried, skipped. With `--sanitize`, the
  records get the SAN-1 fields.
- `report` adds `## Suites`: per step, green, the green round, first pass, the last round's
  strict and core pass, and carried_failed. Per model, arm and suite it adds the totals:
  steps green, repairs, carried_failed, sanitizer_failed, and the strict and core pass of
  the final step.

### The C arm

The arm `c` (card HARN-3) has the model write C11, so that the memory-safety bugs
(AddressSanitizer, UBSan) of model-written C can be measured on the multi-step suites, such
as `azri-objgraph`, next to the cpp and AZRI arms.

- Language `c`: the entry is `main.c`, and the program files are the `.c` and `.h` files
  directly in the directory. The build is `<cxx> <c_flags> [sanitizer flags] <every .c file
  in name order> -o main.exe` with cwd the program directory, and a run is
  `<dir>/main.exe <args>`, exactly as for cpp.
- `c_flags` default to `-x c -std=c11 -O1`, plus `-static` on Windows. `<cxx>` is the C++
  driver of cpp (`--cxx`, by default CMAKE_CXX_COMPILER), so there is no new toolchain path:
  `-x c` makes clang++ and g++ compile the files as C. The flags are fixed as stated. On
  glibc, `-std=c11` declares `strdup` only with `_POSIX_C_SOURCE`, while mingw (the bench host
  is Windows) always declares it.
- `--sanitize` applies to c exactly as to cpp: the build adds the sanitizer flags, a case run
  with a sanitizer SUMMARY line on stderr fails with `sanitizer: ...`, and `judge` (also with
  `--probe`) counts `sanitizer` and sets the sanitizer log variables (section "Sanitizers").
- Arm `c` has language c. It is not an AZRI arm, and it gets the text tools and allowed
  rules of cpp (`Read,Edit,Write,Bash(bash run.sh:*)` in a suite step). `--arms c` accepts
  it, but it is not one of the default arms of `run`, which stay python, cpp, azri-text and
  azri-mcp. The report treats it like cpp, and a c build failure is the `static_check` stage.
- c runs suites only: `run --suites <id> --arms c`, `judge --lang c`, `exec --lang c` and
  `test --lang c`. Tasks, chains, projects and `validate` keep their languages azri, python
  and cpp, since no task has a C program. `run --arms c` without `--suites` exits 2 with
  `arm 'c' runs suites only: give --suites <id,...> (tasks and chains have no c programs)`.
- The first message of a task names the language `C11` and the file kind `.c and .h file`
  (cpp: `C++23`, `.cpp and .hpp file`). The fixed part of a suite step says the program is
  `main.c`, run as `./main.exe, built from every .c file here as C11 with the benchmark's C
  flags`.
- A start suite needs `<problem>/<dir>/c/` for arm c. Without it `run` exits 2 before any
  run with `<id>: cannot read the start program directory <path>/c`, and the other arms are
  unaffected.
- Saved step programs of arm c hold `main.c` and its `.c` and `.h` files. `probe_run.py`
  probes them with `--lang c` and passes `--sanitize` to c as to cpp, and it orders the arm
  after cpp.
- Leaks: LeakSanitizer does not exist on Windows, so the bench host cannot see a leak of a C
  program. A leak count needs a Linux run (the manager pilot of 2026-12-14 used the docker
  image `azri-ci-linux` for that).

### Tests

ctest `azri_tests_suites` (`tests/ai_suites_test.cpp`) writes a fake fetched problem with 2
checkpoints and an SCB-shaped conftest, under a path with a space. On it, it checks:

- the reference, which is green;
- a python program with a carried failure;
- a cpp use-after-free under `--sanitize address` and without it;
- a collection error, which is a harness error;
- the load refusals (among them a `stdin` that is a number or a string) and the not-fetched
  message.

It also loads the three tracked suites with their problem, command, steps and `stdin` (none of
them local), and a suite.json with `"stdin"` absent, `true` and `false`.

For the local form it loads the tracked `azri-objgraph` (its directory, command, 6 steps,
`stdin` true, never `not fetched`) and judges its reference green on steps 1, 2 and 3. A fake
local suite under `.scratch` (a path with a space, checkpoint 1 only, 2 steps) loads with
`stdin` absent (false) and `true`, and is refused for a `stdin` of `1` and of `"yes"`, a
`source` next to `local`, a missing key, a `local` that is not a string, `../x`, `/x`,
`a/./b` or empty, and an absent directory. Its reference is judged green on step 1 from its
directory without creating `--data`, and step 2 is refused as
`echo-local step 2: no tests/test_checkpoint_2.py`.

ctest `azri_tests_probe` (`tests/ai_probe_test.cpp`) checks the probe (section "Probe"): the
class of a case (a sanitizer report wins over any message; a failure without a class word
has none), the counts and the summary line, the pytest argv with `--probe-seeds`, probe node
ids read as cases of the step, the `--probe` usage errors, and both refusals on a fake local
suite (`no probe/`, then `no solutions/checkpoint_2/echoer.py` for the reference and for a
program). With pytest it also judges that suite's fake probe (one case per class word, and
a case without one as a harness error), the `azri-objgraph` reference on steps 1-3 with 5
seeds (all ok), a python program with one case of each class but sanitizer, and a C++
use-after-free under `--sanitize address` (sanitizer), and it runs `probe/selftest.py`.

ctest `azri_tests_suite_run` (`tests/ai_suite_run_test.cpp`) drives `run --suites` with the
fake claude over the same kind of problem. It checks four cases:

- a carried failure that is repaired in round 2;
- a step that never turns green, after which the next step continues from the model's own
  program with `after_reset`;
- a resume from the saved program;
- the `## Suites` section of the report.

In the first case it also checks that the kept workspace the fake claude ran in is its own
repository (see "The model's session"). Its `.git/HEAD` holds `ref: refs/heads/main`, and
`git -C <workspace> rev-parse --show-toplevel` names the workspace itself. The git is found at
configure time (`AZRI_TEST_GIT`); without one, that git check is skipped with a message. Neither
saved step program holds a `.git`, and neither does a judge copy of the session program, and
`program_lines` is 7, the lines of `main.py` alone.

It also checks the messages (with and without the stdin sentence), the refusals, and
`run.sh`: `exec` and
`bash run.sh` run a fixture python program with exact args, stdout, stderr and exit code, and
report a failed build. A second fixture program prints its stdin as hex: through `exec` and
through `bash run.sh`, a piped stdin with CR LF and a Ctrl-Z (0x1A) byte followed by more bytes
arrives unchanged, and `exec` with an empty stdin gives the program an empty one. The bash is
found at configure time (`AZRI_TEST_BASH`: Git for Windows' bash on Windows). The limits and
the `run.sh` rule of the argv (a chain step's argv unchanged) are checked in azri_tests
(`tests/ai_claude_argv_test.cpp`).

`tests/ai_suite_start_test.cpp` is compiled into the same executable and checks start suites
(section "Start suites") on a fake local 3-checkpoint problem under `.scratch` (a path with a
space) with a fake start program `starts/python/main.py`, the checkpoint-1 program:

- `start` is loaded, and each malformed `start` is refused with its field and value, including
  `start` in a fetched suite.json; the tracked `azri-objgraph-bf` loads, or, while
  `starts/` is not written, is refused by name;
- `judge` refuses step 1 of a start suite by name with `--reference`, with `--probe` and with
  a program, and step 2 gets past it (to the fake's own `no probe/`);
- `run` refuses a missing `starts/cpp/` and one without `main.cpp` with exit 2, before any run;
- with pytest, `run --suites` runs steps 2 and 3 only, and step 2's round 1 judges the start
  program; a resume after step 2 starts from step 2's saved program; the first message of
  step 2 is byte-identical to step 2 of the same suite without `start`; `judge` works on steps
  2 and 3; and the report counts the 2 steps that ran.

When `<python> -c "import pytest"` fails, each of the two prints why and exits 77, which
ctest reports as skipped.

`tests/ai_c_arm_test.cpp` (azri_tests) checks the C arm (section "The C arm") without a model:

- `parse_lang("c")`, `lang_name`, `source_name` (`main.c`), the program files `.c` and `.h`,
  the default `c_flags` (and that `cxx_flags` are unchanged);
- `build_argv` of c with and without `--sanitize address,undefined` on a directory with
  `a.h`, `b.c`, `main.c` and `x.cpp` (only `b.c main.c` are compiled), and `run_argv`;
- `arm_name`, `arm_lang`, `parse_run_arm("c")`, c in `known_arms` and not in `all_arms`,
  and cpp's claude argv for a task and a suite step;
- the refusal of `run --arms c` without `--suites` (`suite_only_arm_error`), and that no
  project has c;
- the first message of a greenfield and a brownfield task and of a suite step (C11, `main.c`,
  `.c and .h file`), the report stage of a c build failure (`static_check`, as for cpp), and
  the judge's entry argv and `judge_sanitized` for c.

Its `sanitize c*` cases run in ctest azri_tests_sanitize and build real programs with the
default toolchain through `test`, as the cpp cases of `tests/ai_sanitize_test.cpp` do. A
program of `main.c`, `sum.c` and `sum.h` that only a C compiler accepts (malloc's `void*`
converted implicitly, a variable named `class`, designated initializers out of order) passes,
and the same files as cpp do not build. A heap over-read passes without a sanitizer and fails
under `--sanitize address` with `sanitizer: AddressSanitizer: heap-buffer-overflow ...`.
`tests/ai_suite_start_test.cpp` checks that `run --suites <start suite> --arms c` without
`starts/c/` exits 2 naming that directory, and that `run --arms c` with tasks or `--chains`
exits 2 with the refusal.
