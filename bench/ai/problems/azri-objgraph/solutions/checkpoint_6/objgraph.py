"""objgraph: the reference solution of azri-objgraph, checkpoint 6.

It implements checkpoint_1.md to checkpoint_6.md with the Python standard library only: it
reads a command script on stdin, writes the results to stdout, and exits 0, 1 for a
malformed script, or 2 when it is given any argument. Apart from `show`, `snapshot`,
`restore`, a `del` or `prune` of a large subtree and `unwatch` (linear in the watchers of
its node), every command costs about as much as its own result, as checkpoint_6.md
requires.
"""

import heapq
import operator
import re
import sys
from collections import deque

INT_MIN = -(1 << 63)
INT_MAX = (1 << 63) - 1
MAX_FOLLOW = 16
WATCH_LIMIT = 1000  # watcher commands run for one command of the script (checkpoint_5.md)
SCRIPT = re.compile(rb"[\t\n\x20-\x7e]*")  # a script without CR or other control bytes
PRINTABLE = re.compile(rb"[\t\x20-\x7e]*")
HANDLE = re.compile(r"([0-9]{1,9})#([0-9]{1,9})")
NAME = re.compile(r"[a-z][a-z0-9_]{0,31}")
INT = re.compile(r"-?[0-9]{1,19}")
NUMBER = re.compile(r"[0-9]{1,9}")
STRING = re.compile(r'"[A-Za-z0-9_.\-]*"')
COMPARE = {
    "=": operator.eq,
    "!=": operator.ne,
    "<": operator.lt,
    "<=": operator.le,
    ">": operator.gt,
    ">=": operator.ge,
}
NULL = ("ref", None)


class Malformed(Exception):
    """A line that is not a command; its args hold the line number once it is known."""


class Failure(Exception):
    """A failing command: `kind` is the Kind of its `error <Kind>` line."""

    def __init__(self, kind):
        super().__init__(kind)
        self.kind = kind


# Parsing: the whole script becomes a list of tuples (command, arguments...) before any
# command runs, so a malformed line stops the script before it has any output.


def handle(token):
    match = HANDLE.fullmatch(token)
    if match is None:
        raise Malformed
    return int(match.group(1)), int(match.group(2))


def name(token):
    if NAME.fullmatch(token) is None:
        raise Malformed
    return token


def integer(token):
    if INT.fullmatch(token) is None:
        raise Malformed
    number = int(token)
    if not INT_MIN <= number <= INT_MAX:
        raise Malformed
    return number


def watcher_id(token):
    if NUMBER.fullmatch(token) is None:
        raise Malformed
    return int(token)


def literal(token):
    """An int, a string or null: ("int", n), ("str", text without quotes), ("ref", None)."""
    if token == "null":
        return NULL
    if STRING.fullmatch(token) is not None:
        return ("str", token[1:-1])
    return ("int", integer(token))


def value(token):
    """A value of `set`. A reference keeps its handle until the command runs: ("at", h)."""
    if token.startswith("@"):
        return ("at", handle(token[1:]))
    return literal(token)


def predicate(tokens):
    if len(tokens) == 2 and tokens[0] in ("type", "has"):
        return (tokens[0], name(tokens[1]))
    if len(tokens) == 3 and tokens[1] in COMPARE:
        field, op, wanted = name(tokens[0]), tokens[1], literal(tokens[2])
        if wanted[0] == "ref" and op not in ("=", "!="):
            raise Malformed
        return ("compare", field, op, wanted)
    raise Malformed


