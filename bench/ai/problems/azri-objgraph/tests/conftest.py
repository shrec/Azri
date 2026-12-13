"""pytest configuration of azri-objgraph, shaped like a SlopCodeBench problem's conftest.

The judge (bench/ai/suites.hpp) runs test_checkpoint_1.py .. test_checkpoint_<k>.py with
--entrypoint "<the program's argv, POSIX-quoted>" and --checkpoint checkpoint_<k>. Tests
without a marker are core tests; the others are marked `functionality`, `error` or `scale`.
A `scale` test runs a script of over 10,000 lines (checkpoint 6). It measures speed, which
is read apart from correctness: its failure is in practice a timeout at RUN_LIMIT.
"""

import shlex
import subprocess

import pytest

RUN_LIMIT = 10  # seconds per program run, the case limit of the benchmark


def pytest_addoption(parser):
    parser.addoption("--entrypoint", action="store", required=True,
                     help="the command that runs objgraph, split by POSIX shlex")
    parser.addoption("--checkpoint", action="store", required=True,
                     help="the checkpoint being judged: checkpoint_<k>")


def pytest_configure(config):
    config.addinivalue_line("markers", "functionality: a test beyond the core behaviour")
    config.addinivalue_line("markers", "error: a test of a failing command or a bad script")
    config.addinivalue_line("markers", "scale: a script of over 10,000 lines, judged as speed")


@pytest.fixture
def entrypoint_argv(request):
    return shlex.split(request.config.getoption("--entrypoint"))


@pytest.fixture
def checkpoint(request):
    return request.config.getoption("--checkpoint")


@pytest.fixture
def objgraph(entrypoint_argv):
    """run(script, args=()) runs objgraph with the ASCII bytes of `script` on stdin and
    returns (exit code, stdout with every CR LF replaced by LF)."""

    def run(script, args=()):
        result = subprocess.run(
            [*entrypoint_argv, *args],
            input=script.encode("ascii"),
            capture_output=True,
            timeout=RUN_LIMIT,
            check=False,
        )
        stdout = result.stdout.decode("utf-8", "replace").replace("\r\n", "\n")
        return result.returncode, stdout

    return run
