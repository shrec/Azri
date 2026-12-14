# CPython twin of dict.azr.
# VM hot path measured by the AZRI program: dictionary insert, lookup,
# contains_key and remove with freshly built string keys.
# N is the iteration count; prints one checksum line.
import sys


def key_for(slot):
    return "k" + str(slot)


def work(n):
    table = {}
    hits = 0
    i = 0
    while i < n:
        slot = i % 512
        if key_for(slot) in table:
            hits = hits + table[key_for(slot)]
            table.pop(key_for(slot))
        else:
            table[key_for(slot)] = i
        i = i + 1
    return hits + len(table)


if __name__ == "__main__":
    print(work(int(sys.argv[1])))
