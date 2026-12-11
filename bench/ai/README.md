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

`bench/ai/suites/<id>/suite.json` holds exactly these keys:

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

Any other shape is refused as `<path>: <reason>` (`bench/ai/suites.cpp`, `load_suite`).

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

It uses only the Python standard library and git, and it works in `<data>/<commit>`:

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

### Tests

ctest `azri_tests_suites` (`tests/ai_suites_test.cpp`) writes a fake fetched problem with 2
checkpoints and an SCB-shaped conftest, under a path with a space. On it, it checks:

- the reference, which is green;
- a python program with a carried failure;
- a cpp use-after-free under `--sanitize address` and without it;
- a collection error, which is a harness error;
- the load refusals and the not-fetched message.

When `<python> -c "import pytest"` fails, it prints why and exits 77, which ctest reports as
skipped.
