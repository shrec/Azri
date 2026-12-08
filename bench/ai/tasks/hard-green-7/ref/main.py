import sys


def read_text(path):
    try:
        with open(path, "rb") as handle:
            return handle.read().decode("utf-8")
    except (OSError, UnicodeDecodeError):
        return None


def digits(text):
    return text != "" and all("0" <= ch <= "9" for ch in text)


def parse_time(text):
    if len(text) != 5 or text[2] != ":" or not digits(text[0:2]) or not digits(text[3:5]):
        return -1
    hours = int(text[0:2])
    minutes = int(text[3:5])
    if hours == 24 and minutes == 0:
        return 1440
    if hours > 23 or minutes > 59:
        return -1
    return hours * 60 + minutes


def parse_duration(text):
    if len(text) < 1 or len(text) > 4 or not digits(text):
        return 0
    value = int(text)
    if value > 1440:
        return 0
    return value


def is_date(text):
    if len(text) != 10 or text[4] != "-" or text[7] != "-":
        return False
    if not (digits(text[0:4]) and digits(text[5:7]) and digits(text[8:10])):
        return False
    month = int(text[5:7])
    day = int(text[8:10])
    return 1 <= month <= 12 and 1 <= day <= 31


def parse_line(line):
    """Returns ((date, begin, finish), None) or (None, reason)."""
    if len(line) != 22 or not is_date(line[0:10]) or line[10] != " " or line[16] != "-":
        return None, "bad line"
    begin = parse_time(line[11:16])
    finish = parse_time(line[17:22])
    if begin < 0 or finish < 0:
        return None, "bad line"
    if begin >= finish:
        return None, "empty interval"
    return (line[0:10], begin, finish), None


def clock(value):
    return "%02d:%02d" % (value // 60, value % 60)


def describe(intervals):
    if not intervals:
        return " none"
    return "".join(" " + clock(begin) + "-" + clock(finish) for begin, finish in intervals)


def day_slots(intervals, opening, closing, needed):
    merged = []
    for begin, finish in sorted(intervals):
        if merged and begin <= merged[-1][1]:
            merged[-1][1] = max(merged[-1][1], finish)
        else:
            merged.append([begin, finish])
    busy = []
    for begin, finish in merged:
        low = max(begin, opening)
        high = min(finish, closing)
        if low < high:
            busy.append((low, high))
    free = []
    cursor = opening
    for begin, finish in busy + [(closing, closing)]:
        if begin - cursor >= needed:
            free.append((cursor, begin))
        cursor = finish
    return busy, free


def main():
    args = sys.argv[1:]
    if len(args) != 4:
        print("usage: freeslots <file> <start> <end> <minutes>")
        return 1
    opening = parse_time(args[1])
    closing = parse_time(args[2])
    if opening < 0 or closing < 0 or opening >= closing:
        print("error: bad hours")
        return 1
    needed = parse_duration(args[3])
    if needed < 1:
        print("error: bad duration")
        return 1
    text = read_text(args[0])
    if text is None:
        print("error: cannot read " + args[0])
        return 1
    days = {}
    for number, line in enumerate(text.split("\n"), start=1):
        if line == "":
            continue
        parsed, reason = parse_line(line)
        if reason is not None:
            print("error: line %d: %s" % (number, reason))
            return 1
        date, begin, finish = parsed
        days.setdefault(date, []).append((begin, finish))
    for date in sorted(days):
        busy, free = day_slots(days[date], opening, closing, needed)
        print(date + " busy" + describe(busy))
        print(date + " free" + describe(free))
    return 0


if __name__ == "__main__":
    sys.exit(main())
