"""Tests of azri-objgraph checkpoint 4 (checkpoint_4.md): `snapshot` and `restore` of the
whole graph, reference cycles included, and handles that stay or become stale across a
restore while the id counts never decrease.

Each case is a script, the expected stdout and the expected exit code. Every expected output
was derived by hand from checkpoint_1.md to checkpoint_4.md.
"""

import pytest


def case(name, script, expected, code=0):
    """`script` is a list of lines (each gets an LF) or the exact text; `expected` a list."""
    text = script if isinstance(script, str) else "".join(line + "\n" for line in script)
    return pytest.param(text, "".join(line + "\n" for line in expected), code, id=name)


CORE = [
    case(
        "spec_example",
        ["new 0#0 a", "new 0#0 b", "set 1#1 peer @2#1", "set 2#1 peer @1#1", "snapshot base",
         "del 1#1", "new 0#0 c", "restore base", "get 1#2 peer", "show 0#0", "del 1#1",
         "new 0#0 d", "snapshots"],
        ["1#1", "2#1", "saved base 3", "deleted 1 cleared 1", "1#2", "restored base 3",
         "error StaleHandle", "0#0 root", "  1#1 a peer=@2#1", "  2#1 b peer=@1#1",
         "deleted 1 cleared 1", "1#3", "base"],
    ),
    case(
        "restore_after_the_ids_were_reused",
        ["new 0#0 a", "new 0#0 b", "new 1#1 c", "set 3#1 r @2#1", "snapshot s", "del 1#1",
         "del 2#1", "new 0#0 x", "new 0#0 y", "new 0#0 z", "restore s", "show 0#0",
         "get 1#2 v", "parent 2#2", "incoming 2#1", "new 0#0 w", "del 3#1", "new 1#1 m"],
        ["1#1", "2#1", "3#1", "saved s 4", "deleted 2", "deleted 1", "1#2", "2#2", "3#2",
         "restored s 4", "0#0 root", "  1#1 a", "    3#1 c r=@2#1", "  2#1 b",
         "error StaleHandle", "error StaleHandle", "3#1.r", "4#1", "deleted 1", "3#3"],
    ),
    case(
        "reference_cycles_across_a_restore",
        ["new 0#0 a", "new 0#0 b", "new 2#1 c", "set 1#1 next @2#1", "set 2#1 next @3#1",
         "set 3#1 next @1#1", "set 3#1 self @3#1", "snapshot ring", "set 1#1 next null",
         "del 2#1", "restore ring", "follow 1#1 next next next", "incoming 1#1",
         "incoming 3#1", "del 3#1", "get 2#1 next", "restore ring", "get 2#1 next"],
        ["1#1", "2#1", "3#1", "saved ring 4", "deleted 2", "restored ring 4", "1#1",
         "3#1.next", "2#1.next 3#1.self", "deleted 1 cleared 1", "null", "restored ring 4",
         "@3#1"],
    ),
    case(
        "a_snapshot_is_a_copy",
        ["new 0#0 a", "set 1#1 v 1", "snapshot s", "set 1#1 v 2", "new 1#1 b", "restore s",
         "get 1#1 v", "set 1#1 v 3", "new 0#0 c", "restore s", "show 0#0", "children 1#1"],
        ["1#1", "saved s 2", "2#1", "restored s 2", "1", "2#2", "restored s 2", "0#0 root",
         "  1#1 a v=1", "-"],
    ),
    case(
        "ids_and_generations_across_a_restore",
        ["new 0#0 a", "new 0#0 b", "new 0#0 c", "del 2#1", "snapshot s", "new 0#0 d",
         "new 0#0 e", "restore s", "new 0#0 f", "new 0#0 g", "get 4#1 v", "get 2#2 v",
         "children 0#0"],
        ["1#1", "2#1", "3#1", "deleted 1", "saved s 3", "2#2", "4#1", "restored s 3", "2#3",
         "4#2", "error StaleHandle", "error StaleHandle", "1#1 3#1 2#3 4#2"],
    ),
]

