# CPython twin of vectors.azr.
# VM hot path measured by the AZRI program: list push, indexed reads and a
# running sum. Each round fills a 1000-element list and sums it.
# N is the number of rounds; prints one checksum line.
import sys


def round_sum(round_number):
    values = []
    i = 0
    while i < 1000:
        values.append(((i * i) + round_number) % 1009)
        i = i + 1
    total = 0
    j = 0
    while j < len(values):
        total = total + values[j]
        j = j + 1
    return total


def work(n):
    total = 0
    r = 0
    while r < n:
        total = total + round_sum(r)
        r = r + 1
    return total


if __name__ == "__main__":
    print(work(int(sys.argv[1])))
