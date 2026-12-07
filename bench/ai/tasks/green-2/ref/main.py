import sys

LOW = -(2**63)
HIGH = 2**63 - 1


def split_lines(text):
    lines = text.split("\n")
    if text.endswith("\n"):
        lines.pop()
    return lines


def parse_int(text):
    digits = text[1:] if text.startswith("-") else text
    if not digits:
        return None
    for ch in digits:
        if ch < "0" or ch > "9":
            return None
    value = int(text)
    if value < LOW or value > HIGH:
        return None
    return value


def sum_rows(lines, column):
    total = 0
    for row in range(1, len(lines)):
        if lines[row] == "":
            continue
        fields = lines[row].split(",")
        if column >= len(fields):
            print("line " + str(row + 1) + ": missing field")
            return None
        value = parse_int(fields[column])
        if value is None:
            print("line " + str(row + 1) + ": bad number")
            return None
        total += value
        if total < LOW or total > HIGH:
            print("overflow")
            return None
    return total


def main():
    args = sys.argv[1:]
    if len(args) != 2:
        print("usage: csvsum <file> <column>")
        return 1
    try:
        with open(args[0], "rb") as handle:
            text = handle.read().decode("utf-8")
    except (OSError, UnicodeDecodeError):
        print("cannot read file")
        return 1
    if text == "":
        print("empty file")
        return 1
    lines = split_lines(text)
    header = lines[0].split(",")
    if args[1] not in header:
        print("no such column: " + args[1])
        return 1
    total = sum_rows(lines, header.index(args[1]))
    if total is None:
        return 1
    print(total)
    return 0


if __name__ == "__main__":
    sys.exit(main())
