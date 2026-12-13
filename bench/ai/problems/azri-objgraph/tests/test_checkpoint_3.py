"""Tests of azri-objgraph checkpoint 3 (checkpoint_3.md): subtree moves with the descendant
check, `path`, and `prune`, which deletes during a pre-order walk.

Each case is a script, the expected stdout and the expected exit code. Every expected output
was derived by hand from checkpoint_1.md to checkpoint_3.md.
"""

import pytest


def case(name, script, expected, code=0):
    """`script` is a list of lines (each gets an LF) or the exact text; `expected` a list."""
    text = script if isinstance(script, str) else "".join(line + "\n" for line in script)
    return pytest.param(text, "".join(line + "\n" for line in expected), code, id=name)


ITEMS = ["new 0#0 list", "new 1#1 item", "new 1#1 item", "new 1#1 item"]
ITEMS_OUT = ["1#1", "2#1", "3#1", "4#1"]

CORE = [
    case(
        "spec_example",
        ITEMS + ["set 2#1 next null", "set 3#1 next @2#1", "set 4#1 next @3#1", "new 0#0 list",
                 "move 4#1 5#1", "path 4#1", "move 1#1 1#1", "prune 1#1 where next = null",
                 "show 0#0"],
        ITEMS_OUT + ["5#1", "0#0/5#1/4#1", "error Cycle", "pruned 2 deleted 2 cleared 2",
                     "0#0 root", "  1#1 list", "  5#1 list", "    4#1 item next=null"],
    ),
    case(
        "move_a_subtree",
        ["new 0#0 a", "new 1#1 b", "new 2#1 c", "new 0#0 d", "move 2#1 4#1", "show 0#0",
         "path 3#1"],
        ["1#1", "2#1", "3#1", "4#1", "0#0 root", "  1#1 a", "  4#1 d", "    2#1 b",
         "      3#1 c", "0#0/4#1/2#1/3#1"],
    ),
    case(
        "move_into_own_subtree",
        ["new 0#0 a", "new 1#1 b", "new 2#1 c", "move 1#1 3#1", "move 1#1 1#1", "move 0#0 1#1",
         "move 3#1 0#0", "path 3#1", "children 2#1"],
        ["1#1", "2#1", "3#1", "error Cycle", "error Cycle", "error RootNode", "0#0/3#1", "-"],
    ),
    case(
        "prune_by_type",
        ["new 0#0 dir", "new 1#1 file", "new 1#1 tmp", "new 3#1 file", "new 1#1 file",
         "prune 1#1 where type tmp", "children 1#1"],
        ["1#1", "2#1", "3#1", "4#1", "5#1", "pruned 1 deleted 2", "2#1 5#1"],
    ),
    case(
        "prune_sees_references_cleared_earlier",
        ITEMS + ["set 2#1 next null", "set 3#1 next @2#1", "set 4#1 next @3#1",
                 "prune 1#1 where next = null", "count"],
        ITEMS_OUT + ["pruned 3 deleted 3 cleared 2", "2"],
    ),
    case(
        "prune_does_not_revisit",
        ITEMS + ["set 4#1 next null", "set 3#1 next @4#1", "set 2#1 next @3#1",
                 "prune 1#1 where next = null", "show 1#1"],
        ITEMS_OUT + ["pruned 1 deleted 1 cleared 1", "1#1 list", "  2#1 item next=@3#1",
                     "  3#1 item next=null"],
    ),
]

