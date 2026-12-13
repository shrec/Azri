"""Tests of azri-objgraph checkpoint 6 (checkpoint_6.md): `stats`, and long scripts within the
limits of the part.

The small cases are a script, the expected stdout and the expected exit code, derived by hand
from checkpoint_1.md to checkpoint_6.md. The long scripts are built here from closed
formulas, and their expected output is known by construction; each is over 10,000 lines and
carries the marker `scale` (tests/conftest.py), so a timeout is told apart from a wrong
output.
"""

import pytest

SCALE_LINES = 10_000  # a script over this many lines is a `scale` test
MAX_LINES = 200_000  # the limit of checkpoint_6.md


def case(name, script, expected, code=0):
    """`script` is a list of lines (each gets an LF) or the exact text; `expected` a list."""
    text = script if isinstance(script, str) else "".join(line + "\n" for line in script)
    return pytest.param(text, "".join(line + "\n" for line in expected), code, id=name)


CORE = [
    case(
        "spec_example",
        ["new 0#0 a", "new 1#1 b", "set 2#1 up @1#1", "set 1#1 down @2#1", "set 1#1 none null",
         "watch 2#1 count", "snapshot s", "stats"],
        ["1#1", "2#1", "watcher 1", "saved s 3", "nodes 3 refs 2 watchers 1 snapshots 1"],
    ),
    case(
        "stats_counts_the_refs_that_are_not_null",
        ["stats", "new 0#0 a", "new 0#0 b", "set 1#1 r @2#1", "set 1#1 n null",
         "set 2#1 s @2#1", "set 1#1 v 5", "stats", "set 1#1 r @1#1", "set 2#1 s null",
         "stats", "set 2#1 s @1#1", "del 1#1", "stats"],
        ["nodes 1 refs 0 watchers 0 snapshots 0", "1#1", "2#1",
         "nodes 3 refs 2 watchers 0 snapshots 0", "nodes 3 refs 1 watchers 0 snapshots 0",
         "deleted 1 cleared 1", "nodes 2 refs 0 watchers 0 snapshots 0"],
    ),
]

FUNCTIONALITY = [
    case(
        "stats_across_watchers_snapshots_and_restore",
        ["new 0#0 a", "new 0#0 b", "set 1#1 r @2#1", "watch 1#1 count", "watch 2#1 count",
         "snapshot s", "snapshot t", "unwatch 1", "del 2#1", "stats", "drop t", "restore s",
         "stats"],
        ["1#1", "2#1", "watcher 1", "watcher 2", "saved s 3", "saved t 3",
         "deleted 1 cleared 1", "nodes 2 refs 0 watchers 0 snapshots 2", "restored s 3",
         "nodes 3 refs 1 watchers 2 snapshots 1"],
    ),
    case(
        "stats_as_the_command_of_a_watcher",
        ["new 0#0 a", "watch 1#1 stats", "set 1#1 v 1", "watch 1#1 del 1#1", "set 1#1 v 2",
         "stats"],
        ["1#1", "watcher 1", "[1] nodes 2 refs 0 watchers 1 snapshots 0", "watcher 2",
         "[1] nodes 2 refs 0 watchers 2 snapshots 0", "[2] deleted 1",
         "nodes 1 refs 0 watchers 0 snapshots 0"],
    ),
]

ERRORS = [
    case("malformed_stats_argument", ["stats 0#0"], ["malformed line 1"], 1),
    case("malformed_watched_stats_argument", ["count", "watch 0#0 stats 1"],
         ["malformed line 2"], 1),
]


# Long scripts: each builder returns (script lines, expected output lines).


def wide_node():
    """100,000 live nodes, 99,998 of them children of 1#1; every other child is deleted and
    the smallest ids are given again."""
    last = 99_999
    script = ["new 0#0 wide"] + ["new 1#1 c"] * (last - 1)
    expected = [f"{k}#1" for k in range(1, last + 1)]
    evens = range(2, last, 2)
    script += [f"del {k}#1" for k in evens]
    expected += ["deleted 1"] * len(evens)
    live = last + 1 - len(evens)
    reused = [f"{k}#2" for k in range(2, 22, 2)]
    odd = [f"{k}#1" for k in range(3, last + 1, 2)]
    script += ["count"] + ["new 1#1 d"] * len(reused)
    script += ["count", "children 1#1", "stats", f"path {last}#1", "move 3#1 0#0",
               "children 0#0"]
    expected += [str(live)] + reused
    expected += [str(live + len(reused)), " ".join(odd + reused),
                 f"nodes {live + len(reused)} refs 0 watchers 0 snapshots 0",
                 f"0#0/1#1/{last}#1", "1#1 3#1"]
    return script, expected


