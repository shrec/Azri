"""Tests of azri-objgraph checkpoint 1 (checkpoint_1.md): the owning tree, handles that go
stale, ids that are reused, typed fields, and malformed scripts.

Each case is a script, the expected stdout and the expected exit code. Every expected output
was derived by hand from checkpoint_1.md.
"""

import pytest


def case(name, script, expected, code=0):
    """`script` is a list of lines (each gets an LF) or the exact text; `expected` a list."""
    text = script if isinstance(script, str) else "".join(line + "\n" for line in script)
    return pytest.param(text, "".join(line + "\n" for line in expected), code, id=name)


CORE = [
    case(
        "spec_example",
        ["new 0#0 folder", "new 1#1 file", "set 2#1 size 10", "add 2#1 size 5",
         "new 0#0 folder", "del 1#1", "new 0#0 item", "get 2#1 size", "show 0#0"],
        ["1#1", "2#1", "15", "3#1", "deleted 2", "1#2", "error StaleHandle", "0#0 root",
         "  3#1 folder", "  1#2 item"],
    ),
    case(
        "tree_and_show",
        ["new 0#0 folder", "new 1#1 file", "new 1#1 file", "new 0#0 folder",
         "set 2#1 size 10", 'set 2#1 name "a.txt"', "show 0#0"],
        ["1#1", "2#1", "3#1", "4#1", "0#0 root", "  1#1 folder",
         '    2#1 file name="a.txt" size=10', "    3#1 file", "  4#1 folder"],
    ),
    case(
        "stale_after_id_reuse",
        ["new 0#0 a", "new 1#1 b", "new 0#0 c", "del 1#1", "new 0#0 d", "new 0#0 e",
         "get 2#1 x", "children 1#1", "children 0#0", "parent 2#2", "count"],
        ["1#1", "2#1", "3#1", "deleted 2", "1#2", "2#2", "error StaleHandle",
         "error StaleHandle", "3#1 1#2 2#2", "0#0", "4"],
    ),
    case(
        "typed_fields",
        ["new 0#0 acct", "set 1#1 balance 100", "add 1#1 balance -30", "get 1#1 balance",
         'set 1#1 owner "bob"', "get 1#1 owner", "set 1#1 balance -5", "get 1#1 balance",
         "show 1#1"],
        ["1#1", "70", "70", '"bob"', "-5", '1#1 acct balance=-5 owner="bob"'],
    ),
    case(
        "smallest_free_id",
        ["new 0#0 n", "new 0#0 n", "new 0#0 n", "new 0#0 n", "del 3#1", "del 1#1",
         "new 0#0 n", "new 0#0 n", "new 0#0 n", "del 1#2", "new 0#0 n", "children 0#0"],
        ["1#1", "2#1", "3#1", "4#1", "deleted 1", "deleted 1", "1#2", "3#2", "5#1",
         "deleted 1", "1#3", "2#1 4#1 3#2 5#1 1#3"],
    ),
    case(
        "subtree_show_and_parent",
        ["new 0#0 a", "new 1#1 b", "new 2#1 c", "new 1#1 d", "set 3#1 k 1", "show 1#1",
         "parent 3#1", "parent 0#0", "children 3#1"],
        ["1#1", "2#1", "3#1", "4#1", "1#1 a", "  2#1 b", "    3#1 c k=1", "  4#1 d", "2#1",
         "-", "-"],
    ),
    case("empty_script", "", []),
]

