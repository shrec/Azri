# CPython twin of loop.azr.
# VM hot path measured by the AZRI program: Int64 arithmetic, comparison and
# modulo on locals inside a while loop (dispatch and local_op).
# N is the iteration count; prints one checksum line.
import sys


def work(n):
    total = 0
    i = 0
    while i < n:
        total = total + (i % 7)
        i = i + 1
    return total


if __name__ == "__main__":
    print(work(int(sys.argv[1])))