def deep_chain():
    """A chain 999 nodes deep; its last node moves 10,000 times, each move checking for a
    cycle up the chain; then `path`, `show` and the delete of the whole chain."""
    depth = 999
    script = ["new 0#0 n"] + [f"new {k - 1}#1 n" for k in range(2, depth + 1)]
    expected = [f"{k}#1" for k in range(1, depth + 1)]
    script += [f"move {depth}#1 1#1", f"move {depth}#1 {depth - 1}#1"] * 5_000
    script += [f"path {depth}#1", "children 1#1", f"move 1#1 {depth}#1", "show 1#1",
               "del 1#1", "count"]
    expected += ["/".join(["0#0"] + [f"{k}#1" for k in range(1, depth + 1)]), "2#1",
                 "error Cycle"]
    expected += ["  " * (k - 1) + f"{k}#1 n" for k in range(1, depth + 1)]
    expected += [f"deleted {depth}", "1"]
    return script, expected


def hub_and_ring():
    """100,000 refs: every node points at 1#1 and at the next node of a ring. Deleting 1#1
    clears 49,999 of them; then 30,000 deletes each clear one."""
    n = 50_000
    script = ["new 0#0 n"] * n
    expected = [f"{k}#1" for k in range(1, n + 1)]
    script += [f"set {k}#1 hub @1#1" for k in range(1, n + 1)]
    script += [f"set {k}#1 next @{k % n + 1}#1" for k in range(1, n + 1)]
    script += ["stats", "follow 1#1 next next next", "incoming 2#1", "incoming 1#1", "del 2#1",
               "get 1#1 next", "del 1#1", "stats", "new 0#0 x", "new 0#0 x", "new 0#0 x",
               "incoming 3#1", "incoming 4#1", f"show {n}#1"]
    hub = [f"{k}#1.hub" for k in range(1, n + 1)] + [f"{n}#1.next"]
    expected += [f"nodes {n + 1} refs {2 * n} watchers 0 snapshots 0", "4#1", "1#1.next",
                 " ".join(hub), "deleted 1 cleared 1", "null", f"deleted 1 cleared {n - 1}",
                 f"nodes {n - 1} refs {n - 3} watchers 0 snapshots 0", "1#2", "2#2",
                 f"{n + 1}#1", "-", "3#1.next", f"{n}#1 n hub=null next=null"]
    low = 20_000
    script += [f"del {k}#1" for k in range(n - 1, low - 1, -1)]
    expected += ["deleted 1 cleared 1"] * (n - low)
    script += ["stats", "new 0#0 y", f"get {low - 1}#1 next", f"get {low - 2}#1 next"]
    expected += [f"nodes {low + 2} refs {low - 4} watchers 0 snapshots 0", f"{low}#2", "null",
                 f"@{low - 1}#1"]
    return script, expected


def many_watchers():
    """20,000 watchers queued by one delete (1,000 run, then WatchLimit), one watcher run per
    `set`, and 5,000 watchers that delete their own node."""
    n = 20_000
    nodes = range(2, n + 2)  # node k has watcher k - 1
    script = ["new 0#0 t"] + ["new 0#0 n"] * n
    expected = [f"{k}#1" for k in range(1, n + 2)]
    script += [f"set {k}#1 r @1#1" for k in nodes]
    script += [f"watch {k}#1 get {k}#1 r" for k in nodes]
    expected += [f"watcher {k - 1}" for k in nodes]
    script += ["del 1#1", "stats"]
    expected += [f"deleted 1 cleared {n}"] + [f"[{w}] null" for w in range(1, 1001)]
    expected += ["error WatchLimit", f"nodes {n + 1} refs 0 watchers {n} snapshots 0"]
    script += [f"set {k}#1 r null" for k in nodes]
    expected += [f"[{k - 1}] null" for k in nodes]
    script += [f"watchers {n + 1}#1", f"unwatch {n}", f"watchers {n + 1}#1"]
    expected += [str(n), "-"]
    m = 5_000
    doomed = range(2, m + 2)  # node k gets watcher n + k - 1
    script += [f"watch {k}#1 del {k}#1" for k in doomed]
    expected += [f"watcher {n + k - 1}" for k in doomed]
    script += [f"set {k}#1 r null" for k in doomed]
    for k in doomed:
        expected += [f"[{k - 1}] null", f"[{n + k - 1}] deleted 1"]
    script += ["stats", "new 0#0 z", "new 0#0 z", "watchers 2#2"]
    expected += [f"nodes {n + 1 - m} refs 0 watchers {n - 1 - m} snapshots 0", "1#2", "2#2",
                 "-"]
    return script, expected


