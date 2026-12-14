"""objgraph: the start program of the brownfield suite azri-objgraph-bf.

It implements checkpoint_1.md to checkpoint_3.md of azri-objgraph with the Python standard
library only: it reads a command script on stdin, writes the results to stdout, and exits 0,
1 for a malformed script, or 2 when it is given any argument.

Nodes are objects. A node's parent, its children and the targets of its ref fields are the
Node objects themselves, and each node keeps the (holder, field) pairs of the ref fields that
point at it, so deleting it can set those fields to null. Handles resolve through a dict
id -> Node and the generation check.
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
    """The tokens after `prune <node> where`; their number tells the forms apart."""
    if len(tokens) == 2 and tokens[0] in ("type", "has"):
        return (tokens[0], name(tokens[1]))
    if len(tokens) == 3 and tokens[1] in COMPARE:
        field, op, wanted = name(tokens[0]), tokens[1], literal(tokens[2])
        if wanted[0] == "ref" and op not in ("=", "!="):
            raise Malformed
        return ("compare", field, op, wanted)
    raise Malformed


# The argument forms of the commands with a fixed number of arguments.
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
    """Lines end at LF; one CR at the end of a line is dropped; every line is counted."""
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
    __slots__ = ("id", "gen", "type", "parent", "children", "fields", "incoming")

    def __init__(self, node_id, gen, node_type, parent):
        self.id = node_id
        self.gen = gen
        self.type = node_type
        self.parent = parent  # the parent Node; None for the root
        self.children = []  # the child Nodes, in child order
        self.fields = {}  # name -> (kind, value); a ref's value is the target Node or None
        self.incoming = set()  # (holder Node, field name) of the ref fields that point here

    def handle(self):
        return f"{self.id}#{self.gen}"


def preorder(top):
    """The subtree of `top` in pre-order, without recursion: a tree may be deep."""
    order = []
    stack = [top]
    while stack:
        node = stack.pop()
        order.append(node)
        stack.extend(reversed(node.children))
    return order


def matches(node, test):
    """Whether `node`, with its fields as they are now, matches a `prune` predicate."""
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
    line = f"{head} {count}"
    return line if cleared == 0 else f"{line} cleared {cleared}"


def text(current):
    kind, payload = current
    if kind == "int":
        return str(payload)
    if kind == "str":
        return f'"{payload}"'
    return "null" if payload is None else "@" + payload.handle()


def link(holder, field, target):
    """Records at `target` (when not None) that the field `field` of `holder` points at it."""
    if target is not None:
        target.incoming.add((holder, field))


def unlink(holder, field, target):
    if target is not None:
        target.incoming.discard((holder, field))


def field_of(node, field):
    current = node.fields.get(field)
    if current is None:
        raise Failure("NoField")
    return current


def set_field(node, field, new):
    old = node.fields.get(field)
    if old is not None and old[0] != new[0]:
        raise Failure("TypeMismatch")
    if old is not None and old[0] == "ref":
        unlink(node, field, old[1])
    if new[0] == "ref":
        link(node, field, new[1])
    node.fields[field] = new


def add(node, field, delta):
    kind, current = field_of(node, field)
    if kind != "int":
        raise Failure("TypeMismatch")
    total = current + delta
    if not INT_MIN <= total <= INT_MAX:
        raise Failure("Overflow")
    node.fields[field] = ("int", total)
    return total


def show(top, out):
    """The subtree of `top` in pre-order, two spaces of indent per level below `top`."""
    stack = [(top, 0)]
    while stack:
        node, depth = stack.pop()
        fields = "".join(f" {field}={text(node.fields[field])}" for field in sorted(node.fields))
        out.append(f"{'  ' * depth}{node.handle()} {node.type}{fields}")
        stack.extend((child, depth + 1) for child in reversed(node.children))


def follow(node, fields):
    """Walks the ref fields from `node` and returns the last node reached."""
    for field in fields:
        kind, target = field_of(node, field)
        if kind != "ref":
            raise Failure("TypeMismatch")
        if target is None:
            raise Failure("NullRef")
        node = target
    return node


def incoming_text(node):
    links = sorted(node.incoming, key=lambda link_: (link_[0].id, link_[1]))
    return " ".join(f"{holder.handle()}.{field}" for holder, field in links) or "-"


def path(node):
    steps = []
    while node is not None:
        steps.append(node.handle())
        node = node.parent
    return "/".join(reversed(steps))


class Graph:
    def __init__(self):
        self.root = Node(0, 0, "root", None)
        self.nodes = {0: self.root}  # the live nodes by id
        self.given = {}  # id -> how many nodes have been given it
        self.free = []  # a heap of the free ids below next_id
        self.next_id = 1

    def resolve(self, ref):
        node_id, gen = ref
        node = self.nodes.get(node_id)
        if node is not None and node.gen == gen:
            return node
        if node_id != 0 and 1 <= gen <= self.given.get(node_id, 0):
            raise Failure("StaleHandle")
        raise Failure("UnknownHandle")

    def create(self, parent, node_type):
        """A new node gets the smallest positive id that no live node has."""
        if self.free:
            node_id = heapq.heappop(self.free)
        else:
            node_id = self.next_id
            self.next_id += 1
        gen = self.given.get(node_id, 0) + 1
        self.given[node_id] = gen
        node = Node(node_id, gen, node_type, parent)
        parent.children.append(node)
        self.nodes[node_id] = node
        return node

    def delete(self, top):
        """Deletes `top` and its subtree: (nodes deleted, ref fields cleared).

        The refs the doomed nodes hold are removed first, so only the ref fields of the
        remaining nodes are set to null and counted.
        """
        doomed = preorder(top)
        top.parent.children.remove(top)
        for node in doomed:
            for field, (kind, target) in node.fields.items():
                if kind == "ref":
                    unlink(node, field, target)
        cleared = 0
        for node in doomed:
            for holder, field in node.incoming:
                holder.fields[field] = ("ref", None)
                cleared += 1
            node.incoming.clear()
        for node in doomed:
            del self.nodes[node.id]
            heapq.heappush(self.free, node.id)
        return len(doomed), cleared

    def move(self, node, parent):
        if node is self.root:
            raise Failure("RootNode")
        ancestor = parent
        while ancestor is not None:
            if ancestor is node:
                raise Failure("Cycle")
            ancestor = ancestor.parent
        node.parent.children.remove(node)
        parent.children.append(node)
        node.parent = parent

    def prune(self, top, test):
        """Deletes matching nodes during a pre-order walk below `top` (checkpoint_3.md).

        Only the children of a node that did not match are pushed, so no node on the stack
        is ever in a deleted subtree.
        """
        matched = deleted = cleared = 0
        stack = list(reversed(top.children))
        while stack:
            node = stack.pop()
            if matches(node, test):
                count, nulled = self.delete(node)
                matched, deleted, cleared = matched + 1, deleted + count, cleared + nulled
            else:
                stack.extend(reversed(node.children))
        return deleted_text(f"pruned {matched} deleted", deleted, cleared)

    def run(self, command, out):
        """Runs one command; a failing command writes its error line and changes nothing."""
        try:
            self.execute(command, out)
        except Failure as failure:
            out.append("error " + failure.kind)

    def execute(self, command, out):
        """The handle arguments are resolved first, left to right, then each command makes
        its own checks before it changes anything."""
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
                new = ("ref", self.resolve(new[1]))
            set_field(node, command[2], new)
        elif kind == "get":
            out.append(text(field_of(node, command[2])))
        elif kind == "add":
            out.append(str(add(node, command[2], command[3])))
        elif kind == "show":
            show(node, out)
        elif kind == "children":
            out.append(" ".join(child.handle() for child in node.children) or "-")
        elif kind == "parent":
            out.append("-" if node.parent is None else node.parent.handle())
        elif kind == "incoming":
            out.append(incoming_text(node))
        elif kind == "follow":
            out.append(follow(node, command[2]).handle())
        elif kind == "move":
            self.move(node, self.resolve(command[2]))
        elif kind == "path":
            out.append(path(node))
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
