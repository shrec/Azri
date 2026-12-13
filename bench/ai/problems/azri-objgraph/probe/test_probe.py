"""The azri-objgraph probe: one test per seed 1..--probe-seeds (bench/ai/README.md, "Probe").

Each test runs the reference solutions/checkpoint_<k>/objgraph.py and the program on the
same well-formed script gen.script(seed, k), each with the 10 s case limit, and asserts the
same stdout (CR LF read as LF, as tests/conftest.py reads it) and the same exit code. A
failure's message starts with one class word, the first that applies:

  TIMEOUT    the program did not end within 10 s
  PANIC      exit code 4 and an AZRI panic report (`panic[<code>]: ...`) on stderr
  EXCEPTION  a Python traceback on stderr
  CRASH      an exit code other than 0, 1 and 2, or killed
  MISMATCH   any other difference in stdout or exit code

followed by a short reason. The judge counts a case with a sanitizer report as `sanitizer`
whatever its message. A reference that does not exit 0 fails the case without a class word,
which the judge reports as a harness error: a generated script is never malformed.
"""

import subprocess

import pytest

import gen

RUN_LIMIT = 10  # seconds per program run, the case limit of the benchmark
EXIT_CODES = (0, 1, 2)  # the exit codes checkpoint_1.md defines
PANIC_EXIT = 4  # `azri run` after a panic
PANIC_MARK = "panic["
TRACEBACK_MARK = "Traceback (most recent call last):"
SHOWN = 60  # the most characters of one output line a reason shows


def run(argv, script):
    """(exit code, stdout with CR LF read as LF, stderr); None when it ran over RUN_LIMIT."""
    try:
        result = subprocess.run(argv, input=script.encode("ascii"), capture_output=True,
                                timeout=RUN_LIMIT, check=False)
    except subprocess.TimeoutExpired:
        return None
    stdout = result.stdout.decode("utf-8", "replace").replace("\r\n", "\n")
    return result.returncode, stdout, result.stderr.decode("utf-8", "replace")


def shown(line):
    return repr(line if len(line) <= SHOWN else line[:SHOWN] + "...")


def first_difference(expected, actual):
    want = expected.split("\n")
    got = actual.split("\n")
    for number, (line, other) in enumerate(zip(want, got), 1):
        if line != other:
            return f"stdout line {number}: expected {shown(line)}, got {shown(other)}"
    return f"stdout has {len(got)} lines, the reference {len(want)}"


def stderr_line(stderr, mark):
    """The first stderr line holding `mark`, else the last non-empty one."""
    lines = [line.strip() for line in stderr.splitlines() if line.strip()]
    for line in lines:
        if mark in line:
            return shown(line)
    return shown(lines[-1]) if lines else "''"


def verdict(reference, program):
    """None when the program's run equals the reference's; else `<CLASS> <reason>`."""
    if program is None:
        return f"TIMEOUT no exit within {RUN_LIMIT} s"
    code, stdout, stderr = program
    if code == reference[0] and stdout == reference[1]:
        return None
    if code == PANIC_EXIT and PANIC_MARK in stderr:
        return "PANIC " + stderr_line(stderr, PANIC_MARK)
    if TRACEBACK_MARK in stderr:
        return f"EXCEPTION exit code {code}: " + stderr_line(stderr.split(TRACEBACK_MARK)[-1],
                                                             "Error")
    if code not in EXIT_CODES:
        return f"CRASH exit code {code}"
    if code != reference[0]:
        return f"MISMATCH exit code {code}, the reference {reference[0]}"
    return "MISMATCH " + first_difference(reference[1], stdout)


def test_probe(seed, checkpoint, entrypoint_argv, reference_argv):
    script = gen.script(seed, checkpoint)
    reference = run(reference_argv, script)
    if reference is None or reference[0] != 0:
        pytest.fail(f"the reference failed on seed {seed} (not the program's failure): "
                    f"{'timeout' if reference is None else reference[2][-300:]!r}")
    message = verdict(reference, run(entrypoint_argv, script))
    if message is not None:
        pytest.fail(message)
