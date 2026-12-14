# CPython twin of variants.azr.
# VM hot path measured by the AZRI program: enum values with and without a
# payload, built and then matched in a loop. A variant is a (tag, payload) tuple.
# N is the iteration count; prints one checksum line.
import sys

SKIP = 0
ADD = 1
SUB = 2


def make(i):
    kind = i % 3
    if kind == 0:
        return (SKIP, 0)
    if kind == 1:
        return (ADD, i % 11)
    return (SUB, i % 7)


def apply(acc, token):
    tag, amount = token
    if tag == SKIP:
        return acc
    if tag == ADD:
        return acc + amount
    return acc - amount


def work(n):
    acc = 0
    i = 0
    while i < n:
        acc = apply(acc, make(i))
        i = i + 1
    return acc


if __name__ == "__main__":
    print(work(int(sys.argv[1])))
