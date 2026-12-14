# CPython twin of calls.azr.
# VM hot path measured by the AZRI program: user function call and return
# through naive recursive Fibonacci.
# N is the Fibonacci index; prints one checksum line.
import sys


def fib(n):
    if n < 2:
        return n
    return fib(n - 1) + fib(n - 2)


if __name__ == "__main__":
    print(fib(int(sys.argv[1])))
