import sys


def to_int64(text):
    digits = text[1:] if text.startswith("-") else text
    if digits == "" or not all("0" <= c <= "9" for c in digits):
        return None
    value = int(text)
    if value < -(2 ** 63) or value > 2 ** 63 - 1:
        return None
    return value


def sum_words(words, start):
    total = 0
    for word in words[start:]:
        value = to_int64(word)
        if value is None:
            return None
        total = total + value
    return total


def sum_lines(text):
    total = 0
    for line in text.split("\n"):
        if line != "":
            value = to_int64(line)
            if value is None:
                return None
            total = total + value
    return total


def report(total):
    if total is None:
        print("not a number")
        return 1
    print(total)
    return 0


def main():
    words = sys.argv[1:]
    if len(words) == 0:
        print("usage: add <numbers...> | file <path>")
        return 1
    command = words[0]
    if command == "add":
        return report(sum_words(words, 1))
    if command == "file":
        if len(words) != 2:
            print("usage: file <path>")
            return 1
        try:
            with open(words[1], "rb") as handle:
                text = handle.read().decode("utf-8")
        except (OSError, UnicodeDecodeError):
            print("cannot read file")
            return 1
        return report(sum_lines(text))
    print("unknown command " + command)
    return 1


sys.exit(main())
