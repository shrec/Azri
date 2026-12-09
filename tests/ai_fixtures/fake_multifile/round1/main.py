import sys

from arith import sum_lines, sum_words
from count import count_words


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
    if command == "count":
        print(count_words(words))
        return 0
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
