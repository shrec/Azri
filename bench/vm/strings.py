# CPython twin of strings.azr.
# VM hot path measured by the AZRI program: String values and the string
# built-ins (concat, to_string, split, join, contains, length).
# N is the number of lines; prints one checksum line.
import sys


def make_line(base):
    line = ""
    j = 0
    while j < 10:
        line = line + str((base + j) % 100) + ","
        j = j + 1
    return line


def work(n):
    total = 0
    hits = 0
    i = 0
    while i < n:
        line = make_line(i)
        parts = line.split(",")
        joined = "-".join(parts)
        if "7-8" in joined:
            hits = hits + 1
        total = total + len(joined) + len(parts)
        i = i + 1
    return total * 31 + hits


if __name__ == "__main__":
    print(work(int(sys.argv[1])))
