"""gen: seeded random scripts for the azri-objgraph probe (bench/ai/README.md, "Probe").

script(seed, checkpoint) returns one well-formed command script of objgraph part
`checkpoint` (checkpoint_1.md .. checkpoint_6.md). Its first line is the comment
`# probe seed <seed> checkpoint <checkpoint>`, and every other line is a command of parts
1..checkpoint, so no line is malformed. A script has at most MAX_LINES lines and at most
MAX_LIVE live nodes (the root included), so a case runs in well under a second.

The scripts lean on the lifetime cases the suite exists for: stale and unknown handles and
ids reused after a delete; references to nodes that are then deleted, and reference cycles;
moves into a descendant and deep moves; prune; snapshot and restore after deletes and id
reuse (part 4); watchers that delete their own node, other watchers' nodes or whole subtrees
(part 5). Every script runs each scenario of its parts once, in a seeded order, and then
mixes scenarios with single random commands.

A shadow model of the graph (ids, generations, tree, fields, snapshots, watchers) picks the
handles. It follows the specs, but it only steers the choices: where it drifts from the
real graph a handle turns stale or unknown, which is a case the probe wants anyway. The
model, the random numbers and the limits of a script live in gen_model.py.

Deterministic: the numbers come from splitmix64 seeded by (seed, checkpoint), never from
`random`, and nothing iterates a set or depends on hash order, so a seed gives the same
script on every OS and on Python 3.10 and later.

Command line: `python gen.py <seed> <checkpoint>` prints one script, and
`python gen.py --digest <seeds>` prints the SHA-256 of the scripts of seeds 1..<seeds> of
every checkpoint (selftest.py compares it across processes).
"""

import hashlib
import sys

from gen_model import (
    FIELDS,
    INTS,
    MAX_LINES,
    MAX_LIVE,
    MAX_WATCHERS,
    OPS,
    PART_COMMANDS,
    ROOT,
    SMALL_INTS,
    SNAPSHOT_NAMES,
    STRINGS,
    TYPES,
    WATCH_RUN_BUDGET,
    Model,
    Rng,
)


def commands_of(checkpoint):
    """The command names of parts 1..checkpoint, in part order."""
    names = []
    for part in PART_COMMANDS[:checkpoint]:
        names.extend(part)
    return tuple(names)


def watchable(checkpoint):
    """The commands a watcher may run: parts 1-3, and `stats` from part 6 on."""
    return commands_of(3) + (("stats",) if checkpoint >= 6 else ())


