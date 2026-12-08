import sys


def read_text(path):
    try:
        with open(path, "rb") as handle:
            return handle.read().decode("utf-8")
    except (OSError, UnicodeDecodeError):
        return None


def split_lines(text):
    lines = text.split("\n")
    if lines[-1] == "":
        lines.pop()
    return lines


def all_digits(text):
    return len(text) > 0 and all("0" <= ch <= "9" for ch in text)


def amount_mills(text):
    if len(text) < 5 or len(text) > 11 or text[-4] != ".":
        return -1
    whole, fraction = text[:-4], text[-3:]
    if not all_digits(whole) or not all_digits(fraction):
        return -1
    return int(whole) * 1000 + int(fraction)


def weight_value(text):
    if len(text) < 1 or len(text) > 6 or not all_digits(text):
        return -1
    return int(text)


def is_currency(text):
    return len(text) == 3 and all("A" <= ch <= "Z" for ch in text)


def is_name(text):
    return 1 <= len(text) <= 12 and all("a" <= ch <= "z" for ch in text)


def line_kind(fields):
    if len(fields) != 3:
        return 0
    if fields[0] == "pay" and amount_mills(fields[1]) >= 0 and is_currency(fields[2]):
        return 1
    if fields[0] == "share" and is_name(fields[1]) and weight_value(fields[2]) >= 0:
        return 2
    return 0


def round_mills(mills):
    cents, rest = divmod(mills, 10)
    if rest > 5 or (rest == 5 and cents % 2 == 1):
        cents += 1
    return cents


def format_cents(cents):
    return "%d.%02d" % (cents // 100, cents % 100)


def run(text):
    currency = None
    mills = 0
    people = []
    for index, line in enumerate(split_lines(text)):
        prefix = "error: line %d: " % (index + 1)
        if line == "":
            continue
        fields = line.split(" ")
        kind = line_kind(fields)
        if kind == 0:
            return prefix + "malformed", []
        if kind == 1:
            if currency is not None and fields[2] != currency:
                return prefix + "mixed currency " + fields[2], []
            currency = fields[2]
            mills += amount_mills(fields[1])
        else:
            if any(name == fields[1] for name, _ in people):
                return prefix + "duplicate name " + fields[1], []
            people.append((fields[1], weight_value(fields[2])))
    if currency is None:
        return "error: nothing to pay", []
    if not people:
        return "error: no participants", []
    total_weight = sum(weight for _, weight in people)
    if total_weight == 0:
        return "error: zero total weight", []
    cents = round_mills(mills)
    shares = [cents * weight // total_weight for _, weight in people]
    remainders = [cents * weight % total_weight for _, weight in people]
    leftover = cents - sum(shares)
    order = sorted(range(len(people)), key=lambda index: (-remainders[index], index))
    for index in order[:leftover]:
        shares[index] += 1
    output = ["%s %s %s" % (people[index][0], format_cents(shares[index]), currency) for index in range(len(people))]
    output.append("total %s %s" % (format_cents(cents), currency))
    return None, output


def main():
    args = sys.argv[1:]
    if len(args) != 1:
        print("usage: split <file>")
        return 1
    text = read_text(args[0])
    if text is None:
        print("error: cannot read file")
        return 1
    error, output = run(text)
    if error is not None:
        print(error)
        return 1
    for line in output:
        print(line)
    return 0


if __name__ == "__main__":
    sys.exit(main())