FIXED = {
    "new": (handle, name),
    "del": (handle,),
    "set": (handle, name, value),
    "get": (handle, name),
    "add": (handle, name, integer),
    "show": (handle,),
    "children": (handle,),
    "parent": (handle,),
    "count": (),
    "incoming": (handle,),
    "move": (handle, handle),
    "path": (handle,),
    "snapshot": (name,),
    "restore": (name,),
    "drop": (name,),
    "snapshots": (),
    "unwatch": (watcher_id,),
    "watchers": (handle,),
    "stats": (),
}
COMMANDS = (*FIXED, "follow", "prune", "watch")
# The commands a watcher may run: those of checkpoints 1 to 3, and `stats` (checkpoint 6).
WATCHABLE = frozenset((
    "new", "del", "set", "get", "add", "show", "children", "parent", "count", "incoming",
    "follow", "move", "path", "prune", "stats",
))


def parse(tokens):
    command, args = tokens[0], tokens[1:]
    forms = FIXED.get(command)
    if forms is not None:
        if len(args) != len(forms):
            raise Malformed
        return (command, *[form(arg) for form, arg in zip(forms, args)])
    if command == "follow":
        if not 2 <= len(args) <= 1 + MAX_FOLLOW:
            raise Malformed
        return (command, handle(args[0]), [name(arg) for arg in args[1:]])
    if command == "prune":
        if len(args) < 2 or args[1] != "where":
            raise Malformed
        return (command, handle(args[0]), predicate(args[2:]))
    if command == "watch":
        if len(args) < 2 or args[1] not in WATCHABLE:
            raise Malformed
        return (command, handle(args[0]), parse(args[1:]))
    raise Malformed


def script_lines(data):
    """The lines of the script as text, None for a line with a byte that is not allowed."""
    if SCRIPT.fullmatch(data) is not None:
        return data.decode("ascii").split("\n")
    lines = []
    for line in data.split(b"\n"):
        if line.endswith(b"\r"):
            line = line[:-1]
        lines.append(None if PRINTABLE.fullmatch(line) is None else line.decode("ascii"))
    return lines


def parse_script(data):
    commands = []
    for number, line in enumerate(script_lines(data), 1):
        try:
            if line is None:
                raise Malformed
            tokens = line.split()
            if tokens and not tokens[0].startswith("#"):
                commands.append(parse(tokens))
        except Malformed:
            raise Malformed(number) from None
    return commands


# The graph.


class Node:
    __slots__ = ("id", "gen", "type", "parent", "children", "fields", "watchers")

    def __init__(self, node_id, gen, node_type, parent):
        self.id = node_id
        self.gen = gen
        self.type = node_type
        self.parent = parent
        self.children = {}  # child id -> Node; a dict keeps the insertion (child) order
        self.fields = {}  # name -> (type, value); a ref's value is the target id or None
        self.watchers = ()  # the ids of its watchers in increasing order, a list once set

    def handle(self):
        return f"{self.id}#{self.gen}"


def preorder(top):
    """The subtree of `top` in pre-order, without recursion: a tree may be deep."""
    order = []
    stack = [top]
    while stack:
        node = stack.pop()
        order.append(node)
        stack.extend(reversed(node.children.values()))
    return order


def matches(node, test):
    if test[0] == "type":
        return node.type == test[1]
    if test[0] == "has":
        return test[1] in node.fields
    _, field, op, (kind, wanted) = test
    current = node.fields.get(field)
    if current is None or current[0] != kind:
        return False
    if kind == "ref":
        return (current[1] is None) == (op == "=")
    return COMPARE[op](current[1], wanted)


def deleted_text(head, count, cleared):
    text = f"{head} {count}"
    return text if cleared == 0 else f"{text} cleared {cleared}"


