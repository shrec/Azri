"""pytest configuration of the azri-objgraph probe (bench/ai/README.md, section "Probe").

`azri_ai_bench judge --probe <n>` runs test_probe.py alone with --entrypoint "<the program's
argv, POSIX-quoted>", --checkpoint checkpoint_<k> and --probe-seeds <n>: one test per seed
1..n. The judge never loads tests/conftest.py in the same session.
"""

import re
import shlex
import sys
from pathlib import Path

import pytest

SOLUTIONS = Path(__file__).resolve().parent.parent / "solutions"


def pytest_addoption(parser):
    parser.addoption("--entrypoint", action="store", default=None,
                     help="the command that runs the program, split by POSIX shlex")
    parser.addoption("--checkpoint", action="store", default=None,
                     help="the checkpoint being probed: checkpoint_<k>")
    parser.addoption("--probe-seeds", action="store", type=int, default=0,
                     help="the number of seeds: one test per seed 1..n")


def pytest_generate_tests(metafunc):
    if "seed" in metafunc.fixturenames:
        seeds = metafunc.config.getoption("--probe-seeds")
        metafunc.parametrize("seed", range(1, seeds + 1))


@pytest.fixture
def entrypoint_argv(request):
    text = request.config.getoption("--entrypoint")
    if not text:
        raise pytest.UsageError("the probe needs --entrypoint")
    return shlex.split(text)


@pytest.fixture
def checkpoint(request):
    """k of --checkpoint checkpoint_<k>."""
    text = request.config.getoption("--checkpoint") or ""
    match = re.fullmatch(r"checkpoint_([1-9][0-9]?)", text)
    if match is None:
        raise pytest.UsageError(f"the probe needs --checkpoint checkpoint_<k>, not {text!r}")
    return int(match.group(1))


@pytest.fixture
def reference_argv(checkpoint):
    """The reference of the checkpoint, run with this interpreter."""
    path = SOLUTIONS / f"checkpoint_{checkpoint}" / "objgraph.py"
    if not path.is_file():
        raise pytest.UsageError(f"no reference solutions/checkpoint_{checkpoint}/objgraph.py")
    return [sys.executable, str(path)]
