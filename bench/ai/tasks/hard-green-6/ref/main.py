import sys


def read_text(path):
    try:
        with open(path, "rb") as handle:
            return handle.read().decode("utf-8")
    except (OSError, UnicodeDecodeError):
        return None


def parse_width(text):
    if len(text) < 1 or len(text) > 3:
        return 0
    for ch in text:
        if ch < "0" or ch > "9":
            return 0
    return int(text)


def quote_error(number, column, reason):
    return "error: line %d, column %d: %s" % (number, column, reason)


def parse_record(line, number):
    """Returns (fields, error); error is None when the record parsed."""
    fields = []
    length = len(line)
    index = 0
    while True:
        if index < length and line[index] == '"':
            opening = index
            value = ""
            closed = False
            index += 1
            while not closed and index < length:
                if line[index] != '"':
                    value += line[index]
                    index += 1
                elif index + 1 < length and line[index + 1] == '"':
                    value += '"'
                    index += 2
                else:
                    closed = True
                    index += 1
            if not closed:
                return None, quote_error(number, opening + 1, "unterminated quote")
            if index < length and line[index] != ",":
                return None, quote_error(number, index + 1, "expected comma")
            fields.append(value)
        else:
            start = index
            while index < length and line[index] != ",":
                if line[index] == '"':
                    return None, quote_error(number, index + 1, "unexpected quote")
                index += 1
            fields.append(line[start:index])
        if index < length:
            index += 1
        else:
            return fields, None


def is_number(text):
    index = 0
    if text.startswith("-"):
        index = 1
    start = index
    while index < len(text) and "0" <= text[index] <= "9":
        index += 1
    if index == start:
        return False
    if index == len(text):
        return True
    if text[index] != ".":
        return False
    index += 1
    start = index
    while index < len(text) and "0" <= text[index] <= "9":
        index += 1
    return index > start and index == len(text)


def shown(value, limit):
    if len(value) <= limit:
        return value
    return value[:limit - 1] + "~"


def render(row, widths, numeric, limit):
    cells = []
    for column, value in enumerate(row):
        text = shown(value, limit)
        padding = " " * (widths[column] - len(text))
        cells.append(padding + text if numeric[column] else text + padding)
    return " | ".join(cells)


def main():
    args = sys.argv[1:]
    if len(args) != 2:
        print("usage: csvtable <file> <width>")
        return 1
    limit = parse_width(args[1])
    if limit < 1:
        print("error: bad width")
        return 1
    text = read_text(args[0])
    if text is None:
        print("error: cannot read " + args[0])
        return 1
    records = []
    for number, line in enumerate(text.split("\n"), start=1):
        if line == "":
            continue
        fields, error = parse_record(line, number)
        if error is not None:
            print(error)
            return 1
        if records and len(fields) != len(records[0]):
            print("error: line %d: expected %d fields, found %d" % (number, len(records[0]), len(fields)))
            return 1
        records.append(fields)
    if not records:
        print("error: no records")
        return 1
    count = len(records[0])
    widths = [max(len(shown(row[column], limit)) for row in records) for column in range(count)]
    numeric = [len(records) > 1 and all(is_number(row[column]) for row in records[1:]) for column in range(count)]
    print(render(records[0], widths, numeric, limit))
    print("-+-".join("-" * width for width in widths))
    for row in records[1:]:
        print(render(row, widths, numeric, limit))
    return 0


if __name__ == "__main__":
    sys.exit(main())
