"""gen_model: the limits, the random numbers and the shadow model of gen.py.

See bench/ai/README.md, section "Probe".

gen.py builds the probe scripts; this module holds what it builds them with:
- the limits and the token pools of a script (MAX_LINES, MAX_LIVE, TYPES, FIELDS, ...);
- Rng, splitmix64, the only source of numbers, so a seed gives the same script on every OS
  and on Python 3.10 and later;
- Model, the shadow graph of checkpoint_1.md .. checkpoint_6.md (ids, generations, tree,
  fields, snapshots, watchers) that steers the handles a script picks. It prints nothing.

Nothing here iterates a set or depends on hash order.
"""

import operator

MAX_LINES = 300
MAX_LIVE = 60
WATCH_LIMIT = 1000  # watcher commands per top-level command (checkpoint_5.md)
# The model's watcher runs per script. Past it every watcher is removed and no new one is
# registered, so watcher loops cannot make a case slow.
WATCH_RUN_BUDGET = 5000
MAX_WATCHERS = 8  # registered at once, for the random `watch` commands
INT_MIN = -(1 << 63)
INT_MAX = (1 << 63) - 1
MASK = (1 << 64) - 1
ROOT = "0#0"

# The commands each part adds (checkpoint_<k>.md, section "Commands" or "New commands").
PART_COMMANDS = (
    ("new", "del", "set", "get", "add", "show", "children", "parent", "count"),
    ("incoming", "follow"),
    ("move", "path", "prune"),
    ("snapshot", "restore", "drop", "snapshots"),
    ("watch", "unwatch", "watchers"),
    ("stats",),
)
TYPES = ("a", "b", "item", "list", "dir")
FIELDS = ("f", "g", "next", "peer", "v", "n", "up")
STRINGS = ('""', '"x"', '"a.b"', '"Z-9"', '"_x_"')
INTS = ("0", "1", "-1", "7", "42", "-100", "9223372036854775807", "-9223372036854775808",
        "4611686018427387904")
SMALL_INTS = ("1", "-1", "5", "100")
OPS = ("=", "!=", "<", "<=", ">", ">=")
SNAPSHOT_NAMES = ("s", "t", "base")
COMPARE = {
    "=": operator.eq,
    "!=": operator.ne,
    "<": operator.lt,
    "<=": operator.le,
    ">": operator.gt,
    ">=": operator.ge,
}


def parse_handle(text):
    node_id, gen = text.split("#")
    return int(node_id), int(gen)


def parse_value(token):
    """("int", n), ("str", the token with its quotes), ("ref", None) or ("at", handle)."""
    if token.startswith("@"):
        return ("at", token[1:])
    if token == "null":
        return ("ref", None)
    if token.startswith('"'):
        return ("str", token)
    return ("int", int(token))


class Rng:
    """splitmix64: the same numbers for a seed on every platform and Python version."""

    def __init__(self, seed):
        self.state = seed & MASK

    def next(self):
        self.state = (self.state + 0x9E3779B97F4A7C15) & MASK
        value = self.state
        value = ((value ^ (value >> 30)) * 0xBF58476D1CE4E5B9) & MASK
        value = ((value ^ (value >> 27)) * 0x94D049BB133111EB) & MASK
        return value ^ (value >> 31)

    def below(self, bound):
        """A uniform integer in 0..bound-1 (bound >= 1), by rejection."""
        limit = (MASK + 1) - (MASK + 1) % bound
        while True:
            value = self.next()
            if value < limit:
                return value % bound

    def chance(self, percent):
        return self.below(100) < percent

    def pick(self, items):
        return items[self.below(len(items))]

    def shuffle(self, items):
        for index in range(len(items) - 1, 0, -1):
            other = self.below(index + 1)
            items[index], items[other] = items[other], items[index]


class Node:
    __slots__ = ("gen", "type", "parent", "children", "fields")

    def __init__(self, gen, node_type, parent):
        self.gen = gen
        self.type = node_type
        self.parent = parent  # the parent's id; None for the root
        self.children = []  # child ids in child order
        self.fields = {}  # name -> (kind, value); a ref's value is the target id or None

    def copy(self):
        node = Node(self.gen, self.type, self.parent)
        node.children = list(self.children)
        node.fields = dict(self.fields)
        return node


