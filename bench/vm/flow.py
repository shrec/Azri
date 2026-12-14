#!/usr/bin/env python3
"""Count the VM instructions `azri run` executes on the bench/vm programs.

    python bench/vm/flow.py --azri <azri binary> [--only a,b] [--json <out>]
    python bench/vm/flow.py --azri <azri binary> --source <file.azr> [args...] [--json <out>]

The instruction-flow counter of the VM (VM-2) is switched on by the environment
variable AZRI_VM_FLOW, not by a flag: when it names a file, `azri run` counts every
instruction it executes and, after the program ends (normal exit, `exit(code: c)` or
a panic), writes that file as one JSON object

    {"steps": n, "ops": {name: count}, "builtins": {name: count},
     "pairs": [[a, b, count], ...], "triples": [[a, b, c, count], ...],
     "calls": {function: count}, "max_depth": n}

`steps` is what RunHooks::step_limit counts; `ops` sums to it, and `builtins` splits
the `call_builtin` count. Pairs and triples are adjacent opcodes executed in one
frame (a call or ret starts a new sequence), the 64 most frequent, by count
descending and ties by name; `calls` counts frames entered per function (the entry
function once). The program's output and exit code are unchanged; nothing is written
when a diagnostic stopped the program from running, and a file that cannot be
written costs one line on stderr.

For every program <name>.azr of bench/vm (the N of each is SIZES in run.py), or the
one given with --source (the rest of the arguments are its program arguments), this
runs `azri run` with AZRI_VM_FLOW set and prints the steps, the steps per N (when
the first program argument is an integer), and the top 10 opcodes, pairs and triples
with their share of the steps. --json writes all of it, the raw counter files
included, once every program passed. The counter files live in a directory of the
source tree's .scratch (--scratch) that is removed afterwards. Standard library only;
commands are argument lists.
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

from run import HERE, SIZES, TIMEOUT_SECONDS

ENV_VARIABLE = "AZRI_VM_FLOW"
TOP = 10
DEFAULT_SCRATCH = HERE.parent.parent / ".scratch" / "vm-flow"


class FlowError(Exception):
    """A measurement failed; the message names the program and the cause."""


def run_with_flow(azri, source, program_args, flow_file, what, strict):
    """Run `azri run` with AZRI_VM_FLOW; return (counter dict, exit code)."""
    flow_file.unlink(missing_ok=True)
    env = dict(os.environ)
    env[ENV_VARIABLE] = str(flow_file)
    argv = [azri, "run", str(source), *program_args]
    try:
        done = subprocess.run(
            argv,
            capture_output=True,
            encoding="utf-8",
            env=env,
            timeout=TIMEOUT_SECONDS,
        )
    except (OSError, subprocess.TimeoutExpired) as error:
        raise FlowError(f"{what}: cannot run {argv[0]}: {error}") from error
    if strict and done.returncode != 0:
        raise FlowError(f"{what}: exit code {done.returncode}\n{done.stderr.strip()}")
    if not flow_file.is_file():
        raise FlowError(
            f"{what}: {ENV_VARIABLE} file was not written "
            f"(exit code {done.returncode})\n{done.stderr.strip()}"
        )
    try:
        flow = json.loads(flow_file.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise FlowError(f"{what}: unreadable {ENV_VARIABLE} file: {error}") from error
    return flow, done.returncode


def share(count, steps):
    """Percent of the steps, 0 for a run without any."""
    return 100.0 * count / steps if steps else 0.0


def analyse(name, size, flow, exit_code):
    """The table of one program: steps, steps per N, top opcodes, pairs, triples."""
    steps = flow["steps"]
    ops = sorted(flow["ops"].items(), key=lambda item: (-item[1], item[0]))
    pairs = [(" -> ".join(row[:-1]), row[-1]) for row in flow["pairs"]]
    triples = [(" -> ".join(row[:-1]), row[-1]) for row in flow["triples"]]

    def top(rows):
        return [
            {"name": label, "count": count, "share": share(count, steps)}
            for label, count in rows[:TOP]
        ]

    return {
        "name": name,
        "n": size,
        "exit_code": exit_code,
        "steps": steps,
        "steps_per_n": steps / size if size else None,
        "top_ops": top(ops),
        "top_pairs": top(pairs),
        "top_triples": top(triples),
        "flow": flow,
    }


def format_report(report):
    """Render one program's table as text."""
    per_n = report["steps_per_n"]
    head = f"== {report['name']}"
    if report["n"] is not None:
        head += f"  N={report['n']}"
    head += f"  steps={report['steps']}"
    if per_n is not None:
        head += f"  steps/N={per_n:.2f}"
    lines = [head]
    for title, key in (
        ("opcodes", "top_ops"),
        ("pairs", "top_pairs"),
        ("triples", "top_triples"),
    ):
        lines.append(f"  top {title}:")
        for row in report[key]:
            lines.append(f"    {row['share']:6.2f}%  {row['count']:>12}  {row['name']}")
    return "\n".join(lines)


