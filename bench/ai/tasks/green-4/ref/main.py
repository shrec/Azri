import sys


def is_letter(ch):
    return "a" <= ch <= "z" or "A" <= ch <= "Z"


def encode(line):
    for ch in line:
        if not is_letter(ch):
            return None
    output = []
    index = 0
    while index < len(line):
        run = 1
        while index + run < len(line) and line[index + run] == line[index]:
            run += 1
        output.append(str(run) + line[index])
        index += run
    return "".join(output)


def decode(line):
    output = []
    index = 0
    while index < len(line):
        start = index
        while index < len(line) and index - start < 4 and "0" <= line[index] <= "9":
            index += 1
        digits = index - start
        if digits < 1 or digits > 3 or line[start] == "0":
            return None
        if index >= len(line) or not is_letter(line[index]):
            return None
        output.append(line[index] * int(line[start:index]))
        index += 1
    return "".join(output)


def main():
    args = sys.argv[1:]
    if len(args) != 2 or args[0] not in ("encode", "decode"):
        print("usage: rle <encode|decode> <file>")
        return 1
    try:
        with open(args[1], "rb") as handle:
            text = handle.read().decode("utf-8")
    except (OSError, UnicodeDecodeError):
        print("cannot read file")
        return 1
    line = text.split("\n", 1)[0]
    converted = encode(line) if args[0] == "encode" else decode(line)
    if converted is None:
        print("invalid input")
        return 1
    print(converted)
    return 0


if __name__ == "__main__":
    sys.exit(main())
