# CPython twin of int256.azr.
# VM hot path measured by the AZRI program: UInt256 arithmetic. Each step advances a
# 256-bit LCG, mixes it with a xorshift, then divides it by its top 64 bits and folds
# the quotient and the remainder into a checksum. Every value is unsigned, so // and %
# agree with AZRI's / and %; wrapping_mul and wrapping_add are the mask below.
# N is the iteration count; prints one checksum line.
import sys

MASK = (1 << 256) - 1
MULT = 0x9E3779B97F4A7C15F39CC0605CEDC8341082276BF3A27251F86C6A11D0C18E95
INC = 0xD1B54A32D192ED03AEF8A7E2C4F1B9D5F2A1C3E5B7D90F1E2D3C4B5A69788797
SEED = 0x123456789ABCDEF0FEDCBA9876543210


def work(n):
    state = SEED
    total = 0
    i = 0
    while i < n:
        state = (state * MULT + INC) & MASK
        state = state ^ (state >> 17)
        divisor = (state >> 192) | 1
        total = (total + state // divisor) & MASK
        total = total ^ (state % divisor)
        i = i + 1
    return total


if __name__ == "__main__":
    print(work(int(sys.argv[1])))
