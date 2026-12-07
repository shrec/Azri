import sys

MODES = ("contains", "starts", "ends", "exact")


def split_lines(text):
    lines = text.split("\n")
    if text.endswith("\n"):
        lines.pop()
    return lines


def line_matches(mode, pattern, line):
    if mode == "contains":
        return pattern in line
    if mode == "starts":
        return line.startswith(pattern)
    if mode == "ends":
        return line.endswith(pattern)
    return line == pattern


def main():
    args = sys.argv[1:]
    if len(args) != 3:
        print("usage: linefilter <mode> <pattern> <file>")
        return 1
    mode, pattern, path = args
    if mode not in MODES:
        print("unknown mode: " + mode)
        return 1
    try:
        with open(path, "rb") as handle:
            text = handle.read().decode("utf-8")
    except (OSError, UnicodeDecodeError):
        print("cannot read file")
        return 1
    found = False
    for number, line in enumerate(split_lines(text), 1):
        if line_matches(mode, pattern, line):
            print(str(number) + ":" + line)
            found = True
    return 0 if found else 1


if __name__ == "__main__":
    sys.exit(main())
