"""Tests of azri-objgraph checkpoint 5 (checkpoint_5.md): watchers whose commands run after
each command of the script and may delete nodes, the watched node and the nodes of other
watchers included; the queue order, the "already waiting" rule and the WatchLimit.

Each case is a script, the expected stdout and the expected exit code. Every expected output
was derived by hand from checkpoint_1.md to checkpoint_5.md.
"""

import pytest


def case(name, script, expected, code=0):
    """`script` is a list of lines (each gets an LF) or the exact text; `expected` a list."""
    text = script if isinstance(script, str) else "".join(line + "\n" for line in script)
    return pytest.param(text, "".join(line + "\n" for line in expected), code, id=name)


CORE = [
    case(
        "spec_example",
        ["new 0#0 a", "new 0#0 b", "watch 1#1 del 2#1", "watch 1#1 count", "watch 2#1 count",
         "set 2#1 v 1", "set 1#1 v 1", "watchers 1#1", "watchers 2#1"],
        ["1#1", "2#1", "watcher 1", "watcher 2", "watcher 3", "[3] 3", "[1] deleted 1",
         "[2] 2", "1 2", "error StaleHandle"],
    ),
    case(
        "a_watcher_deletes_its_own_node",
        ["new 0#0 a", "watch 1#1 del 1#1", "watch 1#1 count", "set 1#1 v 1", "watchers 0#0",
         "unwatch 1", "unwatch 2", "count"],
        ["1#1", "watcher 1", "watcher 2", "[1] deleted 1", "-", "error NoWatcher",
         "error NoWatcher", "1"],
    ),
    case(
        "a_watcher_deletes_the_node_of_a_waiting_watcher",
        ["new 0#0 a", "new 0#0 b", "new 0#0 t", "set 2#1 r @3#1", "set 1#1 r @3#1",
         "watch 2#1 count", "watch 1#1 del 2#1", "del 3#1", "count", "watchers 1#1"],
        ["1#1", "2#1", "3#1", "watcher 1", "watcher 2", "deleted 1 cleared 2",
         "[2] deleted 1", "2", "2"],
    ),
    case(
        "a_chain_of_watchers",
        ["new 0#0 a", "new 0#0 b", "new 0#0 c", "set 2#1 n 0", "set 3#1 n 0",
         "watch 1#1 add 2#1 n 1", "watch 2#1 add 3#1 n 10", "watch 3#1 get 3#1 n",
         "set 1#1 go 1", "add 1#1 go 1"],
        ["1#1", "2#1", "3#1", "watcher 1", "watcher 2", "watcher 3", "[1] 1", "[2] 10",
         "[3] 10", "2", "[1] 2", "[2] 20", "[3] 20"],
    ),
    case(
        "the_queue_is_first_in_first_out",
        ["new 0#0 a", "new 0#0 b", "watch 1#1 set 2#1 v 1", "watch 1#1 count",
         "watch 2#1 get 2#1 v", "set 1#1 v 0"],
        ["1#1", "2#1", "watcher 1", "watcher 2", "watcher 3", "[2] 3", "[3] 1"],
    ),
    case(
        "a_waiting_watcher_is_queued_once",
        ["new 0#0 a", "new 0#0 b", "watch 1#1 set 2#1 v 1", "watch 1#1 set 2#1 v 2",
         "watch 2#1 get 2#1 v", "set 1#1 v 0"],
        ["1#1", "2#1", "watcher 1", "watcher 2", "watcher 3", "[3] 2"],
    ),
]

