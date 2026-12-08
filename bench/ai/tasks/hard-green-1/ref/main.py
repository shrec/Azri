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


def parse_qty(text):
    if len(text) < 1 or len(text) > 5 or not all_digits(text):
        return -1
    value = int(text)
    return value if value >= 1 else -1


def parse_amount(text):
    if len(text) < 4 or len(text) > 9 or text[-3] != ".":
        return -1
    whole, fraction = text[:-3], text[-2:]
    if not all_digits(whole) or not all_digits(fraction):
        return -1
    return int(whole) * 100 + int(fraction)


def is_symbol(text):
    return 1 <= len(text) <= 8 and all("A" <= ch <= "Z" for ch in text)


def parse_trade(line):
    fields = line.split(" ")
    if len(fields) != 5 or fields[0] not in ("buy", "sell") or not is_symbol(fields[1]):
        return None
    qty = parse_qty(fields[2])
    price = parse_amount(fields[3])
    fee = parse_amount(fields[4])
    if qty < 0 or price < 0 or fee < 0:
        return None
    return fields[0] == "sell", fields[1], qty, price, fee


def round_half_even(numerator, denominator):
    quotient, remainder = divmod(numerator, denominator)
    if remainder * 2 > denominator or (remainder * 2 == denominator and quotient % 2 == 1):
        quotient += 1
    return quotient


def format_amount(cents):
    sign = "-" if cents < 0 else ""
    magnitude = abs(cents)
    return "%s%d.%02d" % (sign, magnitude // 100, magnitude % 100)


def consume(lots, symbol, qty):
    left = qty
    basis = 0
    for lot in lots:
        if left == 0:
            break
        if lot[0] != symbol or lot[1] == 0:
            continue
        if lot[1] <= left:
            basis += lot[2]
            left -= lot[1]
            lot[1] = 0
            lot[2] = 0
        else:
            part = round_half_even(lot[2] * left, lot[1])
            basis += part
            lot[1] -= left
            lot[2] -= part
            left = 0
    return basis


def run(text):
    lots = []
    output = []
    total = 0
    for index, line in enumerate(split_lines(text)):
        number = index + 1
        if line == "":
            continue
        trade = parse_trade(line)
        if trade is None:
            return "error: line %d: malformed" % number, []
        sell, symbol, qty, price, fee = trade
        if not sell:
            lots.append([symbol, qty, qty * price + fee])
            continue
        if sum(lot[1] for lot in lots if lot[0] == symbol) < qty:
            return "error: line %d: oversell %s" % (number, symbol), []
        basis = consume(lots, symbol, qty)
        proceeds = qty * price - fee
        total += proceeds - basis
        output.append("sell %s %d proceeds %s basis %s gain %s" % (
            symbol, qty, format_amount(proceeds), format_amount(basis), format_amount(proceeds - basis)))
    for symbol in sorted(set(lot[0] for lot in lots if lot[1] > 0)):
        units = sum(lot[1] for lot in lots if lot[0] == symbol)
        cost = sum(lot[2] for lot in lots if lot[0] == symbol)
        output.append("hold %s %d cost %s" % (symbol, units, format_amount(cost)))
    output.append("total gain " + format_amount(total))
    return None, output


def main():
    args = sys.argv[1:]
    if len(args) != 1:
        print("usage: fifo <file>")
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