class Generator:
    """Builds one script line by line; every line also runs on the model."""

    def __init__(self, seed, checkpoint):
        self.rng = Rng(seed * 64 + checkpoint)
        self.checkpoint = checkpoint
        self.model = Model()
        self.lines = [f"# probe seed {seed} checkpoint {checkpoint}"]
        self.watch_off = False  # set once the model ran WATCH_RUN_BUDGET watcher commands

    def full(self):
        return len(self.lines) >= MAX_LINES

    def emit(self, *tokens):
        if self.full():
            return False
        self.lines.append(" ".join(tokens))
        self.model.run(tokens)
        if self.model.watch_runs > WATCH_RUN_BUDGET and not self.watch_off:
            self.watch_off = True
            for watcher_id in sorted(self.model.watchers):
                self.emit("unwatch", str(watcher_id))
        return True

    # Handles and arguments.

    def text(self, node_id):
        """The handle of the live node `node_id`, now and then with leading zeros."""
        gen = self.model.nodes[node_id].gen
        if node_id != 0 and self.rng.chance(3):
            return f"0{node_id}#0{gen}"  # leading zeros keep the value (checkpoint_1.md)
        return f"{node_id}#{gen}"

    def pick_live(self, allow_root=True):
        """A live node id: often a recent one, sometimes the root."""
        model = self.model
        ids = [node_id for node_id in sorted(model.nodes) if node_id != 0]
        if not ids or (allow_root and self.rng.chance(8)):
            return 0
        recent = [node_id for node_id, gen in model.created[-6:]
                  if node_id in model.nodes and model.nodes[node_id].gen == gen]
        if recent and self.rng.chance(40):
            return self.rng.pick(recent)
        return self.rng.pick(ids)

    def stale(self):
        """A stale handle, often of an id that a live node took again; None when none."""
        model = self.model
        stale = [(node_id, gen) for node_id, gen in model.created
                 if node_id not in model.nodes or model.nodes[node_id].gen != gen]
        if not stale:
            return None
        reused = [(node_id, gen) for node_id, gen in stale if node_id in model.nodes]
        node_id, gen = self.rng.pick(reused if reused and self.rng.chance(50) else stale)
        return f"{node_id}#{gen}"

    def unknown(self):
        """A handle that is unknown now: a generation not given yet, an id never used, an
        id-0 handle other than the root, or generation 0."""
        model = self.model
        used = sorted(model.given)
        roll = self.rng.below(4)
        if roll == 0 and used:
            node_id = self.rng.pick(used)
            return f"{node_id}#{model.given[node_id] + 1 + self.rng.below(3)}"
        if roll <= 1:
            return f"{(used[-1] if used else 0) + 1 + self.rng.below(5)}#1"
        if roll == 2:
            return f"0#{1 + self.rng.below(3)}"
        return f"{1 + self.rng.below(9)}#0"

    def handle(self, allow_root=True):
        """A handle argument: mostly live, sometimes stale (often of a reused id) or unknown."""
        roll = self.rng.below(100)
        if roll < 12:
            stale = self.stale()
            if stale is not None:
                return stale
        if roll < 17:
            return self.unknown()
        return self.text(self.pick_live(allow_root))

    def field_of(self, node_text, kind=None):
        """Mostly a field the node has (of `kind` when given), else any field name."""
        node = self.model.resolve(node_text)
        names = []
        if node is not None:
            fields = self.model.nodes[node].fields
            names = [name for name in sorted(fields) if kind is None or fields[name][0] == kind]
        if names and self.rng.chance(75):
            return self.rng.pick(names)
        return self.rng.pick(FIELDS)

    def value(self, node_text, field):
        """A value of `set <node> <field>`: mostly of the field's kind, refs from part 2 on."""
        node = self.model.resolve(node_text)
        current = None if node is None else self.model.nodes[node].fields.get(field)
        if current is not None and self.rng.chance(80):
            kind = current[0]
            if kind == "ref" and self.rng.chance(25):
                kind = "null"
        else:
            kind = self.rng.pick(("int", "str", "ref", "null")[:2 if self.checkpoint < 2 else 4])
        if kind == "int":
            return self.rng.pick(INTS)
        if kind == "str":
            return self.rng.pick(STRINGS)
        if kind == "null":
            return "null"
        return "@" + self.handle()

    def follow_fields(self, node_text):
        """1 to 16 field names, mostly along the ref fields the model knows."""
        model = self.model
        node = model.resolve(node_text)
        names = []
        for _ in range(1 + self.rng.below(16 if self.rng.chance(10) else 5)):
            fields = model.nodes[node].fields if node in model.nodes else {}
            refs = [name for name in sorted(fields) if fields[name][0] == "ref"]
            if refs and self.rng.chance(85):
                name = self.rng.pick(refs)
                node = fields[name][1]
            else:
                name = self.rng.pick(FIELDS)
                node = None
            names.append(name)
        return names

    def predicate(self):
        """The tokens after `where` (checkpoint_3.md), `null` only with = and !=."""
        roll = self.rng.below(5)
        if roll == 0:
            return ["type", self.rng.pick(TYPES)]
        if roll == 1:
            return ["has", self.rng.pick(FIELDS)]
        field = self.rng.pick(FIELDS)
        if roll == 2:
            return [field, self.rng.pick(("=", "!=")), "null"]
        if roll == 3:
            return [field, self.rng.pick(OPS), self.rng.pick(INTS)]
        return [field, self.rng.pick(OPS), self.rng.pick(STRINGS)]

    def watcher_id(self):
        """Mostly a registered watcher id, sometimes a removed or never used one."""
        model = self.model
        ids = sorted(model.watchers)
        roll = self.rng.below(10)
        if ids and roll < 7:
            return str(self.rng.pick(ids))
        if model.next_watcher > 1 and roll < 9:
            return str(1 + self.rng.below(model.next_watcher - 1))
        return str(model.next_watcher + self.rng.below(1000))

    def watch_command(self, watched_text):
        """The command of a watcher on `watched_text`: one of parts 1-3 (and `stats` from part
        6 on), never `new`, often one that deletes its own node, another watcher's node or
        a subtree above it."""
        model = self.model
        roll = self.rng.below(100)
        if roll < 20:
            return ["del", watched_text]
        if roll < 35:
            others = sorted({node for node, _ in model.watchers.values()
                             if node != 0 and node in model.nodes})
            if others:
                return ["del", self.text(self.rng.pick(others))]
        if roll < 45:
            node = model.resolve(watched_text)
            above = []
            while node is not None and node != 0:
                above.append(node)
                node = model.nodes[node].parent
            if above:
                return ["del", self.text(self.rng.pick(above))]
        if roll < 55:
            return ["prune", self.handle(), "where", *self.predicate()]
        if roll < 65:
            return self.command("set")
        if roll < 70 and self.checkpoint >= 6:
            return ["stats"]
        name = self.rng.pick(("count", "get", "children", "parent", "incoming", "follow",
                              "path", "move", "add", "show"))
        if name == "show":
            return ["show", watched_text]
        return self.command(name)

    def command(self, name):
        """The tokens of one random `name` command."""
        rng = self.rng
        if name in ("count", "snapshots", "stats"):
            return [name]
        if name in ("snapshot", "restore", "drop"):
            return [name, rng.pick(SNAPSHOT_NAMES)]
        if name == "unwatch":
            return ["unwatch", self.watcher_id()]
        node = self.handle()
        if name == "new":
            return ["new", node, rng.pick(TYPES)]
        if name == "set":
            field = self.field_of(node)
            return ["set", node, field, self.value(node, field)]
        if name == "add":
            delta = rng.pick(SMALL_INTS) if rng.chance(80) else rng.pick(INTS)
            return ["add", node, self.field_of(node, "int"), delta]
        if name == "get":
            return ["get", node, self.field_of(node)]
        if name == "follow":
            return ["follow", node, *self.follow_fields(node)]
        if name == "move":
            return ["move", node, self.handle()]
        if name == "prune":
            return ["prune", node, "where", *self.predicate()]
        if name == "watch":
            return ["watch", node, *self.watch_command(node)]
        return [name, node]  # del, show, children, parent, incoming, path, watchers

    def next_name(self):
        """The name of the next random command, weighted by part and graph size."""
        live = len(self.model.nodes)
        table = [("new", 0 if live >= MAX_LIVE else (30 if live < 8 else 14)),
                 ("del", 18 if live >= 40 else 8), ("set", 14), ("get", 7), ("add", 5),
                 ("show", 3), ("children", 3), ("parent", 3), ("count", 2)]
        if self.checkpoint >= 2:
            table += [("incoming", 5), ("follow", 6)]
        if self.checkpoint >= 3:
            table += [("move", 8), ("path", 4), ("prune", 4)]
        if self.checkpoint >= 4:
            table += [("snapshot", 3), ("restore", 3), ("drop", 1), ("snapshots", 1)]
        if self.checkpoint >= 5:
            watching = not self.watch_off and len(self.model.watchers) < MAX_WATCHERS
            table += [("watch", 5 if watching else 0), ("unwatch", 2), ("watchers", 2)]
        if self.checkpoint >= 6:
            table += [("stats", 2)]
        roll = self.rng.below(sum(weight for _, weight in table))
        for name, weight in table:
            if roll < weight:
                return name
            roll -= weight
        raise AssertionError("unreachable: the roll is below the total weight")

    # Scenarios: short sequences around one lifetime case each.

    def fresh(self, parent_text=ROOT, node_type=None):
        """Emits `new <parent> <type>` and returns the new node's handle; None when the
        graph has MAX_LIVE nodes, the script is full or the parent is not live."""
        model = self.model
        if len(model.nodes) >= MAX_LIVE:
            return None
        before = len(model.created)
        self.emit("new", parent_text, node_type or self.rng.pick(TYPES))
        if len(model.created) == before:
            return None
        node_id, gen = model.created[-1]
        return f"{node_id}#{gen}"

    def scenario_reuse(self):
        """Stale handles of an id that a new node took again (part 1)."""
        parent = self.text(self.pick_live())
        first = self.fresh(parent)
        second = self.fresh(parent)
        if first is None or second is None:
            return
        self.emit("set", first, "v", "1")
        self.emit("del", first)
        again = self.fresh(parent)  # the smallest free id: often the id of `first`
        self.emit("get", first, "v")
        self.emit("set", first, "v", "2")
        self.emit("new", first, "item")
        self.emit("del", first)
        self.emit("parent", first)
        if again is not None:
            self.emit("show", again)
            self.emit("get", again, "v")
        self.emit("children", parent)
        self.emit("del", self.unknown())
        self.emit("get", self.unknown(), "v")
        self.emit("count")

    def scenario_dangling(self):
        """References to nodes that are then deleted, with a cycle (part 2)."""
        holder = self.fresh()
        owner = self.fresh()
        target = None if owner is None else self.fresh(owner)
        if holder is None or target is None:
            return
        self.emit("set", holder, "f", "@" + target)
        self.emit("set", target, "peer", "@" + holder)
        self.emit("set", holder, "up", "@" + owner)
        self.emit("set", target, "up", "@" + target)
        self.emit("incoming", target)
        self.emit("follow", holder, "f", "peer", "f", "up")
        self.emit("del", owner if self.rng.chance(50) else target)
        self.emit("get", holder, "f")
        self.emit("follow", holder, "f")
        self.emit("incoming", target)
        self.emit("set", holder, "f", "@" + target)
        self.emit("get", target, "peer")
        self.emit("show", holder)

    def scenario_cycle(self):
        """A ref cycle walked by follow, then deleted from one side (part 2)."""
        first = self.fresh()
        second = None if first is None else self.fresh(first)
        if second is None:
            return
        self.emit("set", first, "next", "@" + second)
        self.emit("set", second, "next", "@" + first)
        self.emit("set", second, "up", "@" + second)
        self.emit("follow", first, *(["next"] * (1 + self.rng.below(16))))
        self.emit("follow", second, "up", "up", "next", "next")
        self.emit("incoming", first)
        other = self.text(self.pick_live())
        self.emit("set", other, "peer", "@" + first)
        self.emit("del", second if self.rng.chance(50) else first)
        self.emit("follow", first, "next", "next")
        self.emit("incoming", first)
        self.emit("get", other, "peer")

    def scenario_moves(self):
        """Moves into a descendant (Cycle), deep moves and paths (part 3)."""
        top = self.fresh()
        if top is None:
            return
        chain = [top]
        for _ in range(3 + self.rng.below(8)):
            node = self.fresh(chain[-1])
            if node is None:
                break
            chain.append(node)
        self.emit("move", top, chain[-1])
        self.emit("move", top, top)
        if len(chain) > 2:
            self.emit("move", chain[1], chain[-1])
        middle = chain[len(chain) // 2]
        side = self.fresh()
        if side is not None:
            self.emit("move", middle, side)
            self.emit("path", chain[-1])
            self.emit("move", side, chain[-1])
            self.emit("move", chain[-1], top)
        self.emit("path", chain[-1])
        self.emit("move", ROOT, top)
        self.emit("del", middle)
        self.emit("path", chain[-1])
        self.emit("show", top)

    def scenario_prune(self):
        """A prune whose deletions clear the refs of nodes it visits later (part 3)."""
        top = self.fresh(self.text(self.pick_live()))
        if top is None:
            return
        items = []
        for _ in range(3 + self.rng.below(4)):
            node = self.fresh(top, self.rng.pick(("item", "item", "list")))
            if node is None:
                break
            items.append(node)
            if self.rng.chance(40):
                self.fresh(node, "item")
        for index, node in enumerate(items):
            self.emit("set", node, "next", "@" + items[index - 1] if index else "null")
            self.emit("set", node, "v", str(index))
        if items and self.rng.chance(50):
            self.emit("del", items[0])
        predicate = self.rng.pick((("next", "=", "null"), ("type", "item"), ("v", ">=", "2"),
                                   ("has", "next"), ("next", "!=", "null")))
        self.emit("prune", top, "where", *predicate)
        self.emit("show", top)
        self.emit("prune", top, "where", *self.predicate())
        self.emit("prune", self.handle(), "where", *self.predicate())

    def scenario_snapshot(self):
        """Snapshot, deletes and id reuse, then restore (part 4)."""
        first = self.fresh()
        second = None if first is None else self.fresh(first)
        if second is None:
            return
        self.emit("set", first, "peer", "@" + second)
        self.emit("set", second, "peer", "@" + first)
        name = self.rng.pick(SNAPSHOT_NAMES)
        self.emit("snapshot", name)
        self.emit("del", first)
        reused = self.fresh()
        if reused is not None:
            self.emit("set", reused, "peer", "@" + reused)
        self.emit("restore", name)
        self.emit("get", first, "peer")
        self.emit("follow", second, "peer", "peer")
        if reused is not None:
            self.emit("show", reused)
        self.fresh()
        self.emit("snapshots")
        self.emit("snapshot", name)
        self.emit("restore", name)
        self.emit("drop", name)
        self.emit("restore", name)
        self.emit("drop", name)
        self.emit("show", ROOT)

    def scenario_watchers(self):
        """Watchers that delete a subtree above them, their own node and another watcher's
        node (part 5), then one that loops until WatchLimit."""
        if self.watch_off:
            self.emit("watchers", self.handle())
            return
        top = self.fresh()
        middle = None if top is None else self.fresh(top)
        low = None if middle is None else self.fresh(middle)
        side = self.fresh()
        if low is None or side is None:
            return
        self.emit("watch", low, "del", top)
        self.emit("watch", middle, "del", middle)
        self.emit("watch", side, "del", middle)
        self.emit("watch", side, "count")
        self.emit("watchers", side)
        triggers = [("set", low, "v", "1"), ("set", middle, "v", "1"),
                    ("set", side, "peer", "@" + low)]
        self.rng.shuffle(triggers)
        for tokens in triggers:
            self.emit(*tokens)
        self.emit("watchers", middle)
        self.emit("unwatch", self.watcher_id())
        self.emit("unwatch", "999999999")
        self.scenario_watch_limit()

    def scenario_watch_limit(self):
        """A watcher that changes its own node: WatchLimit after 1000 runs (part 5)."""
        node = self.fresh()
        if node is None or self.watch_off:
            return
        self.emit("set", node, "v", "0")
        watcher = self.model.next_watcher
        self.emit("watch", node, "add", node, "v", "1")
        if self.model.next_watcher == watcher:
            return
        self.emit("set", node, "v", "0")
        self.emit("unwatch", str(watcher))
        self.emit("get", node, "v")

    def scenario_stats(self):
        """stats around a delete and as a watcher's command (part 6)."""
        self.emit("stats")
        node = self.fresh()
        if node is not None and not self.watch_off:
            self.emit("watch", node, "stats")
            self.emit("set", node, "v", "1")
        self.emit("del", self.handle())
        self.emit("stats")

    def build(self):
        for _ in range(2 + self.rng.below(4)):
            self.fresh(self.text(self.pick_live()))
        table = ((1, self.scenario_reuse), (2, self.scenario_dangling), (2, self.scenario_cycle),
                 (3, self.scenario_moves), (3, self.scenario_prune), (4, self.scenario_snapshot),
                 (5, self.scenario_watchers), (6, self.scenario_stats))
        scenarios = [scenario for part, scenario in table if part <= self.checkpoint]
        order = list(scenarios)
        self.rng.shuffle(order)
        for scenario in order:
            scenario()
        target = MAX_LINES // 3 + self.rng.below(MAX_LINES - MAX_LINES // 3 + 1)
        while len(self.lines) < target and not self.full():
            if self.rng.chance(12):
                self.rng.pick(scenarios)()
            else:
                self.emit(*self.command(self.next_name()))


def script(seed, checkpoint):
    """The script of `seed` (an integer >= 0) for part `checkpoint` (1..6), LF-terminated."""
    if not 1 <= checkpoint <= len(PART_COMMANDS):
        raise ValueError(f"checkpoint {checkpoint} is outside 1..{len(PART_COMMANDS)}")
    if seed < 0:
        raise ValueError(f"seed {seed} is negative")
    generator = Generator(seed, checkpoint)
    generator.build()
    return "".join(line + "\n" for line in generator.lines)


def digest(seeds):
    """The SHA-256 of the scripts of seeds 1..seeds of every checkpoint, in that order."""
    sha = hashlib.sha256()
    for checkpoint in range(1, len(PART_COMMANDS) + 1):
        for seed in range(1, seeds + 1):
            sha.update(script(seed, checkpoint).encode("ascii"))
    return sha.hexdigest()


def main(argv):
    try:
        if len(argv) == 3 and argv[1] == "--digest":
            sys.stdout.write(digest(int(argv[2])) + "\n")
            return 0
        if len(argv) == 3:
            sys.stdout.buffer.write(script(int(argv[1]), int(argv[2])).encode("ascii"))
            return 0
    except ValueError as error:
        sys.stderr.write(f"gen: {error}\n")
        return 2
    sys.stderr.write("usage: python gen.py <seed> <checkpoint> | --digest <seeds>\n")
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
