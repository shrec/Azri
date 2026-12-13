#!/usr/bin/env python3
"""Fetch the pinned data of an external suite (bench/ai/README.md, section "Suites").

usage: python bench/ai/fetch_suite.py <suite dir> [<data>]

Reads <suite dir>/suite.json and fetches exactly its commit into <data>/<commit>/ (by
default out/suites of the source tree, which git ignores): a shallow (--depth 1),
blob-filtered (--filter=blob:none) fetch into a sparse checkout that holds the suite's
problem directory. A second run, or a run for another problem of the same commit, adds the
problem to the same checkout and fetches nothing it already has. It then checks that HEAD
is the commit and prints the problem directory. Any failure prints git's message and exits
1; a usage error exits 2. It uses only the Python standard library and git.
"""

import json
import os
import subprocess
import sys
from pathlib import Path

USAGE = "usage: python bench/ai/fetch_suite.py <suite dir> [<data>]"
DEFAULT_DATA = Path(__file__).resolve().parents[2] / "out" / "suites"
KEYS = ("id", "source", "commit", "problem", "command", "steps")
OPTIONAL_KEYS = ("stdin",)  # suite.json may hold it; the fetch does not use it
HEX = frozenset("0123456789abcdef")


class FetchError(Exception):
    pass


def load_suite(suite_dir):
    """The fields this script uses: (source, commit, problem).

    azri_ai_bench judge checks the whole suite.json contract (bench/ai/suites.hpp); this
    refuses only what would make the fetch itself wrong. A local suite (the key `local`)
    lives in the source tree and has nothing to fetch, so it is refused first.
    """
    path = suite_dir / "suite.json"
    try:
        suite = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise FetchError(f"{path.as_posix()}: {error}") from error
    if isinstance(suite, dict) and "local" in suite:
        raise FetchError(
            f"{path.as_posix()}: a local suite is read from the source tree"
            f" ({suite['local']!r}) and never fetched"
        )
    required = None
    if isinstance(suite, dict):
        required = sorted(key for key in suite if key not in OPTIONAL_KEYS)
    if required != sorted(KEYS):
        raise FetchError(
            f"{path.as_posix()}: needs exactly the keys {', '.join(KEYS)}"
            f" (and optionally {', '.join(OPTIONAL_KEYS)})"
        )
    source, commit, problem = suite["source"], suite["commit"], suite["problem"]
    if not isinstance(source, str) or not source.startswith("https://"):
        raise FetchError(f"{path.as_posix()}: source is not an https URL")
    if not isinstance(commit, str) or len(commit) != 40 or not set(commit) <= HEX:
        raise FetchError(f"{path.as_posix()}: commit is not 40 lowercase hex digits")
    plain = isinstance(problem, str) and problem != ""
    if not plain or any(part in problem for part in ("/", "\\", ":", "..")):
        raise FetchError(f"{path.as_posix()}: problem is not a plain name")
    return source, commit, problem


def git(args, cwd, check=True):
    """Runs git with an argv list (never a shell); a failure raises with git's message."""
    environment = dict(os.environ, GIT_TERMINAL_PROMPT="0")
    try:
        result = subprocess.run(
            ["git", *args], cwd=cwd, capture_output=True, text=True, env=environment
        )
    except OSError as error:
        raise FetchError(f"cannot run git: {error}") from error
    if check and result.returncode != 0:
        message = (result.stderr or result.stdout).strip()
        raise FetchError(f"git {' '.join(args)} failed (exit {result.returncode}): {message}")
    return result


def fetch(source, commit, problem, data):
    """Fetches `commit` into data/commit with `problem` in its sparse set; the problem dir."""
    checkout = data / commit
    try:
        checkout.mkdir(parents=True, exist_ok=True)
    except OSError as error:
        raise FetchError(f"{checkout.as_posix()}: {error}") from error
    if not (checkout / ".git").exists():
        git(["init", "-q"], checkout)
    remote = git(["remote", "get-url", "origin"], checkout, check=False)
    if remote.returncode != 0:
        git(["remote", "add", "origin", source], checkout)
    elif remote.stdout.strip() != source:
        raise FetchError(
            f"{checkout.as_posix()}: remote origin is {remote.stdout.strip()}, not {source}"
        )
    # `sparse-checkout list` fails while the checkout is not sparse yet (a fresh one).
    if git(["sparse-checkout", "list"], checkout, check=False).returncode != 0:
        git(["sparse-checkout", "set", "--cone", problem], checkout)
    else:
        git(["sparse-checkout", "add", problem], checkout)
    git(["fetch", "-q", "--depth", "1", "--filter=blob:none", "origin", commit], checkout)
    git(["checkout", "-q", "--detach", "FETCH_HEAD"], checkout)
    head = git(["rev-parse", "HEAD"], checkout).stdout.strip()
    if head != commit:
        raise FetchError(f"{checkout.as_posix()}: HEAD is {head}, not {commit}")
    problem_dir = checkout / problem
    if not problem_dir.is_dir():
        raise FetchError(f"commit {commit} of {source} has no directory {problem}")
    return problem_dir


def main(argv):
    if len(argv) not in (2, 3) or any(arg.startswith("-") for arg in argv[1:]):
        print(USAGE, file=sys.stderr)
        return 2
    data = Path(argv[2]) if len(argv) == 3 else DEFAULT_DATA
    try:
        source, commit, problem = load_suite(Path(argv[1]))
        problem_dir = fetch(source, commit, problem, data.resolve())
    except FetchError as error:
        print(f"fetch_suite: {error}", file=sys.stderr)
        return 1
    print(problem_dir.as_posix())
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