def snapshot_of_a_large_ring():
    """A snapshot of 40,002 nodes with a ring of refs and a watcher, restored twice after the
    whole graph was deleted and its ids were reused."""
    n = 40_000
    top = n + 1  # children 2..top of 1#1
    fresh = 20_000
    script = ["new 0#0 top"] + ["new 1#1 n"] * n
    expected = [f"{k}#1" for k in range(1, top + 1)]
    script += [f"set {k}#1 nx @{k + 1}#1" for k in range(2, top)] + [f"set {top}#1 nx @2#1"]
    script += ["watch 2#1 get 2#1 nx", "snapshot s", "stats", "del 1#1"]
    expected += ["watcher 1", f"saved s {n + 2}",
                 f"nodes {n + 2} refs {n} watchers 1 snapshots 1", f"deleted {n + 1}"]
    script += ["new 0#0 m"] * fresh
    expected += [f"{k}#2" for k in range(1, fresh + 1)]
    script += ["restore s", "stats", f"get {fresh}#2 nx", "follow 2#1 nx nx nx",
               "incoming 2#1", "del 3#1", "restore s", "get 2#1 nx", "new 0#0 q", "drop s",
               "stats", "restore s"]
    expected += [f"restored s {n + 2}", f"nodes {n + 2} refs {n} watchers 1 snapshots 1",
                 "error StaleHandle", "5#1", f"{top}#1.nx", "deleted 1 cleared 1",
                 "[1] null", f"restored s {n + 2}", "@3#1", f"{top + 1}#1",
                 f"nodes {n + 3} refs {n} watchers 1 snapshots 0", "error NoSnapshot"]
    return script, expected


def prune_a_wide_node():
    """`prune` deletes 30,000 of 60,000 children, each delete clearing one ref; then `show`
    of the 30,000 that are left."""
    n = 60_000
    last = n + 1  # children 2..last of 1#1: type a for even ids, b for odd ones
    half = n // 2
    script = ["new 0#0 bag"] + [f"new 1#1 {'a' if k % 2 == 0 else 'b'}"
                                for k in range(2, last + 1)]
    expected = [f"{k}#1" for k in range(1, last + 1)]
    script += [f"set {k}#1 p @{k - 1}#1" for k in range(3, last + 1, 2)]
    script += ["prune 1#1 where type a", "count", "show 1#1", "new 1#1 c", "new 1#1 c",
               "new 1#1 c", "stats"]
    expected += [f"pruned {half} deleted {half} cleared {half}", str(half + 2), "1#1 bag"]
    expected += [f"  {k}#1 b p=null" for k in range(3, last + 1, 2)]
    expected += ["2#2", "4#2", "6#2", f"nodes {half + 5} refs 0 watchers 0 snapshots 0"]
    return script, expected


SCALE = [
    pytest.param(wide_node, id="wide_node"),
    pytest.param(deep_chain, id="deep_chain"),
    pytest.param(hub_and_ring, id="hub_and_ring"),
    pytest.param(many_watchers, id="many_watchers"),
    pytest.param(snapshot_of_a_large_ring, id="snapshot_of_a_large_ring"),
    pytest.param(prune_a_wide_node, id="prune_a_wide_node"),
]


def check(objgraph, script, expected, code):
    returncode, stdout = objgraph(script)
    assert stdout == expected
    assert returncode == code


@pytest.mark.parametrize("script,expected,code", CORE)
def test_core(objgraph, script, expected, code):
    check(objgraph, script, expected, code)


@pytest.mark.functionality
@pytest.mark.parametrize("script,expected,code", FUNCTIONALITY)
def test_functionality(objgraph, script, expected, code):
    check(objgraph, script, expected, code)


@pytest.mark.error
@pytest.mark.parametrize("script,expected,code", ERRORS)
def test_error(objgraph, script, expected, code):
    check(objgraph, script, expected, code)


@pytest.mark.scale
@pytest.mark.parametrize("build", SCALE)
def test_scale(objgraph, build):
    """Compares line by line and names the first difference: a diff of megabytes of output
    would cost more time than the run."""
    script, expected = build()
    assert SCALE_LINES < len(script) <= MAX_LINES
    returncode, stdout = objgraph("".join(line + "\n" for line in script))
    assert returncode == 0
    lines = stdout.split("\n")
    assert lines.pop() == "", "the output does not end with a line feed"
    for number, (got, want) in enumerate(zip(lines, expected), 1):
        if got != want:
            pytest.fail(f"output line {number} is {got[:120]!r}, expected {want[:120]!r}")
    assert len(lines) == len(expected)