FUNCTIONALITY = [
    case(
        "what_is_a_change",
        ["new 0#0 a", "set 1#1 v 1", 'set 1#1 s "x"', "watch 1#1 get 1#1 v", "new 1#1 k",
         "del 2#1", "new 1#1 k", "move 2#2 0#0", 'set 1#1 v "y"', "add 1#1 s 1",
         "add 1#1 v 9223372036854775807", "set 1#1 v 1", "add 1#1 v 0", "add 1#1 v 2",
         'set 1#1 s "x"'],
        ["1#1", "watcher 1", "2#1", "deleted 1", "2#2", "error TypeMismatch",
         "error TypeMismatch", "error Overflow", "[1] 1", "1", "[1] 1", "3", "[1] 3",
         "[1] 3"],
    ),
    case(
        "a_cleared_reference_is_a_change",
        ["new 0#0 a", "new 0#0 b", "set 1#1 r @2#1", "set 1#1 q @2#1", "watch 1#1 get 1#1 r",
         "watch 2#1 count", "del 2#1"],
        ["1#1", "2#1", "watcher 1", "watcher 2", "deleted 1 cleared 2", "[1] null"],
    ),
    case(
        "a_deletion_queues_a_waiting_watcher_once",
        ["new 0#0 a", "new 0#0 b", "new 0#0 t", "set 2#1 r @3#1", "set 1#1 r @3#1",
         "set 2#1 v 0", "watch 1#1 set 2#1 v 1", "watch 2#1 get 2#1 v", "del 3#1"],
        ["1#1", "2#1", "3#1", "watcher 1", "watcher 2", "deleted 1 cleared 2", "[2] 1"],
    ),
    case(
        "prune_changes_nodes_in_the_order_of_its_walk",
        ["new 0#0 l", "new 1#1 x", "new 1#1 x", "new 0#0 h", "new 0#0 g", "set 5#1 r @2#1",
         "set 4#1 r @3#1", "watch 4#1 get 4#1 r", "watch 5#1 get 5#1 r",
         "prune 1#1 where type x"],
        ["1#1", "2#1", "3#1", "4#1", "5#1", "watcher 1", "watcher 2",
         "pruned 2 deleted 2 cleared 2", "[2] null", "[1] null"],
    ),
    case(
        "prune_deletes_a_node_whose_watcher_waits",
        ["new 0#0 l", "new 1#1 x", "new 1#1 y", "set 2#1 r null", "set 3#1 r @2#1",
         "watch 3#1 count", "prune 1#1 where r = null", "count"],
        ["1#1", "2#1", "3#1", "watcher 1", "pruned 2 deleted 2 cleared 1", "2"],
    ),
    case(
        "every_line_of_a_watcher_is_prefixed",
        ["new 0#0 a", "new 1#1 b", "watch 1#1 show 1#1", "watch 1#1 get 2#1 v",
         "watch 1#1 new 9#1 x", "watch 1#1 new 1#1 c", "set 1#1 v 1"],
        ["1#1", "2#1", "watcher 1", "watcher 2", "watcher 3", "watcher 4", "[1] 1#1 a v=1",
         "[1]   2#1 b", "[2] error NoField", "[3] error UnknownHandle", "[4] 3#1"],
    ),
    case(
        "watchers_across_a_restore",
        ["new 0#0 a", "new 0#0 b", "watch 1#1 get 1#1 v", "snapshot s", "unwatch 1",
         "watch 2#1 count", "restore s", "watchers 1#1", "watchers 2#1", "watch 2#1 count",
         "set 1#1 v 7", "unwatch 2", "del 1#1", "restore s", "watchers 1#1"],
        ["1#1", "2#1", "watcher 1", "saved s 3", "watcher 2", "restored s 3", "1", "-",
         "watcher 3", "[1] 7", "error NoWatcher", "deleted 1", "restored s 3", "1"],
    ),
    case(
        "a_watcher_on_the_root",
        ["watch 0#0 count", "set 0#0 v 1", "new 0#0 a", "watchers 0#0"],
        ["watcher 1", "[1] 1", "1#1", "1"],
    ),
]

ERRORS = [
    case(
        "no_watcher",
        ["new 0#0 a", "unwatch 1", "watch 1#1 count", "unwatch 0", "unwatch 000000001",
         "unwatch 1", "watchers 1#1", "set 1#1 v 1"],
        ["1#1", "error NoWatcher", "watcher 1", "error NoWatcher", "error NoWatcher", "-"],
    ),
    case(
        "watch_with_bad_handles",
        ["watch 5#1 count", "new 0#0 a", "del 1#1", "watch 1#1 count", "watchers 1#1",
         "watch 0#0 count"],
        ["error UnknownHandle", "1#1", "deleted 1", "error StaleHandle", "error StaleHandle",
         "watcher 1"],
    ),
    case(
        "watch_limit_of_a_watcher_that_wakes_itself",
        ["new 0#0 a", "set 1#1 n 0", "watch 1#1 add 1#1 n 1", "set 1#1 n 0", "get 1#1 n",
         "count"],
        ["1#1", "watcher 1"] + [f"[1] {k}" for k in range(1, 1001)]
        + ["error WatchLimit", "1000", "2"],
    ),
    case(
        "watch_limit_of_two_watchers_that_wake_each_other",
        ["new 0#0 a", "new 0#0 b", "watch 1#1 set 2#1 v 1", "watch 2#1 set 1#1 v 1",
         "set 1#1 v 0", "set 2#1 v 0", "get 1#1 v", "get 2#1 v"],
        ["1#1", "2#1", "watcher 1", "watcher 2", "error WatchLimit", "error WatchLimit", "1",
         "1"],
    ),
    case("malformed_watch_without_command", ["watch 0#0"], ["malformed line 1"], 1),
    case("malformed_watch_of_an_unknown_command", ["count", "watch 0#0 frobnicate"],
         ["malformed line 2"], 1),
    case("malformed_watched_arity", ["new 0#0 a", "watch 1#1 del"], ["malformed line 2"], 1),
    case("malformed_watched_argument", ["watch 0#0 set 0#0 v 1.5"], ["malformed line 1"], 1),
    case("malformed_watch_of_watch", ["watch 0#0 watch 0#0 count"], ["malformed line 1"], 1),
    case("malformed_watch_of_unwatch", ["watch 0#0 unwatch 1"], ["malformed line 1"], 1),
    case("malformed_watch_of_watchers", ["watch 0#0 watchers 0#0"], ["malformed line 1"], 1),
    case("malformed_watch_of_snapshot", ["watch 0#0 snapshot s"], ["malformed line 1"], 1),
    case("malformed_watch_of_restore", ["watch 0#0 restore s"], ["malformed line 1"], 1),
    case("malformed_watch_of_a_comment", ["watch 0#0 #count"], ["malformed line 1"], 1),
    case("malformed_watch_handle", ["watch x count"], ["malformed line 1"], 1),
    case("malformed_unwatch_handle", ["unwatch 1#1"], ["malformed line 1"], 1),
    case("malformed_unwatch_ten_digits", ["unwatch 1234567890"], ["malformed line 1"], 1),
    case("malformed_unwatch_negative", ["unwatch -1"], ["malformed line 1"], 1),
    case("malformed_unwatch_without_id", ["unwatch"], ["malformed line 1"], 1),
    case("malformed_watchers_without_node", ["watchers"], ["malformed line 1"], 1),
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
