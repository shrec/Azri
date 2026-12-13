"""objgraph: the reference solution of azri-objgraph, checkpoint 3.

It implements checkpoint_1.md to checkpoint_3.md with the Python standard library only: it
reads a command script on stdin, writes the results to stdout, and exits 0, 1 for a
malformed script, or 2 when it is given any argument.
"""

import heapq
import operator
import re
import sys

INT_MIN = -(1 << 63)
INT_MAX = (1 << 63) - 1
MAX_FOLLOW = 16
PRINTABLE = re.compile(rb"[\t\x20-\x7e]*")
HANDLE = re.compile(r"([0-9]{1,9})#([0-9]{1,9})")
NAME = re.compile(r"[a-z][a-z0-9_]{0,31}")
INT = re.compile(r"-?[0-9]{1,19}")
STRING = re.compile(r'"[A-Za-z0-9_.\-]*"')
COMPARE = {
    "=": operator.eq,
    "!=": operator.ne,
    "<": operator.lt,
    "<=": operator.le,
    ">": operator.gt,
    ">=": operator.ge,
}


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


def literal(token):
    """An int, a string or null: ("int", n), ("str", text without quotes), ("ref", None)."""
    if token == "null":
        return ("ref", None)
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
}


def parse(tokens):
    command, args = tokens[0], tokens[1:]
    if command in FIXED:
        forms = FIXED[command]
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
    raise Malformed


def parse_script(data):
    commands = []
    for number, line in enumerate(data.split(b"\n"), 1):
        if line.endswith(b"\r"):
            line = line[:-1]
        try:
            if PRINTABLE.fullmatch(line) is None:
                raise Malformed
            tokens = line.decode("ascii").split()
            if tokens and not tokens[0].startswith("#"):
                commands.append(parse(tokens))
        except Malformed:
            raise Malformed(number) from None
    return commands


# The graph.


class Node:
    __slots__ = ("id", "gen", "type", "parent", "children", "fields")

    def __init__(self, node_id, gen, node_type, parent):
        self.id = node_id
        self.gen = gen
        self.type = node_type
        self.parent = parent
        self.children = {}  # child id -> Node; a dict keeps the insertion (child) order
        self.fields = {}  # name -> (type, value); a ref's value is the target id or None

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
        self.given = {}  # id -> how many nodes have been given it
        self.free = []  # a heap of the free ids below next_id
        self.next_id = 1
        self.incoming = {}  # target id -> {(holder id, field): None}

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

    def unlink(self, target_id, holder_id, field):
        links = self.incoming[target_id]
        del links[(holder_id, field)]
        if not links:
            del self.incoming[target_id]

    def delete(self, top):
        """Deletes `top` and its subtree: (nodes deleted, ref fields cleared)."""
        doomed = preorder(top)
        del top.parent.children[top.id]
        for node in doomed:
            for field, (kind, target) in node.fields.items():
                if kind == "ref" and target is not None:
                    self.unlink(target, node.id, field)
        cleared = 0
        for node in doomed:
            for holder_id, field in self.incoming.pop(node.id, {}):
                self.nodes[holder_id].fields[field] = ("ref", None)
                cleared += 1
        for node in doomed:
            del self.nodes[node.id]
            heapq.heappush(self.free, node.id)
        return len(doomed), cleared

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

    def run(self, command, out):
        try:
            self.execute(command, out)
        except Failure as failure:
            out.append("error " + failure.kind)

    def execute(self, command, out):
        kind = command[0]
        if kind == "count":
            out.append(str(len(self.nodes)))
            return
        node = self.resolve(command[1])
        if kind == "new":
            out.append(self.create(node, command[2]).handle())
        elif kind == "del":
            if node is self.root:
                raise Failure("RootNode")
            out.append(deleted_text("deleted", *self.delete(node)))
        elif kind == "set":
            new = command[3]
            if new[0] == "at":
                new = ("ref", self.resolve(new[1]).id)
            self.set_field(node, command[2], new)
        elif kind == "get":
            out.append(self.text(self.field(node, command[2])))
        elif kind == "add":
            out.append(str(self.add(node, command[2], command[3])))
        elif kind == "show":
            self.show(node, out)
        elif kind == "children":
            out.append(" ".join(child.handle() for child in node.children.values()) or "-")
        elif kind == "parent":
            out.append("-" if node.parent is None else node.parent.handle())
        elif kind == "incoming":
            links = sorted(self.incoming.get(node.id, ()))
            out.append(" ".join(f"{self.nodes[h].handle()}.{f}" for h, f in links) or "-")
        elif kind == "follow":
            out.append(self.follow(node, command[2]).handle())
        elif kind == "move":
            self.move(node, self.resolve(command[2]))
        elif kind == "path":
            out.append(self.path(node))
        else:
            out.append(self.prune(node, command[2]))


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
        graph.run(command, out)
    sys.stdout.buffer.write("".join(line + "\n" for line in out).encode("ascii"))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
