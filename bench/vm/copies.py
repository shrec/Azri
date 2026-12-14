# CPython twin of copies.azr.
# VM hot path measured by the AZRI program: copying aggregate values (in AZRI,
# copies of the struct Point read out of the list; the list itself only moves).
# A point is an immutable (x, y) tuple.
# N is the number of rounds; prints one checksum line.
import sys


def build(count):
    points = []
    i = 0
    while i < count:
        points.append((i, i * 2))
        i = i + 1
    return points


def bump(points, delta):
    head = points[0]
    points[0] = (head[0] + delta, head[1])
    return points


def scan(points):
    total = 0
    k = 0
    while k < len(points):
        p = points[k]
        total = total + p[0] + p[1]
        k = k + 1
    return total


def round_sum(round_number):
    first = build(32)
    second = bump(first, round_number % 3)
    third = bump(second, round_number % 5)
    fourth = bump(third, round_number % 7)
    return scan(fourth)


def work(n):
    total = 0
    r = 0
    while r < n:
        total = total + round_sum(r)
        r = r + 1
    return total


if __name__ == "__main__":
    print(work(int(sys.argv[1])))
