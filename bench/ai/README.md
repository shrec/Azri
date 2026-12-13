# bench/ai: the AI benchmark harness

`azri_ai_bench` (built from this directory) validates the task corpus, tests a program on
its cases, runs the model arms and reports on them. The plan is
`Docs/plans/2026-12-07-azri-p3.md` and the method is `Docs/measurements/2026-12-07-p3.md`.
This file documents the external suites.

## Suites

A suite is a pinned problem of an external multi-step benchmark whose published tests are
pytest files. The first one is SlopCodeBench (github.com/gabeorlanski/scb-problems,
Apache-2.0). Those tests call the program through `--entrypoint "<cmd>"` and check JSON
fields, so they are not exact stdout cases. `judge` runs the published pytest files
unchanged instead of converting them. Step k is judged on `tests/test_checkpoint_1.py` ..
`test_checkpoint_k.py`: its own tests plus every earlier step's tests as regression. That is
the published method, so the numbers can be compared with the published ones.

### suite.json

`bench/ai/suites/<id>/suite.json` holds exactly these keys, and may hold `stdin`:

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

### The data directory

The data of a suite is `<data>/<commit>/<problem>/`. The default `<data>` is `out/suites` of
the source tree, which git ignores. A suite counts as fetched when all of these exist:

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
use. It uses only the Python standard library and git, and it works in `<data>/<commit>`:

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
azri_ai_bench judge --suite <dir> --step <k> (--lang azri|python|cpp --program <dir> | --reference)
                    [--data out/suites] [--scratch .scratch/ai-bench-judge] [--sanitize <list>]
                    [--azri <path>] [--cxx <path>] [--python <path>]
```

It judges in `<scratch>/<id>-step-<k>-<lang|reference>` and removes that directory
afterwards. Nothing is written into the data directory.

1. The program directory is copied recursively into `<eval>/program`, without `__pycache__`
   and symbolic links. `--reference` copies `solutions/checkpoint_k` of the data instead.
   The existing `build()` builds it there. A failed build means no pytest run, and exit 1.
2. The entry argv uses absolute paths with `/`:
   - python: `<python> <eval>/program/main.py` (the reference: `<command>.py`)
   - cpp: `<eval>/program/main.exe`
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
  `functionality` or `error`.
- **carried**: the tests of earlier steps (j < k), the regression part of step k.
  `carried_failed` lists the carried tests that failed.
- **skipped**: pytest skipped them. They count as passed, with reason `skipped`.
- **sanitizer**: tests failed by a sanitizer report. The reason is `sanitizer: <SUMMARY line>`
  and `CaseResult::sanitizer` holds the report, cut to 2000 bytes. The plugin cuts first, so
  a long report can lose its SUMMARY line, which comes after the stack traces. Then the
  reason is the rest of the report's first `ERROR: ` line. A failed test's reason is
  `failed: <first longrepr line starting with "E ", without the E, trimmed>`.

### Sanitizers

With `--sanitize <list>` on a cpp program, the build adds the flags of `sanitize.hpp`. The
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
  working, and `bash run.sh <args>`. When the suite has `"stdin": true` the fixed part ends
  with one more sentence: ``The program reads standard input: feed it with `bash run.sh <args>
  < <file>`.`` Without it the message is byte for byte what it was. AZRI arms get their
  reference first and every arm its tool line, as in a chain step.
- After each round the program files of the workspace are judged by `judge_suite` on the
  tests of checkpoints 1..k. A round is green when every test passed (strict). A step has up
  to 4 rounds.
- The repair message lists at most 3 failing tests (name, `core` or markers, reason, and the
  failure text cut to 1,500 bytes), then the count of the rest, or the build output.
- Nothing is reset: every step continues from the program the step before it left, which is
  saved next to its transcript. Resume restarts a unit from the saved program of its last
  recorded step.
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

### Tests

ctest `azri_tests_suites` (`tests/ai_suites_test.cpp`) writes a fake fetched problem with 2
checkpoints and an SCB-shaped conftest, under a path with a space. On it, it checks:

- the reference, which is green;
- a python program with a carried failure;
- a cpp use-after-free under `--sanitize address` and without it;
- a collection error, which is a harness error;
- the load refusals (among them a `stdin` that is a number or a string) and the not-fetched
  message.

It also loads the three tracked suites with their problem, command, steps and `stdin`, and a
suite.json with `"stdin"` absent, `true` and `false`.

ctest `azri_tests_suite_run` (`tests/ai_suite_run_test.cpp`) drives `run --suites` with the
fake claude over the same kind of problem. It checks four cases:

- a carried failure that is repaired in round 2;
- a step that never turns green, after which the next step continues from the model's own
  program with `after_reset`;
- a resume from the saved program;
- the `## Suites` section of the report.

It also checks the limits and the `run.sh` rule of the argv (a chain step's argv unchanged),
the messages (with and without the stdin sentence), the refusals, and `run.sh`: `exec` and
`bash run.sh` run a fixture python program with exact args, stdout, stderr and exit code, and
report a failed build. A second fixture program prints its stdin as hex: through `exec` and
through `bash run.sh`, a piped stdin with CR LF and a Ctrl-Z (0x1A) byte followed by more bytes
arrives unchanged, and `exec` with an empty stdin gives the program an empty one. The bash is
found at configure time (`AZRI_TEST_BASH`: Git for Windows' bash on Windows).

When `<python> -c "import pytest"` fails, each of the two prints why and exits 77, which
ctest reports as skipped.
