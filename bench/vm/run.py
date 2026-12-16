#!/usr/bin/env python3
"""Time the AZRI bytecode VM against CPython on the bench/vm micro-benchmarks.

    python bench/vm/run.py --azri <azri binary> [--python <python>] [--repeat 5]
                           [--only a,b] [--json <out>] [--luajit <luajit>]

Every program <name>.azr has a CPython twin <name>.py and a LuaJIT twin
<name>.lua that take the same N as their first argument and print the same
single checksum line. For each program the runner:
  1. checks it with `azri check`;
  2. runs the AZRI and CPython versions --repeat times and keeps the median
     wall time (process start-up included, and `azri run` checks the program
     again);
  3. fails with exit code 1 if the two stdout texts differ.
With --luajit <exe> every program also runs as two more arms, --repeat times
each, median kept: `<exe> <name>.lua N` (LuaJIT with its JIT compiler) and
`<exe> -joff <name>.lua N` (the LuaJIT interpreter alone, the fair VM-to-VM
comparison with the AZRI bytecode VM). Both must print the same line as azri
and python, else the program fails. The table then gains the columns
LuaJIT ms, LuaJIT -joff ms, AZRI/LuaJIT and AZRI/joff, and each JSON row the
keys luajit_ms, luajit_joff_ms, ratio_luajit and ratio_joff (the report also
records the luajit path). Without --luajit the output is unchanged.
The table is printed on stdout and, with --json, also written to a file (only
when every program passed). Standard library only; commands are argument lists.
"""
import argparse
import json
import statistics
import subprocess
import sys
import time
from pathlib import Path

# N per program (first program argument), chosen so the current VM takes about
# 2-4 s per program (release build, 2026-12-14). Tune here only.
SIZES = {
    "loop": 5_000_000,
    "calls": 30,
    "strings": 150_000,
    "vectors": 1_500,
    "fields": 1_200_000,
    "dict": 750_000,
    "variants": 900_000,
    "copies": 20_000,
}

HERE = Path(__file__).resolve().parent
TIMEOUT_SECONDS = 600
COLUMNS = ("name", "N", "AZRI ms", "Python ms", "AZRI/Python")
LUAJIT_COLUMNS = ("LuaJIT ms", "LuaJIT -joff ms", "AZRI/LuaJIT", "AZRI/joff")


class BenchError(Exception):
    """A benchmark step failed; the message names the program and the cause."""


def run_command(argv, what):
    """Run argv, return (stdout, seconds); raise BenchError on a bad exit."""
    started = time.perf_counter()
    try:
        done = subprocess.run(
            argv,
            capture_output=True,
            encoding="utf-8",
            timeout=TIMEOUT_SECONDS,
        )
    except (OSError, subprocess.TimeoutExpired) as error:
        raise BenchError(f"{what}: cannot run {argv[0]}: {error}") from error
    seconds = time.perf_counter() - started
    if done.returncode != 0:
        raise BenchError(
            f"{what}: exit code {done.returncode}\n{done.stderr.strip()}"
        )
    return done.stdout, seconds


def median_run(argv, repeat, what):
    """Run argv `repeat` times; return (stdout, median seconds)."""
    outputs = []
    times = []
    for _ in range(repeat):
        output, seconds = run_command(argv, what)
        outputs.append(output)
        times.append(seconds)
    if any(output != outputs[0] for output in outputs):
        raise BenchError(f"{what}: stdout changed between repeated runs")
    return outputs[0], statistics.median(times)


def luajit_arms(name, n, luajit, repeat, azri_out, azri_s):
    """Time <name>.lua with the JIT on and off; return the extra row fields.

    Both arms must print one line equal to the azri output (BenchError if not).
    """
    script = str(HERE / f"{name}.lua")
    arms = (
        ("luajit", [luajit, script, str(n)]),
        ("luajit -joff", [luajit, "-joff", script, str(n)]),
    )
    seconds = []
    for label, argv in arms:
        output, arm_s = median_run(argv, repeat, f"{name}: {label}")
        if len(output.splitlines()) != 1:
            raise BenchError(f"{name}: {label} must print one line, got {output!r}")
        if output != azri_out:
            raise BenchError(
                f"{name}: output differs at N={n}: "
                f"azri {azri_out.strip()!r}, {label} {output.strip()!r}"
            )
        seconds.append(arm_s)
    jit_s, joff_s = seconds
    return {
        "luajit_ms": jit_s * 1000.0,
        "luajit_joff_ms": joff_s * 1000.0,
        "ratio_luajit": azri_s / max(jit_s, 1e-6),
        "ratio_joff": azri_s / max(joff_s, 1e-6),
    }


