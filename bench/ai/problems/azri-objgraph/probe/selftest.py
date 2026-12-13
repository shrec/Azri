"""selftest: checks the generator and the references of the azri-objgraph probe.

`python selftest.py [--seeds <n>]` (default 10; bench/ai/README.md, section "Probe")
checks, for every checkpoint 1..6 and seeds 1..n:
- gen.script(seed, k) is the same on a second call, and the digest of all scripts is the
  same in two other processes with PYTHONHASHSEED 0 and 1;
- each script has at most gen.MAX_LINES lines, its first line is its seed comment, and
  every other line is a command of parts 1..k (a watcher's command one of gen.watchable(k)).
For every checkpoint whose reference solutions/checkpoint_k/objgraph.py exists it also
checks that the reference exits 0 on each script, never prints `malformed line`, and gives
the same stdout and exit code on a second run, and that the outputs of all seeds together
show the lifetime cases of parts 1..k (LIFETIME_MARKS). A checkpoint without a reference is
named as skipped.

It prints one line per finding, then `selftest: ok` (exit 0) or `selftest: <n> failed`
(exit 1). Standard library only; it writes nothing.
"""

import os
import subprocess
import sys
from pathlib import Path

import gen

HERE = Path(__file__).resolve().parent
SOLUTIONS = HERE.parent / "solutions"
RUN_LIMIT = 10  # seconds per reference run, the case limit of the suite
DIGEST_LIMIT = 300  # seconds for one `gen.py --digest` process
# Text that the outputs of seeds 1..n of checkpoint k show, for every part up to k.
LIFETIME_MARKS = {
    1: ("error StaleHandle", "error UnknownHandle"),
    2: (" cleared ", "error NullRef"),
    3: ("error Cycle", "pruned "),
    4: ("restored ", "error NoSnapshot"),
    5: ("watcher ", "error WatchLimit"),
    6: ("nodes ",),
}


def other_digest(hash_seed, seeds):
    """The digest that `gen.py --digest` prints in a new process, or why it printed none."""
    environment = dict(os.environ, PYTHONHASHSEED=str(hash_seed), PYTHONDONTWRITEBYTECODE="1")
    try:
        result = subprocess.run([sys.executable, str(HERE / "gen.py"), "--digest", str(seeds)],
                                capture_output=True, text=True, env=environment,
                                timeout=DIGEST_LIMIT, check=False)
    except subprocess.TimeoutExpired:
        return f"no digest within {DIGEST_LIMIT} s"
    if result.returncode != 0:
        return f"exit {result.returncode}: {result.stderr.strip()}"
    return result.stdout.strip()


def check_scripts(checkpoint, seeds, findings):
    allowed = gen.commands_of(checkpoint)
    watched = gen.watchable(checkpoint)
    for seed in range(1, seeds + 1):
        text = gen.script(seed, checkpoint)
        where = f"checkpoint {checkpoint} seed {seed}"
        if text != gen.script(seed, checkpoint):
            findings.append(f"{where}: a second call gives another script")
        lines = text.split("\n")[:-1]
        if len(lines) > gen.MAX_LINES:
            findings.append(f"{where}: {len(lines)} lines, more than {gen.MAX_LINES}")
        if not lines or lines[0] != f"# probe seed {seed} checkpoint {checkpoint}":
            findings.append(f"{where}: the first line is not the seed comment")
        for number, line in enumerate(lines[1:], 2):
            tokens = line.split()
            if not tokens or tokens[0] not in allowed:
                findings.append(f"{where} line {number}: not a command of parts "
                                f"1..{checkpoint}: {line!r}")
            elif tokens[0] == "watch" and (len(tokens) < 3 or tokens[2] not in watched):
                findings.append(f"{where} line {number}: not a watcher command: {line!r}")


def run_reference(path, script):
    """(exit code, stdout bytes); None when it did not end within RUN_LIMIT."""
    try:
        result = subprocess.run([sys.executable, str(path)], input=script.encode("ascii"),
                                capture_output=True, timeout=RUN_LIMIT, check=False)
    except subprocess.TimeoutExpired:
        return None
    return result.returncode, result.stdout


def check_reference(checkpoint, path, seeds, findings):
    outputs = []
    for seed in range(1, seeds + 1):
        script = gen.script(seed, checkpoint)
        where = f"checkpoint {checkpoint} seed {seed}"
        first = run_reference(path, script)
        if first is None:
            findings.append(f"{where}: the reference did not end within {RUN_LIMIT} s")
            continue
        if first[0] != 0 or first[1].startswith(b"malformed line"):
            findings.append(f"{where}: the reference exited {first[0]}: "
                            f"{first[1][:80].decode('ascii', 'replace')!r}")
        if run_reference(path, script) != first:
            findings.append(f"{where}: the reference disagrees with itself on a second run")
        outputs.append(first[1].decode("ascii", "replace"))
    joined = "\n".join(outputs)
    for part in range(1, checkpoint + 1):
        for mark in LIFETIME_MARKS[part]:
            if mark not in joined:
                findings.append(f"checkpoint {checkpoint}: no output of seeds 1..{seeds} "
                                f"holds {mark!r} (part {part})")


def main(argv):
    seeds = 10
    if len(argv) == 3 and argv[1] == "--seeds" and argv[2].isdigit() and int(argv[2]) > 0:
        seeds = int(argv[2])
    elif len(argv) != 1:
        sys.stderr.write("usage: python selftest.py [--seeds <n>]\n")
        return 2
    findings = []
    expected = gen.digest(seeds)
    if gen.digest(seeds) != expected:
        findings.append("the digest differs between two calls in one process")
    for hash_seed in (0, 1):
        other = other_digest(hash_seed, seeds)
        if other != expected:
            findings.append(f"the digest with PYTHONHASHSEED={hash_seed} is {other!r}, "
                            f"not {expected}")
    for checkpoint in range(1, len(gen.PART_COMMANDS) + 1):
        check_scripts(checkpoint, seeds, findings)
        reference = SOLUTIONS / f"checkpoint_{checkpoint}" / "objgraph.py"
        if not reference.is_file():
            print(f"selftest: checkpoint {checkpoint}: reference skipped, no "
                  f"solutions/checkpoint_{checkpoint}/objgraph.py")
            continue
        check_reference(checkpoint, reference, seeds, findings)
    for finding in findings:
        print(f"selftest: {finding}")
    print("selftest: ok" if not findings else f"selftest: {len(findings)} failed")
    return 0 if not findings else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