FUNCTIONALITY = [
    case(
        "delete_counts_the_subtree",
        ["new 0#0 a", "new 1#1 b", "new 2#1 c", "new 2#1 d", "new 1#1 e", "del 2#1", "count",
         "del 1#1", "count", "show 0#0"],
        ["1#1", "2#1", "3#1", "4#1", "5#1", "deleted 3", "3", "deleted 2", "1", "0#0 root"],
    ),
    case(
        "generations_count_per_id",
        ["new 0#0 x", "del 1#1", "new 0#0 x", "del 1#2", "new 0#0 x", "get 1#1 f",
         "get 1#2 f", "get 1#3 f", "get 1#4 f", "get 2#1 f"],
        ["1#1", "deleted 1", "1#2", "deleted 1", "1#3", "error StaleHandle",
         "error StaleHandle", "error NoField", "error UnknownHandle", "error UnknownHandle"],
    ),
    case(
        "root_fields",
        ['set 0#0 name "top"', "show 0#0", "parent 0#0", "children 0#0", "count"],
        ['0#0 root name="top"', "-", "-", "1"],
    ),
    case(
        "comments_blanks_and_tabs",
        "# a comment\n\n   new 0#0 x\nnew\t0#0\ty\n  # indented\n#new 0#0 z\ncount   \n",
        ["1#1", "2#1", "3"],
    ),
    case(
        "crlf_and_no_final_newline",
        "new 0#0 a\r\nnew 1#1 b\r\ncount",
        ["1#1", "2#1", "3"],
    ),
    case(
        "int_range_and_leading_zeros",
        ["new 0#0 n", "set 1#1 v 9223372036854775806", "add 1#1 v 1",
         "set 1#1 w -9223372036854775808", "get 1#1 w", "set 1#1 z -0", "get 1#1 z",
         "set 1#1 q 007", "get 1#1 q"],
        ["1#1", "9223372036854775807", "-9223372036854775808", "0", "7"],
    ),
    case(
        "strings",
        ["new 0#0 n", 'set 1#1 s "A-z_0.9"', 'get 1#1 s', 'set 1#1 e ""', 'set 1#1 s "B"',
         "show 1#1", "get 1#1 e"],
        ["1#1", '"A-z_0.9"', '1#1 n e="" s="B"', '""'],
    ),
    case(
        "leading_zeros_in_handles",
        ["new 0#0 a", "parent 001#01", "show 00#0"],
        ["1#1", "0#0", "0#0 root", "  1#1 a"],
    ),
]

ERRORS = [
    case(
        "type_mismatch_and_no_field",
        ["new 0#0 n", "set 1#1 v 1", 'set 1#1 v "x"', 'set 1#1 s "x"', "add 1#1 s 1",
         "add 1#1 nope 1", "get 1#1 nope", "get 1#1 v"],
        ["1#1", "error TypeMismatch", "error TypeMismatch", "error NoField", "error NoField",
         "1"],
    ),
    case(
        "overflow_leaves_the_field",
        ["new 0#0 n", "set 1#1 v 9223372036854775807", "add 1#1 v 1", "get 1#1 v",
         "set 1#1 m -9223372036854775808", "add 1#1 m -1", "add 1#1 m 9223372036854775807"],
        ["1#1", "error Overflow", "9223372036854775807", "error Overflow", "-1"],
    ),
    case("root_cannot_be_deleted", ["del 0#0", "count"], ["error RootNode", "1"]),
    case(
        "unknown_handles",
        ["new 5#1 x", "show 0#1", "new 0#0 x", "new 1#0 x", "new 1#2 x", "count"],
        ["error UnknownHandle", "error UnknownHandle", "1#1", "error UnknownHandle",
         "error UnknownHandle", "2"],
    ),
    case(
        "stale_parent",
        ["new 0#0 a", "del 1#1", "new 1#1 b", "del 1#1", "count"],
        ["1#1", "deleted 1", "error StaleHandle", "error StaleHandle", "1"],
    ),
    case("malformed_unknown_command", ["new 0#0 a", "frobnicate 1#1"],
         ["malformed line 2"], 1),
    case("malformed_arity", ["count", "new 0#0"], ["malformed line 2"], 1),
    case("malformed_handle", ["count", "", "show 1#x"], ["malformed line 3"], 1),
    case("malformed_name", ["new 0#0 Folder"], ["malformed line 1"], 1),
    case("malformed_long_name", ["new 0#0 " + "a" * 33], ["malformed line 1"], 1),
    case("malformed_float", ["new 0#0 a", "set 1#1 v 1.5"], ["malformed line 2"], 1),
    case("malformed_spaced_string", ['set 0#0 v "a b"'], ["malformed line 1"], 1),
    case("malformed_int_range", ["set 0#0 v 9223372036854775808"], ["malformed line 1"], 1),
    case("malformed_first_line_is_reported", ["count", "# fine", "bogus", "also bad"],
         ["malformed line 3"], 1),
    case("malformed_control_byte", "count\nnew 0#0 a\x01\n", ["malformed line 2"], 1),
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


@pytest.mark.error
def test_any_argument_is_a_usage_error(objgraph):
    returncode, stdout = objgraph("count\n", args=["--help"])
    assert stdout == ""
    assert returncode == 2
