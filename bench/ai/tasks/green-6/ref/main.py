import sys

CLOSERS = {")": "(", "]": "[", "}": "{"}
OPENERS = "([{"


def check(data):
    stack = []
    line = 1
    column = 0
    for byte in data:
        char = chr(byte)
        column += 1
        if char in OPENERS:
            stack.append((char, line, column))
        elif char in CLOSERS:
            if not stack or stack[-1][0] != CLOSERS[char]:
                return "error: unexpected '%s' at %d:%d" % (char, line, column)
            stack.pop()
        if char == "\n":
            line += 1
            column = 0
    if stack:
        char, at_line, at_column = stack[-1]
        return "error: unclosed '%s' at %d:%d" % (char, at_line, at_column)
    return None


def main():
    args = sys.argv[1:]
    if len(args) != 1:
        print("usage: brackets <file>")
        return 1
    try:
        with open(args[0], "rb") as handle:
            data = handle.read()
        data.decode("utf-8")
    except (OSError, UnicodeDecodeError):
        print("cannot read file")
        return 1
    error = check(data)
    if error is not None:
        print(error)
        return 1
    print("ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
