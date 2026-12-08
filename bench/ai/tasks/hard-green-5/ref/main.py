import sys


def is_name(text):
    if text == "":
        return False
    for ch in text:
        if not ("a" <= ch <= "z" or "0" <= ch <= "9" or ch == "-"):
            return False
    return True


def read_text(path):
    try:
        with open(path, "rb") as handle:
            return handle.read().decode("utf-8")
    except (OSError, UnicodeDecodeError):
        return None


def parse(text):
    """Returns (names, deps, uses, error); error is None when the file parsed."""
    names = []
    deps = {}
    uses = []
    for number, line in enumerate(text.split("\n"), start=1):
        fields = [field for field in line.split(" ") if field != ""]
        if not fields:
            continue
        head = fields[0]
        name = head[:-1]
        valid = len(head) >= 2 and head.endswith(":") and is_name(name)
        for field in fields[1:]:
            valid = valid and is_name(field)
        if not valid:
            return None, None, None, "error: line %d: bad syntax" % number
        if name in deps:
            return None, None, None, "error: line %d: duplicate %s" % (number, name)
        names.append(name)
        deps[name] = set(fields[1:])
        for field in fields[1:]:
            uses.append((number, field))
    return names, deps, uses, None


def visit(name, deps, visited, path):
    visited.add(name)
    path.append(name)
    for dep in sorted(deps[name]):
        if dep in path:
            return path[path.index(dep):]
        if dep not in visited:
            found = visit(dep, deps, visited, path)
            if found is not None:
                return found
    path.pop()
    return None


def find_cycle(names, deps):
    visited = set()
    for root in sorted(names):
        if root not in visited:
            found = visit(root, deps, visited, [])
            if found is not None:
                return found
    return None


def describe_cycle(cycle):
    start = cycle.index(min(cycle))
    ordered = cycle[start:] + cycle[:start]
    return "cycle: " + " -> ".join(ordered + [ordered[0]])


def main():
    args = sys.argv[1:]
    if len(args) != 1:
        print("usage: deporder <file>")
        return 1
    text = read_text(args[0])
    if text is None:
        print("error: cannot read " + args[0])
        return 1
    names, deps, uses, error = parse(text)
    if error is not None:
        print(error)
        return 1
    for number, dep in uses:
        if dep not in deps:
            print("error: line %d: unknown %s" % (number, dep))
            return 1
    cycle = find_cycle(names, deps)
    if cycle is not None:
        print(describe_cycle(cycle))
        return 1
    printed = set()
    while len(printed) < len(names):
        ready = [name for name in names if name not in printed and deps[name] <= printed]
        chosen = min(ready)
        printed.add(chosen)
        print(chosen)
    return 0


if __name__ == "__main__":
    sys.exit(main())