class Model:
    """The shadow graph of checkpoint_1.md .. checkpoint_6.md. It prints nothing."""

    def __init__(self):
        self.nodes = {0: Node(0, "root", None)}  # live nodes by id
        self.given = {}  # id -> how many nodes have been given it
        self.created = []  # (id, gen) of every node created, in order
        self.snapshots = {}  # name -> (nodes, watchers)
        self.watchers = {}  # watcher id -> (node id, command tokens)
        self.next_watcher = 1
        self.watch_runs = 0  # watcher commands run so far

    def resolve(self, text):
        """The id of the live node of handle `text`; None when it is stale or unknown."""
        node_id, gen = parse_handle(text)
        node = self.nodes.get(node_id)
        return node_id if node is not None and node.gen == gen else None

    def run(self, tokens):
        """One top-level command, then its queue of watchers (checkpoint_5.md)."""
        queue = []
        self.execute(tokens, queue)
        runs = 0
        while queue:
            watcher = self.watchers.get(queue.pop(0))
            if watcher is None or watcher[0] not in self.nodes:
                continue
            if runs == WATCH_LIMIT:
                break
            runs += 1
            self.execute(watcher[1], queue)
        self.watch_runs += runs

    def changed(self, node_id, queue):
        for watcher_id in sorted(self.watchers):
            if self.watchers[watcher_id][0] == node_id and watcher_id not in queue:
                queue.append(watcher_id)

    def execute(self, tokens, queue):
        name = tokens[0]
        if name in ("snapshot", "restore", "drop"):
            self.snapshot_command(name, tokens[1])
            return
        if name == "unwatch":
            self.watchers.pop(int(tokens[1]), None)
            return
        if name in ("count", "snapshots", "stats"):
            return
        node = self.resolve(tokens[1])
        if node is None:
            return
        if name == "new":
            self.create(node, tokens[2])
        elif name == "del" and node != 0:
            self.delete(node, queue)
        elif name == "set":
            self.set_field(node, tokens[2], tokens[3], queue)
        elif name == "add":
            self.add(node, tokens[2], int(tokens[3]), queue)
        elif name == "move":
            self.move(node, tokens[2])
        elif name == "prune":
            self.prune(node, tuple(tokens[3:]), queue)
        elif name == "watch":
            self.watchers[self.next_watcher] = (node, tuple(tokens[2:]))
            self.next_watcher += 1

    def create(self, parent, node_type):
        node_id = 1
        while node_id in self.nodes:
            node_id += 1
        gen = self.given.get(node_id, 0) + 1
        self.given[node_id] = gen
        self.nodes[node_id] = Node(gen, node_type, parent)
        self.nodes[parent].children.append(node_id)
        self.created.append((node_id, gen))

    def subtree(self, top):
        order = []
        stack = [top]
        while stack:
            node_id = stack.pop()
            order.append(node_id)
            stack.extend(reversed(self.nodes[node_id].children))
        return order

    def delete(self, top, queue):
        doomed = self.subtree(top)
        gone = set(doomed)  # only asked for membership, never iterated
        self.nodes[self.nodes[top].parent].children.remove(top)
        holders = []
        for node_id in sorted(self.nodes):
            if node_id in gone:
                continue
            fields = self.nodes[node_id].fields
            for field in sorted(fields):
                kind, target = fields[field]
                if kind == "ref" and target is not None and target in gone:
                    fields[field] = ("ref", None)
                    if node_id not in holders:
                        holders.append(node_id)
        for node_id in doomed:
            del self.nodes[node_id]
        for watcher_id in sorted(self.watchers):
            if self.watchers[watcher_id][0] in gone:
                del self.watchers[watcher_id]
        for holder in holders:
            self.changed(holder, queue)

    def set_field(self, node_id, field, token, queue):
        kind, payload = parse_value(token)
        if kind == "at":
            payload = self.resolve(payload)
            if payload is None:
                return
            kind = "ref"
        fields = self.nodes[node_id].fields
        old = fields.get(field)
        if old is not None and old[0] != kind:
            return
        fields[field] = (kind, payload)
        self.changed(node_id, queue)

    def add(self, node_id, field, delta, queue):
        fields = self.nodes[node_id].fields
        old = fields.get(field)
        if old is None or old[0] != "int" or not INT_MIN <= old[1] + delta <= INT_MAX:
            return
        fields[field] = ("int", old[1] + delta)
        self.changed(node_id, queue)

    def move(self, node_id, parent_text):
        parent = self.resolve(parent_text)
        if parent is None or node_id == 0:
            return
        ancestor = parent
        while ancestor is not None:
            if ancestor == node_id:
                return
            ancestor = self.nodes[ancestor].parent
        self.nodes[self.nodes[node_id].parent].children.remove(node_id)
        self.nodes[parent].children.append(node_id)
        self.nodes[node_id].parent = parent

    def prune(self, top, predicate, queue):
        stack = list(reversed(self.nodes[top].children))
        while stack:
            node_id = stack.pop()
            if node_id not in self.nodes:
                continue
            if self.matches(node_id, predicate):
                self.delete(node_id, queue)
            else:
                stack.extend(reversed(self.nodes[node_id].children))

    def matches(self, node_id, predicate):
        node = self.nodes[node_id]
        if len(predicate) == 2:
            if predicate[0] == "type":
                return node.type == predicate[1]
            return predicate[1] in node.fields
        field, op, literal = predicate
        kind, wanted = parse_value(literal)
        current = node.fields.get(field)
        if current is None or current[0] != kind:
            return False
        if kind == "ref":
            return (current[1] is None) == (op == "=")
        if kind == "str":
            return COMPARE[op](current[1][1:-1], wanted[1:-1])
        return COMPARE[op](current[1], wanted)

    def snapshot_command(self, name, snapshot):
        if name == "snapshot":
            nodes = {node_id: node.copy() for node_id, node in self.nodes.items()}
            self.snapshots[snapshot] = (nodes, dict(self.watchers))
        elif name == "restore":
            saved = self.snapshots.get(snapshot)
            if saved is not None:
                self.nodes = {node_id: node.copy() for node_id, node in saved[0].items()}
                self.watchers = dict(saved[1])
        else:
            self.snapshots.pop(snapshot, None)