FUNCTIONALITY = [
    case(
        "snapshot_replaces_and_drop_removes",
        ["snapshots", "new 0#0 a", "snapshot b", "snapshot a", "new 0#0 c", "snapshot b",
         "snapshots", "drop a", "snapshots", "restore b", "count"],
        ["-", "1#1", "saved b 2", "saved a 2", "2#1", "saved b 3", "a b", "b",
         "restored b 3", "3"],
    ),
    case(
        "snapshot_names_in_byte_order",
        ["snapshot z", "snapshot a_1", "snapshot a1", "snapshot a", "snapshots"],
        ["saved z 1", "saved a_1 1", "saved a1 1", "saved a 1", "a a1 a_1 z"],
    ),
    case(
        "restore_an_empty_graph",
        ["snapshot empty", "new 0#0 a", "new 1#1 b", "restore empty", "count", "show 1#1",
         "new 0#0 c", "children 0#0"],
        ["saved empty 1", "1#1", "2#1", "restored empty 1", "1", "error StaleHandle", "1#2",
         "1#2"],
    ),
    case(
        "restore_brings_back_the_child_order",
        ["new 0#0 a", "new 0#0 b", "new 0#0 c", "snapshot s", "move 1#1 3#1", "move 2#1 0#0",
         "children 0#0", "restore s", "children 0#0", "path 1#1", "children 3#1"],
        ["1#1", "2#1", "3#1", "saved s 4", "3#1 2#1", "restored s 4", "1#1 2#1 3#1",
         "0#0/1#1", "-"],
    ),
    case(
        "restore_after_prune",
        ["new 0#0 l", "new 1#1 x", "new 1#1 y", "set 3#1 r @2#1", "snapshot s",
         "prune 1#1 where type x", "get 3#1 r", "restore s", "get 3#1 r", "children 1#1"],
        ["1#1", "2#1", "3#1", "saved s 4", "pruned 1 deleted 1 cleared 1", "null",
         "restored s 4", "@2#1", "2#1 3#1"],
    ),
    case(
        "restore_keeps_every_field_type",
        ["new 0#0 a", "set 1#1 i -5", 'set 1#1 s "x.Y"', "set 1#1 r @1#1", "set 1#1 n null",
         "snapshot s", "set 1#1 i 6", 'set 1#1 s "z"', "set 1#1 r null", "set 1#1 n @0#0",
         "restore s", "show 0#0", "incoming 0#0", "incoming 1#1"],
        ["1#1", "saved s 2", "restored s 2", "0#0 root", '  1#1 a i=-5 n=null r=@1#1 s="x.Y"',
         "-", "1#1.r"],
    ),
    case(
        "restore_a_deleted_deep_subtree",
        ["new 0#0 a", "new 1#1 b", "new 2#1 c", "new 3#1 d", "snapshot s", "del 1#1", "count",
         "restore s", "path 4#1", "count"],
        ["1#1", "2#1", "3#1", "4#1", "saved s 5", "deleted 4", "1", "restored s 5",
         "0#0/1#1/2#1/3#1/4#1", "5"],
    ),
]

ERRORS = [
    case(
        "no_snapshot",
        ["restore x", "drop x", "snapshot x", "drop x", "drop x", "restore x", "snapshots",
         "count"],
        ["error NoSnapshot", "error NoSnapshot", "saved x 1", "error NoSnapshot",
         "error NoSnapshot", "-", "1"],
    ),
    case(
        "stale_and_unknown_handles_after_restore",
        ["snapshot s", "new 0#0 a", "restore s", "get 1#1 v", "new 0#0 b", "restore s",
         "set 1#2 v 1", "set 0#0 v @1#3", "new 0#0 c"],
        ["saved s 1", "1#1", "restored s 1", "error StaleHandle", "1#2", "restored s 1",
         "error StaleHandle", "error UnknownHandle", "1#3"],
    ),
    case("malformed_snapshot_without_name", ["snapshot"], ["malformed line 1"], 1),
    case("malformed_snapshot_name", ["count", "snapshot Base"], ["malformed line 2"], 1),
    case("malformed_restore_handle", ["restore 1#1"], ["malformed line 1"], 1),
    case("malformed_snapshots_argument", ["snapshots all"], ["malformed line 1"], 1),
    case("malformed_drop_arity", ["drop", "drop a b"], ["malformed line 1"], 1),
    case("malformed_drop_two_names", ["count", "drop a b"], ["malformed line 2"], 1),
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
