import sys

TABLE = [
    (1000, "M"),
    (900, "CM"),
    (500, "D"),
    (400, "CD"),
    (100, "C"),
    (90, "XC"),
    (50, "L"),
    (40, "XL"),
    (10, "X"),
    (9, "IX"),
    (5, "V"),
    (4, "IV"),
    (1, "I"),
]
LETTERS = {"I": 1, "V": 5, "X": 10, "L": 50, "C": 100, "D": 500, "M": 1000}


def to_roman(number):
    output = ""
    for value, symbol in TABLE:
        while number >= value:
            output += symbol
            number -= value
    return output


def from_roman(text):
    total = 0
    for index, ch in enumerate(text):
        current = LETTERS.get(ch, 0)
        if current == 0:
            return 0
        following = LETTERS.get(text[index + 1], 0) if index + 1 < len(text) else 0
        total += -current if current < following else current
    return total


def parse_number(text):
    if len(text) < 1 or len(text) > 4 or text[0] == "0":
        return 0
    for ch in text:
        if ch < "0" or ch > "9":
            return 0
    return int(text)


def main():
    args = sys.argv[1:]
    if len(args) != 2 or args[0] not in ("to", "from"):
        print("usage: roman <to|from> <value>")
        return 1
    if args[0] == "to":
        value = parse_number(args[1])
        if value < 1 or value > 3999:
            print("invalid number")
            return 1
        print(to_roman(value))
        return 0
    parsed = from_roman(args[1])
    if parsed < 1 or parsed > 3999 or to_roman(parsed) != args[1]:
        print("invalid numeral")
        return 1
    print(parsed)
    return 0


if __name__ == "__main__":
    sys.exit(main())