def bench_program(name, azri, python, repeat, luajit=""):
    """Check and time one program in every language; return its table row."""
    n = SIZES[name]
    source = str(HERE / f"{name}.azr")
    twin = str(HERE / f"{name}.py")
    run_command([azri, "check", source], f"{name}: azri check")
    azri_out, azri_s = median_run(
        [azri, "run", source, str(n)], repeat, f"{name}: azri run"
    )
    py_out, py_s = median_run([python, twin, str(n)], repeat, f"{name}: python")
    for label, output in (("azri", azri_out), ("python", py_out)):
        if len(output.splitlines()) != 1:
            raise BenchError(f"{name}: {label} must print one line, got {output!r}")
    if azri_out != py_out:
        raise BenchError(
            f"{name}: output differs at N={n}: "
            f"azri {azri_out.strip()!r}, python {py_out.strip()!r}"
        )
    row = {
        "name": name,
        "n": n,
        "azri_ms": azri_s * 1000.0,
        "python_ms": py_s * 1000.0,
        "ratio": azri_s / max(py_s, 1e-6),
        "output": azri_out.strip(),
    }
    if luajit:
        row.update(luajit_arms(name, n, luajit, repeat, azri_out, azri_s))
    return row


def format_table(rows, luajit=False):
    """Render the rows as an aligned text table (LuaJIT columns if requested)."""
    columns = COLUMNS + (LUAJIT_COLUMNS if luajit else ())

    def cells(row):
        line = [
            row["name"],
            str(row["n"]),
            f"{row['azri_ms']:.1f}",
            f"{row['python_ms']:.1f}",
            f"{row['ratio']:.2f}",
        ]
        if luajit:
            line += [
                f"{row['luajit_ms']:.1f}",
                f"{row['luajit_joff_ms']:.1f}",
                f"{row['ratio_luajit']:.2f}",
                f"{row['ratio_joff']:.2f}",
            ]
        return tuple(line)

    body = [cells(row) for row in rows]
    count = len(columns)
    widths = [max(len(line[i]) for line in [columns, *body]) for i in range(count)]

    def render(line):
        parts = [line[0].ljust(widths[0])]
        parts += [line[i].rjust(widths[i]) for i in range(1, count)]
        return "  ".join(parts)

    return "\n".join([render(columns), *[render(line) for line in body]])


def parse_args(argv):
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--azri", required=True, help="path of the azri binary")
    parser.add_argument("--python", default=sys.executable, help="CPython to use")
    parser.add_argument("--repeat", type=int, default=5, help="runs per language")
    parser.add_argument("--only", default="", help="comma-separated program names")
    parser.add_argument("--json", default="", help="write the table here as JSON")
    parser.add_argument(
        "--luajit",
        default="",
        help="LuaJIT executable; adds the LuaJIT and LuaJIT -joff arms",
    )
    args = parser.parse_args(argv)
    if args.repeat < 1:
        parser.error("--repeat must be at least 1")
    names = [part for part in args.only.split(",") if part] or list(SIZES)
    unknown = [name for name in names if name not in SIZES]
    if unknown:
        parser.error(f"unknown program(s) {unknown}; known: {list(SIZES)}")
    args.names = [name for name in SIZES if name in names]
    return args


def main(argv=None):
    args = parse_args(argv)
    rows = []
    failures = []
    for name in args.names:
        try:
            rows.append(
                bench_program(name, args.azri, args.python, args.repeat, args.luajit)
            )
        except BenchError as error:
            failures.append(str(error))
    if rows:
        print(format_table(rows, bool(args.luajit)))
    for message in failures:
        print(f"FAIL {message}", file=sys.stderr)
    if failures:
        return 1
    if args.json:
        report = {"azri": args.azri, "python": args.python}
        if args.luajit:
            report["luajit"] = args.luajit
        report["repeat"] = args.repeat
        report["rows"] = rows
        Path(args.json).write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
