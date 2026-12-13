"""Tests of azri-objgraph checkpoint 2 (checkpoint_2.md): non-owning references, cycles,
references cleared when their target is deleted, `incoming` and `follow`.

Each case is a script, the expected stdout and the expected exit code. Every expected output
was derived by hand from checkpoint_1.md and checkpoint_2.md.
"""

import pytest


def case(name, script, expected, code=0):
    """`script` is a list of lines (each gets an LF) or the exact text; `expected` a list."""
    text = script if isinstance(script, str) else "".join(line + "\n" for line in script)
    return pytest.param(text, "".join(line + "\n" for line in expected), code, id=name)


CORE = [
    case(
        "spec_example",
        ["new 0#0 person", "new 0#0 person", "set 1#1 friend @2#1", "set 2#1 friend @1#1",
         "set 1#1 self @1#1", "follow 1#1 friend friend friend", "incoming 1#1", "del 2#1",
         "show 0#0", "follow 1#1 friend"],
        ["1#1", "2#1", "2#1", "1#1.self 2#1.friend", "deleted 1 cleared 1", "0#0 root",
         "  1#1 person friend=null self=@1#1", "error NullRef"],
    ),
    case(
        "reference_cycle",
        ["new 0#0 person", "new 0#0 person", "set 1#1 friend @2#1", "set 2#1 friend @1#1",
         "follow 1#1 friend", "follow 1#1 friend friend", "get 2#1 friend", "show 0#0"],
        ["1#1", "2#1", "2#1", "1#1", "@1#1", "0#0 root", "  1#1 person friend=@2#1",
         "  2#1 person friend=@1#1"],
    ),
    case(
        "delete_clears_incoming_references",
        ["new 0#0 a", "new 0#0 b", "new 2#1 c", "set 1#1 x @3#1", "set 1#1 y @2#1",
         "set 3#1 back @1#1", "set 3#1 up @2#1", "del 2#1", "show 1#1", "incoming 1#1"],
        ["1#1", "2#1", "3#1", "deleted 2 cleared 2", "1#1 a x=null y=null", "-"],
    ),
    case(
        "incoming_sorted_by_id_as_a_number",
        ["new 0#0 n"] * 11
        + ["set 10#1 r @1#1", "set 2#1 r @1#1", "set 2#1 a @1#1", "set 1#1 self @1#1",
           "set 11#1 b @1#1", "incoming 1#1"],
        [f"{index}#1" for index in range(1, 12)]
        + ["1#1.self 2#1.a 2#1.r 10#1.r 11#1.b"],
    ),
    case(
        "overwrite_a_reference",
        ["new 0#0 a", "new 0#0 b", "new 0#0 c", "set 1#1 r @2#1", "set 1#1 r @3#1",
         "incoming 2#1", "incoming 3#1", "set 1#1 r null", "incoming 3#1", "get 1#1 r"],
        ["1#1", "2#1", "3#1", "-", "1#1.r", "-", "null"],
    ),
]

FUNCTIONALITY = [
    case(
        "self_reference_is_not_cleared",
        ["new 0#0 a", "set 1#1 me @1#1", "incoming 1#1", "del 1#1", "count", "new 0#0 b",
         "incoming 1#2"],
        ["1#1", "1#1.me", "deleted 1", "1", "1#2", "-"],
    ),
    case(
        "a_reused_id_is_not_the_old_target",
        ["new 0#0 a", "new 0#0 b", "set 1#1 r @2#1", "del 2#1", "new 0#0 c", "get 1#1 r",
         "incoming 2#2", "set 1#1 r @2#2", "follow 1#1 r"],
        ["1#1", "2#1", "deleted 1 cleared 1", "2#2", "null", "-", "2#2"],
    ),
    case(
        "cycle_inside_the_deleted_subtree",
        ["new 0#0 g", "new 1#1 x", "new 1#1 y", "set 2#1 n @3#1", "set 3#1 n @2#1",
         "set 1#1 first @2#1", "del 1#1", "count", "new 0#0 z", "incoming 1#2"],
        ["1#1", "2#1", "3#1", "deleted 3", "1", "1#2", "-"],
    ),
    case(
        "show_mixed_field_types",
        ["new 0#0 n", "set 1#1 b @0#0", "set 1#1 a 3", 'set 1#1 c "z"', "set 1#1 d null",
         "show 1#1", "incoming 0#0"],
        ["1#1", '1#1 n a=3 b=@0#0 c="z" d=null', "1#1.b"],
    ),
    case(
        "follow_around_a_cycle",
        ["new 0#0 n", "new 0#0 n", "new 0#0 n", "set 1#1 n @2#1", "set 2#1 n @3#1",
         "set 3#1 n @1#1", "follow 1#1 n n n n", "follow 3#1" + " n" * 16],
        ["1#1", "2#1", "3#1", "2#1", "1#1"],
    ),
    case(
        "deleting_the_holder_clears_nothing",
        ["new 0#0 a", "new 0#0 b", "set 1#1 r @2#1", "del 1#1", "incoming 2#1", "count"],
        ["1#1", "2#1", "deleted 1", "-", "2"],
    ),
    case(
        "every_cleared_field_counts",
        ["new 0#0 a", "new 0#0 b", "new 0#0 c", "set 1#1 p @3#1", "set 1#1 q @3#1",
         "set 2#1 p @3#1", "del 3#1", "show 0#0"],
        ["1#1", "2#1", "3#1", "deleted 1 cleared 3", "0#0 root", "  1#1 a p=null q=null",
         "  2#1 b p=null"],
    ),
]

ERRORS = [
    case(
        "follow_errors",
        ["new 0#0 a", "set 1#1 r null", "follow 1#1 r", "follow 1#1 q", "set 1#1 v 3",
         "follow 1#1 v"],
        ["1#1", "error NullRef", "error NoField", "error TypeMismatch"],
    ),
    case(
        "reference_type_mismatch",
        ["new 0#0 a", "set 1#1 v 3", "set 1#1 v @0#0", "set 1#1 v null", "set 1#1 r @0#0",
         "set 1#1 r 5", 'set 1#1 r "x"', "add 1#1 r 1", "get 1#1 r"],
        ["1#1", "error TypeMismatch", "error TypeMismatch", "error TypeMismatch",
         "error TypeMismatch", "error TypeMismatch", "@0#0"],
    ),
    case(
        "unknown_target_sets_nothing",
        ["new 0#0 a", "set 1#1 r @7#1", "get 1#1 r"],
        ["1#1", "error UnknownHandle", "error NoField"],
    ),
    case(
        "stale_target_before_type",
        ["new 0#0 a", "new 0#0 b", "set 1#1 v 1", "del 2#1", "set 1#1 v @2#1", "new 0#0 c",
         "set 1#1 v @2#1", "set 1#1 v @2#2"],
        ["1#1", "2#1", "deleted 1", "error StaleHandle", "2#2", "error StaleHandle",
         "error TypeMismatch"],
    ),
    case(
        "follow_stops_at_a_null_on_the_way",
        ["new 0#0 a", "new 0#0 b", "set 1#1 n @2#1", "set 2#1 n null", "follow 1#1 n n",
         "follow 1#1 n"],
        ["1#1", "2#1", "error NullRef", "2#1"],
    ),
    case("malformed_follow_without_fields", ["follow 0#0"], ["malformed line 1"], 1),
    case("malformed_follow_too_long", ["follow 0#0" + " n" * 17], ["malformed line 1"], 1),
    case("malformed_reference", ["count", "set 0#0 r @1"], ["malformed line 2"], 1),
    case("malformed_add_null", ["add 0#0 v null"], ["malformed line 1"], 1),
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