FUNCTIONALITY = [
    case(
        "move_keeps_handles_and_references",
        ["new 0#0 a", "new 0#0 b", "new 1#1 c", "set 2#1 r @3#1", "move 3#1 2#1",
         "follow 2#1 r", "parent 3#1", "incoming 3#1", "children 1#1"],
        ["1#1", "2#1", "3#1", "3#1", "2#1", "2#1.r", "-"],
    ),
    case(
        "move_to_the_same_parent_appends",
        ["new 0#0 a", "new 0#0 b", "new 0#0 c", "move 1#1 0#0", "children 0#0"],
        ["1#1", "2#1", "3#1", "2#1 3#1 1#1"],
    ),
    case(
        "prune_skips_the_descendants_of_a_match",
        ["new 0#0 r", "new 1#1 x", "new 2#1 x", "new 1#1 y", "new 4#1 x",
         "prune 1#1 where type x", "show 1#1"],
        ["1#1", "2#1", "3#1", "4#1", "5#1", "pruned 2 deleted 3", "1#1 r", "  4#1 y"],
    ),
    case(
        "prune_never_deletes_its_start",
        ["new 0#0 a", "set 1#1 v 1", "prune 1#1 where v = 1", "prune 0#0 where type root",
         "prune 0#0 where v = 1", "count"],
        ["1#1", "pruned 0 deleted 0", "pruned 0 deleted 0", "pruned 1 deleted 1", "1"],
    ),
    case(
        "prune_compares_only_the_same_type",
        ["new 0#0 bag", "new 1#1 n", "new 1#1 n", "new 1#1 n", "new 1#1 n", "set 2#1 v 1",
         "set 3#1 v 5", 'set 4#1 v "5"', "set 5#1 w 9", "prune 1#1 where v >= 5",
         "children 1#1", "prune 1#1 where v != 1", 'prune 1#1 where v < "6"',
         "prune 1#1 where has w", "children 1#1"],
        ["1#1", "2#1", "3#1", "4#1", "5#1", "pruned 1 deleted 1", "2#1 4#1 5#1",
         "pruned 0 deleted 0", "pruned 1 deleted 1", "pruned 1 deleted 1", "2#1"],
    ),
    case(
        "prune_strings_in_byte_order",
        ["new 0#0 bag", "new 1#1 n", "new 1#1 n", "new 1#1 n", 'set 2#1 s "B"',
         'set 3#1 s "a"', 'set 4#1 s "ab"', 'prune 1#1 where s <= "a"', "children 1#1"],
        ["1#1", "2#1", "3#1", "4#1", "pruned 2 deleted 2", "4#1"],
    ),
    case(
        "prune_counts_a_field_cleared_before_its_node_went",
        ["new 0#0 r", "new 1#1 a", "new 1#1 b", "set 3#1 p @2#1", "set 2#1 k 1",
         "set 3#1 k 1", "prune 1#1 where k = 1"],
        ["1#1", "2#1", "3#1", "pruned 2 deleted 2 cleared 1"],
    ),
    case(
        "prune_references_that_are_not_null",
        ["new 0#0 list", "new 1#1 n", "new 1#1 n", "set 2#1 r @0#0", "set 3#1 r null",
         "prune 1#1 where r != null", "children 1#1", "incoming 0#0"],
        ["1#1", "2#1", "3#1", "pruned 1 deleted 1", "3#1", "-"],
    ),
    case("path_of_the_root", ["path 0#0"], ["0#0"]),
]

ERRORS = [
    case(
        "move_with_stale_handles",
        ["new 0#0 a", "new 0#0 b", "del 2#1", "move 1#1 2#1", "move 2#1 1#1", "move 1#1 9#1"],
        ["1#1", "2#1", "deleted 1", "error StaleHandle", "error StaleHandle",
         "error UnknownHandle"],
    ),
    case(
        "prune_and_path_from_a_stale_handle",
        ["new 0#0 a", "del 1#1", "prune 1#1 where type a", "path 1#1"],
        ["1#1", "deleted 1", "error StaleHandle", "error StaleHandle"],
    ),
    case("malformed_null_with_order", ["prune 0#0 where r < null"], ["malformed line 1"], 1),
    case("malformed_without_where", ["count", "prune 0#0 when type a"],
         ["malformed line 2"], 1),
    case("malformed_operator", ["prune 0#0 where v =< 1"], ["malformed line 1"], 1),
    case("malformed_predicate_shape", ["prune 0#0 where type"], ["malformed line 1"], 1),
    case("malformed_reference_literal", ["prune 0#0 where r = @1#1"], ["malformed line 1"],
         1),
    case("malformed_move_arity", ["move 0#0"], ["malformed line 1"], 1),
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