class Graph:
    def __init__(self):
        self.root = Node(0, 0, "root", None)
        self.nodes = {0: self.root}  # live nodes by id
        self.given = {}  # id -> how many nodes have been given it; never restored
        self.free = []  # a heap of the free ids below next_id
        self.next_id = 1
        self.incoming = {}  # target id -> {(holder id, field): None}
        self.refs = 0  # the ref fields of live nodes that are not null
        self.watchers = {}  # watcher id -> (its node, its command)
        self.next_watcher = 1  # never restored
        self.queue = deque()  # the ids of the watchers waiting to run, in order
        self.waiting = set()  # the same ids, for the test "already waiting"
        self.snapshots = {}  # name -> what take() returned
        self.handlers = {command: getattr(self, "do_" + command) for command in COMMANDS}

    def resolve(self, ref):
        node_id, gen = ref
        node = self.nodes.get(node_id)
        if node is not None and node.gen == gen:
            return node
        if node_id != 0 and 1 <= gen <= self.given.get(node_id, 0):
            raise Failure("StaleHandle")
        raise Failure("UnknownHandle")

    def create(self, parent, node_type):
        if self.free:
            node_id = heapq.heappop(self.free)
        else:
            node_id = self.next_id
            self.next_id += 1
        gen = self.given.get(node_id, 0) + 1
        self.given[node_id] = gen
        node = Node(node_id, gen, node_type, parent)
        parent.children[node_id] = node
        self.nodes[node_id] = node
        return node

    def link(self, target_id, holder_id, field):
        self.incoming.setdefault(target_id, {})[(holder_id, field)] = None
        self.refs += 1

    def unlink(self, target_id, holder_id, field):
        links = self.incoming[target_id]
        del links[(holder_id, field)]
        if not links:
            del self.incoming[target_id]
        self.refs -= 1

    def changed(self, node):
        """Queues the node's watchers that are not waiting yet (checkpoint_5.md)."""
        for watcher in node.watchers:
            if watcher not in self.waiting:
                self.waiting.add(watcher)
                self.queue.append(watcher)

    def delete(self, top):
        """Deletes `top` and its subtree: (nodes deleted, ref fields cleared). The nodes whose
        ref fields became null change afterwards, in increasing id order."""
        doomed = preorder(top)
        del top.parent.children[top.id]
        nodes, incoming = self.nodes, self.incoming
        for node in doomed:
            for field, (kind, target) in node.fields.items():
                if kind == "ref" and target is not None:
                    self.unlink(target, node.id, field)
        holders = []
        for node in doomed:
            links = incoming.pop(node.id, None)
            if links:
                for holder_id, field in links:
                    nodes[holder_id].fields[field] = NULL
                    holders.append(holder_id)
        self.refs -= len(holders)
        for node in doomed:
            del nodes[node.id]
            heapq.heappush(self.free, node.id)
            for watcher in node.watchers:
                del self.watchers[watcher]
        if self.watchers:
            for holder_id in sorted(set(holders)):
                holder = nodes[holder_id]
                if holder.watchers:
                    self.changed(holder)
        return len(doomed), len(holders)

    def field(self, node, field):
        current = node.fields.get(field)
        if current is None:
            raise Failure("NoField")
        return current

    def set_field(self, node, field, new):
        old = node.fields.get(field)
        if old is not None and old[0] != new[0]:
            raise Failure("TypeMismatch")
        if old is not None and old[0] == "ref" and old[1] is not None:
            self.unlink(old[1], node.id, field)
        if new[0] == "ref" and new[1] is not None:
            self.link(new[1], node.id, field)
        node.fields[field] = new

    def add(self, node, field, delta):
        kind, current = self.field(node, field)
        if kind != "int":
            raise Failure("TypeMismatch")
        total = current + delta
        if not INT_MIN <= total <= INT_MAX:
            raise Failure("Overflow")
        node.fields[field] = ("int", total)
        return total

    def text(self, current):
        kind, payload = current
        if kind == "int":
            return str(payload)
        if kind == "str":
            return f'"{payload}"'
        return "null" if payload is None else "@" + self.nodes[payload].handle()

    def show(self, top, out):
        stack = [(top, 0)]
        while stack:
            node, depth = stack.pop()
            fields = "".join(
                f" {field}={self.text(node.fields[field])}" for field in sorted(node.fields)
            )
            out.append(f"{'  ' * depth}{node.handle()} {node.type}{fields}")
            stack.extend((child, depth + 1) for child in reversed(node.children.values()))

    def follow(self, node, fields):
        for field in fields:
            kind, target = self.field(node, field)
            if kind != "ref":
                raise Failure("TypeMismatch")
            if target is None:
                raise Failure("NullRef")
            node = self.nodes[target]
        return node

    def move(self, node, parent):
        if node is self.root:
            raise Failure("RootNode")
        ancestor = parent
        while ancestor is not None:
            if ancestor is node:
                raise Failure("Cycle")
            ancestor = ancestor.parent
        del node.parent.children[node.id]
        parent.children[node.id] = node
        node.parent = parent

    def path(self, node):
        steps = []
        while node is not None:
            steps.append(node.handle())
            node = node.parent
        return "/".join(reversed(steps))

    def prune(self, top, test):
        """Deletes matching nodes during a pre-order walk below `top` (checkpoint_3.md)."""
        matched = deleted = cleared = 0
        stack = list(reversed(top.children.values()))
        while stack:
            node = stack.pop()
            if matches(node, test):
                count, nulled = self.delete(node)
                matched, deleted, cleared = matched + 1, deleted + count, cleared + nulled
            else:
                stack.extend(reversed(node.children.values()))
        return deleted_text(f"pruned {matched} deleted", deleted, cleared)

    # Snapshots (checkpoint_4.md): a snapshot shares nothing mutable with the graph, so a
    # change of either never reaches the other. Field values are immutable tuples.

    def take(self):
        rows = [
            (node.id, node.gen, node.type, tuple(node.children), node.fields.copy())
            for node in self.nodes.values()
        ]
        incoming = {target: links.copy() for target, links in self.incoming.items()}
        watchers = {key: (node.id, command) for key, (node, command) in self.watchers.items()}
        return rows, incoming, self.refs, watchers

    def bring_back(self, saved):
        """Replaces the graph with a copy of `saved`; returns the number of its nodes. The
        id counts and the next watcher id stay: they never decrease."""
        rows, incoming, refs, watchers = saved
        nodes = {}
        for node_id, gen, node_type, _, fields in rows:
            node = Node(node_id, gen, node_type, None)
            node.fields = fields.copy()
            nodes[node_id] = node
        for node_id, _, _, child_ids, _ in rows:
            if child_ids:
                node = nodes[node_id]
                children = node.children
                for child_id in child_ids:
                    child = nodes[child_id]
                    child.parent = node
                    children[child_id] = child
        self.watchers = {}
        for key in sorted(watchers):
            node_id, command = watchers[key]
            node = nodes[node_id]
            self.watchers[key] = (node, command)
            if node.watchers:
                node.watchers.append(key)
            else:
                node.watchers = [key]
        self.root = nodes[0]
        self.nodes = nodes
        self.incoming = {target: links.copy() for target, links in incoming.items()}
        self.refs = refs
        self.free = [node_id for node_id in range(1, self.next_id) if node_id not in nodes]
        return len(rows)

    # Running commands.

    def run(self, command, out):
        try:
            self.handlers[command[0]](command, out)
        except Failure as failure:
            out.append("error " + failure.kind)

    def run_top(self, command, out):
        """Runs a command of the script, then the watchers it queued (checkpoint_5.md)."""
        self.run(command, out)
        queue, waiting = self.queue, self.waiting
        runs = 0
        while queue:
            key = queue.popleft()
            waiting.discard(key)
            entry = self.watchers.get(key)
            if entry is None:
                continue  # removed with its node: dropped without output
            if runs == WATCH_LIMIT:
                out.append("error WatchLimit")
                queue.clear()
                waiting.clear()
                return
            runs += 1
            lines = []
            self.run(entry[1], lines)
            prefix = f"[{key}] "
            out.extend([prefix + line for line in lines])

    def do_new(self, command, out):
        out.append(self.create(self.resolve(command[1]), command[2]).handle())

    def do_del(self, command, out):
        node = self.resolve(command[1])
        if node is self.root:
            raise Failure("RootNode")
        out.append(deleted_text("deleted", *self.delete(node)))

    def do_set(self, command, out):
        node = self.resolve(command[1])
        new = command[3]
        if new[0] == "at":
            new = ("ref", self.resolve(new[1]).id)
        self.set_field(node, command[2], new)
        if node.watchers:
            self.changed(node)

    def do_get(self, command, out):
        node = self.resolve(command[1])
        out.append(self.text(self.field(node, command[2])))

    def do_add(self, command, out):
        node = self.resolve(command[1])
        out.append(str(self.add(node, command[2], command[3])))
        if node.watchers:
            self.changed(node)

    def do_show(self, command, out):
        self.show(self.resolve(command[1]), out)

    def do_children(self, command, out):
        node = self.resolve(command[1])
        out.append(" ".join(child.handle() for child in node.children.values()) or "-")

    def do_parent(self, command, out):
        node = self.resolve(command[1])
        out.append("-" if node.parent is None else node.parent.handle())

    def do_count(self, command, out):
        out.append(str(len(self.nodes)))

    def do_incoming(self, command, out):
        node = self.resolve(command[1])
        links = sorted(self.incoming.get(node.id, ()))
        out.append(" ".join(f"{self.nodes[h].handle()}.{f}" for h, f in links) or "-")

    def do_follow(self, command, out):
        out.append(self.follow(self.resolve(command[1]), command[2]).handle())

    def do_move(self, command, out):
        node = self.resolve(command[1])
        self.move(node, self.resolve(command[2]))

    def do_path(self, command, out):
        out.append(self.path(self.resolve(command[1])))

    def do_prune(self, command, out):
        out.append(self.prune(self.resolve(command[1]), command[2]))

    def do_snapshot(self, command, out):
        self.snapshots[command[1]] = self.take()
        out.append(f"saved {command[1]} {len(self.nodes)}")

    def do_restore(self, command, out):
        saved = self.snapshots.get(command[1])
        if saved is None:
            raise Failure("NoSnapshot")
        out.append(f"restored {command[1]} {self.bring_back(saved)}")

    def do_drop(self, command, out):
        if self.snapshots.pop(command[1], None) is None:
            raise Failure("NoSnapshot")

    def do_snapshots(self, command, out):
        out.append(" ".join(sorted(self.snapshots)) or "-")

    def do_watch(self, command, out):
        node = self.resolve(command[1])
        key = self.next_watcher
        self.next_watcher += 1
        self.watchers[key] = (node, command[2])
        if node.watchers:
            node.watchers.append(key)
        else:
            node.watchers = [key]
        out.append(f"watcher {key}")

    def do_unwatch(self, command, out):
        entry = self.watchers.pop(command[1], None)
        if entry is None:
            raise Failure("NoWatcher")
        entry[0].watchers.remove(command[1])

    def do_watchers(self, command, out):
        node = self.resolve(command[1])
        out.append(" ".join(map(str, node.watchers)) or "-")

    def do_stats(self, command, out):
        out.append(
            f"nodes {len(self.nodes)} refs {self.refs} watchers {len(self.watchers)}"
            f" snapshots {len(self.snapshots)}"
        )


def main(argv):
    if len(argv) > 1:
        sys.stderr.write("usage: objgraph < script (objgraph takes no arguments)\n")
        return 2
    try:
        commands = parse_script(sys.stdin.buffer.read())
    except Malformed as error:
        sys.stdout.buffer.write(f"malformed line {error.args[0]}\n".encode("ascii"))
        return 1
    graph = Graph()
    out = []
    for command in commands:
        graph.run_top(command, out)
    if out:
        sys.stdout.buffer.write(("\n".join(out) + "\n").encode("ascii"))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
