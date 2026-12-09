# R1-3: `named-all` becomes the call rule

Status: plan, 2026-12-09. It carries out the decision recorded in `Docs/specs/2026-12-09-azri-regularity.md` §7 (regular-1). The rule is `named-all` as spec §3 defines it: every call of a user function, built-in function, built-in method or string method names its arguments in declaration order. Variant constructors and patterns are unchanged. Nothing here changes the rule.

## 1. Scope

Measured at e1f733b by `azri check` on every tracked `.azr` file with `AZRI_CALL_RULE=named-all`:

| where | `.azr` files | files with AZ-E0107 | AZ-E0107 |
|---|---|---|---|
| bench/ai/projects | 3 | 3 | 292 |
| bench/ai/tasks (greenfield references) | 14 | 14 | 425 |
| tests/ai_fixtures | 11 | 11 | 90 |
| tests/conformance | 106 | 24 | 44 |
| examples | 1 | 1 | 43 |
| templates | 3 | 3 | 6 |

AZRI text outside `.azr` files:

- 62 `*.azr.edits` files: brownfield task references, chain steps and fixtures, as FIND/REPLACE blocks against a program state;
- AZRI programs inside the C++ tests (`tests/*.cpp`);
- the `azri` code fences of `Docs/AZRI_MANIFESTO.md` and `Docs/reference/*.md`, which the fence tests check.

About 900 calls change. Workers have no shell, so they cannot run a converter. The plan therefore has four parts:

- a transitional rule, so that the conversion lands piece by piece with every gate green;
- a converter, whose output is only the checker's own AZ-E0107 fixes, with no hand edits;
- one manager run of the converter;
- a final card that removes the old rule.

## 2. Cards

1. **R1-3a, the transitional rule.**
   - Under the default rule (`named-user`), a call of a built-in function, built-in method or string method may be all positional or all named. The names and their order are those of `named-all`.
   - A mix of the two forms is AZ-E0107 ("takes all positional or all named arguments"), as under `optional-names`. Wrong or misordered names are AZ-E0108, with its fix.
   - User functions and `create` still require names. `named-all` and `optional-names` are unchanged.
   - In `Checker::arg_form` (`src/azri/typecheck_args.cpp`), `named_user` returns `either` instead of `positional` for a call kind the reference does not name.
   - `tests/conformance/e0107_named_builtin.azr` becomes a mixed built-in call.

2. **R1-3b, the converter**: `azri_ai_bench convert-calls`. It uses `convert_to_named_calls` (`bench/ai/call_rule.hpp`).
   - `convert-calls <file.azr>...` converts each file in place.
     - A conformance file whose `// expect:` line names AZ-E0107 or AZ-E0108 is skipped and listed, because the call form is its subject.
   - `convert-calls --corpus <root>` converts the corpus under `<root>`:
     - every project `main.azr` and every greenfield `ref/main.azr`;
     - every brownfield task and chain step `ref/main.azr.edits`. Each edits file is rewritten so that applying it to the converted state before it gives exactly the converted reference state. The original reference state is the original edits applied to the original state before it, as `validate` computes it.
     - All or nothing: any failure writes no file and names the file that failed.

3. **Manager run**, after R1-3a and R1-3b land.
   - Build the release preset.
   - Run `convert-calls --corpus bench/ai`.
   - Run `convert-calls` on `examples/*.azr`, `templates/*.azr`, `tests/conformance/*.azr` and the `.azr` files of `tests/ai_fixtures`.
   - Run the quality gate and commit as one mechanical commit.
   - A file the converter cannot convert goes to R1-3d, not to a hand edit.

4. **R1-3c, AZRI text that is not a file** (after R1-3a; parallel with 2 and 3).
   - Convert the programs inside `tests/*.cpp` and the `azri` fences of the manifesto and `Docs/reference/azri-mvp.md`, `azri-mcp.md` and `azri-toolchain.md` to named built-in calls. The parameter names come from `Docs/reference/azri-compact-named-all.md`.
   - Tests whose subject is the call rule (`tests/call_rule_test.cpp`, the AZ-E0107/AZ-E0108 cases) are left to R1-3d.
   - `azri-mvp.md` stays within its 44,800-byte budget (`tests/reference_budget_test.cpp`). It was 44,504 bytes at e1f733b, so prose may be condensed, but no rule may be removed.

5. **R1-3d, the strict rule and the cleanup** (after 3 and 4).
   - `named-all` becomes the only rule. These go:
     - `CallRule`, its option and `parse_call_rule`;
     - the read of `AZRI_CALL_RULE` and its usage error;
     - `bench/ai/call_rule.{hpp,cpp}` (with `convert-calls`);
     - the arms `azri-named-all` and `azri-optional-names`, with their report pairs and fake-claude tests.
   - `Docs/reference/azri-compact.md` takes the text of `azri-compact-named-all.md`, the text regular-1 measured. Both variant references are deleted.
   - The compact budget in `tests/reference_budget_test.cpp` rises from 15,000 to 15,600 bytes, because the adopted text is 15,538 bytes.
   - `azri-mvp.md` and the AZ-E0107 entry state the one rule. The toolchain paragraph on the variable goes.
   - The AZ-E0107 and AZ-E0108 tests and conformance files are rewritten for the one rule.

Every card declares `git diff --check` as its validation. The repository quality checks are the build and test gate.
