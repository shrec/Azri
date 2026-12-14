"""probe_run: `judge --probe` over every saved step program of a run (bench/ai/README.md, "Probe").

usage: python bench/ai/probe_run.py --label <l> --suite <id> --seeds <n>
           [--sanitize address|undefined|address,undefined] [--bench <azri_ai_bench>]
           [--azri <azri>]

For every saved step program out/ai-bench/<l>/transcripts/<model>_<arm>_<id>-<k>/ (the
program files `run --suites` saved after step k) it runs

  <bench> judge --suite bench/ai/suites/<id> --step <k> --lang <lang> --program <dir>
          --probe <n> [--sanitize <list>, cpp and c only] [--azri <azri>]

one after another, where the arm gives the language (python, cpp, c, azri-*: azri). It then
prints one markdown table per model: one row per arm and step with the counts of the probe's
summary line, and a total row per arm. A step whose program has no main.<ext>, failed to
build or was refused shows that in the last column and adds nothing to the totals.

--bench defaults to out/gnu/bench/ai/azri_ai_bench(.exe) of the source tree when that file
exists; otherwise give it. Exit 0 when every step was probed (whatever its counts), 1 when a
step was refused or hit a harness error, 2 for a usage error. Standard library only; it
writes nothing itself (the judge cleans its own scratch directory).
"""

import argparse
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ARM_ORDER = ("python", "cpp", "c", "azri-text", "azri-mcp", "azri-skel", "azri-compact")
COUNTS = ("cases", "ok", "mismatch", "crash", "sanitizer", "panic", "exception", "timeout")
SUMMARY = re.compile(r".* probe: " + ", ".join(rf"{name} (\d+)" for name in COUNTS))
EXTENSIONS = {"python": "py", "cpp": "cpp", "c": "c", "azri": "azr"}
# The languages built by the C++ driver into main.exe: --sanitize reaches only their builds.
SANITIZED_LANGS = ("cpp", "c")
# The wall limit of one judge process: the judge's own 3600 s for pytest plus the build.
JUDGE_LIMIT = 4000


def arm_lang(arm):
    if arm in ("python", "cpp", "c"):
        return arm
    return "azri" if arm.startswith("azri-") else None


def saved_steps(transcripts, suite):
    """(model, arm, step, dir) of every saved step directory of `suite`, sorted by name."""
    pattern = re.compile(rf"(?P<unit>.+)_{re.escape(suite)}-(?P<step>[1-9][0-9]*)")
    steps = []
    for entry in sorted(transcripts.iterdir(), key=lambda path: path.name):
        match = pattern.fullmatch(entry.name)
        if match is None or not entry.is_dir():
            continue
        model, separator, arm = match.group("unit").rpartition("_")
        if separator:
            steps.append((model, arm, int(match.group("step")), entry))
    return steps


def default_bench():
    folder = ROOT / "out" / "gnu" / "bench" / "ai"
    for name in ("azri_ai_bench.exe", "azri_ai_bench"):
        if (folder / name).is_file():
            return folder / name
    return None


def probe_step(args, bench, suite_dir, arm, step, program):
    """(counts or None, note): the summary counts of one judge --probe, or why there are none."""
    lang = arm_lang(arm)
    if lang is None:
        return None, f"unknown arm {arm}"
    if not (program / f"main.{EXTENSIONS[lang]}").is_file():
        return None, f"no main.{EXTENSIONS[lang]}"
    argv = [str(bench), "judge", "--suite", str(suite_dir), "--step", str(step), "--lang", lang,
            "--program", str(program), "--probe", str(args.seeds)]
    if args.sanitize and lang in SANITIZED_LANGS:
        argv += ["--sanitize", args.sanitize]
    if args.azri:
        argv += ["--azri", args.azri]
    try:
        result = subprocess.run(argv, capture_output=True, text=True, encoding="utf-8",
                                errors="replace", timeout=JUDGE_LIMIT, check=False)
    except subprocess.TimeoutExpired:
        return None, f"error: judge did not end within {JUDGE_LIMIT} s"
    lines = result.stdout.splitlines()
    match = SUMMARY.fullmatch(lines[-1]) if lines else None
    if result.returncode in (0, 1) and match is not None:
        return [int(value) for value in match.groups()], ""
    if result.returncode == 1 and lines and lines[-1].endswith(": build failed"):
        return None, "build failed"
    reason = (result.stderr.strip().splitlines() or [f"judge exited {result.returncode}"])[0]
    return None, "error: " + reason.replace("|", "/")


def arm_key(arm):
    return (ARM_ORDER.index(arm) if arm in ARM_ORDER else len(ARM_ORDER), arm)


def print_tables(rows):
    """One markdown table per model; `rows` holds (model, arm, step, counts, note)."""
    header = "| arm | step | " + " | ".join(COUNTS) + " | note |"
    rule = "|" + "---|" * (len(COUNTS) + 3)
    for model in sorted({row[0] for row in rows}):
        print(f"## {model}\n\n{header}\n{rule}")
        arms = sorted({row[1] for row in rows if row[0] == model}, key=arm_key)
        for arm in arms:
            total = [0] * len(COUNTS)
            for _, _, step, counts, note in sorted(
                    (row for row in rows if row[0] == model and row[1] == arm),
                    key=lambda row: row[2]):
                cells = counts if counts is not None else ["-"] * len(COUNTS)
                if counts is not None:
                    total = [a + b for a, b in zip(total, counts)]
                print(f"| {arm} | {step} | " + " | ".join(map(str, cells)) + f" | {note} |")
            print(f"| {arm} | total | " + " | ".join(map(str, total)) + " | |")
        print()


def main(argv):
    parser = argparse.ArgumentParser(prog="probe_run.py", description=__doc__.split("\n")[0])
    parser.add_argument("--label", required=True)
    parser.add_argument("--suite", required=True)
    parser.add_argument("--seeds", type=int, required=True)
    parser.add_argument("--sanitize", default="")
    parser.add_argument("--bench", default="")
    parser.add_argument("--azri", default="")
    args = parser.parse_args(argv)
    if args.seeds < 1:
        parser.error("--seeds needs a positive integer")
    transcripts = ROOT / "out" / "ai-bench" / args.label / "transcripts"
    suite_dir = ROOT / "bench" / "ai" / "suites" / args.suite
    bench = Path(args.bench) if args.bench else default_bench()
    for path, what in ((transcripts, "transcripts directory"), (suite_dir / "suite.json", "suite"),
                       (bench, "azri_ai_bench (give --bench <path>)")):
        if path is None or not path.exists():
            sys.stderr.write(f"probe_run: no {what}: {path or ROOT / 'out/gnu/bench/ai'}\n")
            return 2
    steps = saved_steps(transcripts, args.suite)
    if not steps:
        sys.stderr.write(f"probe_run: no saved step of {args.suite} in {transcripts}\n")
        return 2
    rows = []
    for model, arm, step, program in steps:
        sys.stderr.write(f"probe_run: {program.name}\n")
        counts, note = probe_step(args, bench, suite_dir, arm, step, program)
        rows.append((model, arm, step, counts, note))
    print_tables(rows)
    return 1 if any(note.startswith("error: ") for *_, note in rows) else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
