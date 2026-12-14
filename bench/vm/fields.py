# CPython twin of fields.azr.
# VM hot path measured by the AZRI program: struct field reads and writes
# through a reference inside a loop.
# N is the iteration count; prints one checksum line.
import sys


class Counter:
    __slots__ = ("count", "total", "last")

    def __init__(self, count, total, last):
        self.count = count
        self.total = total
        self.last = last


def step(counter, i):
    counter.count = counter.count + 1
    counter.total = counter.total + (i % 13)
    counter.last = i


def work(n):
    counter = Counter(0, 0, 0)
    i = 0
    while i < n:
        step(counter, i)
        i = i + 1
    return counter.total + counter.count + counter.last


if __name__ == "__main__":
    print(work(int(sys.argv[1])))