def size_of(program_args):
    """N of a --source program: its first argument when that is an integer."""
    if program_args:
        try:
            return int(program_args[0])
        except ValueError:
            return None
    return None


def measure_bench(azri, name, scratch):
    source = HERE / f"{name}.azr"
    size = SIZES[name]
    flow, code = run_with_flow(
        azri, source, [str(size)], scratch / f"{name}.json", name, True
    )
    return analyse(name, size, flow, code)


def measure_source(azri, source, program_args, scratch):
    flow, code = run_with_flow(
        azri, source, program_args, scratch / "source.json", Path(source).name, False
    )
    return analyse(Path(source).name, size_of(program_args), flow, code)


def parse_args(argv):
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--azri", required=True, help="path of the azri binary")
    parser.add_argument("--only", default="", help="comma-separated program names")
    parser.add_argument(
        "--source",
        nargs="+",
        metavar=("FILE.azr", "ARG"),
        help="measure this program (with its program arguments) instead of bench/vm",
    )
    parser.add_argument("--json", default="", help="write all of it here as JSON")
    parser.add_argument(
        "--scratch",
        default=str(DEFAULT_SCRATCH),
        help="directory for the counter files, removed afterwards",
    )
    args = parser.parse_args(argv)
    names = [part for part in args.only.split(",") if part] or list(SIZES)
    unknown = [name for name in names if name not in SIZES]
    if unknown:
        parser.error(f"unknown program(s) {unknown}; known: {list(SIZES)}")
    if args.source and args.only:
        parser.error("--source and --only cannot be combined")
    args.names = [name for name in SIZES if name in names]
    return args


def measure_all(args, scratch):
    """Measure every requested program; return (reports, failure messages)."""
    reports = []
    failures = []
    if args.source:
        jobs = [lambda: measure_source(args.azri, args.source[0], args.source[1:], scratch)]
    else:
        jobs = [lambda name=name: measure_bench(args.azri, name, scratch) for name in args.names]
    for job in jobs:
        try:
            reports.append(job())
        except FlowError as error:
            failures.append(str(error))
    return reports, failures


def main(argv=None):
    args = parse_args(argv)
    scratch = Path(args.scratch)
    scratch.mkdir(parents=True, exist_ok=True)
    try:
        reports, failures = measure_all(args, scratch)
    finally:
        shutil.rmtree(scratch, ignore_errors=True)
        if scratch == DEFAULT_SCRATCH:
            try:
                scratch.parent.rmdir()  # only when empty: .scratch may hold other work
            except OSError:
                pass
    for report in reports:
        print(format_report(report))
    for message in failures:
        print(f"FAIL {message}", file=sys.stderr)
    if failures:
        return 1
    if args.json:
        Path(args.json).write_text(
            json.dumps({"azri": args.azri, "programs": reports}, indent=2) + "\n",
            encoding="utf-8",
        )
    return 0


if __name__ == "__main__":
    sys.exit(main())
