import sys

NAMES = ["Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"]
ARITY = {"add-days": 2, "add-months": 2, "diff": 2, "weekday": 1}
LAST_DAY = 3652058


def is_leap(year):
    return (year % 4 == 0 and year % 100 != 0) or year % 400 == 0


def month_days(year, month):
    if month == 2:
        return 29 if is_leap(year) else 28
    if month in (4, 6, 9, 11):
        return 30
    return 31


def days_before_year(year):
    past = year - 1
    return 365 * past + past // 4 - past // 100 + past // 400


def all_digits(text):
    return len(text) > 0 and all("0" <= ch <= "9" for ch in text)


def date_number(text):
    if len(text) != 10 or text[4] != "-" or text[7] != "-":
        return None
    parts = (text[0:4], text[5:7], text[8:10])
    if not all(all_digits(part) for part in parts):
        return None
    year, month, day = (int(part) for part in parts)
    if year < 1 or month < 1 or month > 12 or day < 1 or day > month_days(year, month):
        return None
    total = days_before_year(year)
    for earlier in range(1, month):
        total += month_days(year, earlier)
    return total + day - 1


def from_number(number):
    year = number // 366 + 1
    while days_before_year(year + 1) <= number:
        year += 1
    rest = number - days_before_year(year)
    month = 1
    while rest >= month_days(year, month):
        rest -= month_days(year, month)
        month += 1
    return year, month, rest + 1


def format_date(date):
    return "%04d-%02d-%02d" % date


def parse_amount(text):
    negative = text.startswith("-")
    digits = text[1:] if negative else text
    if len(digits) < 1 or len(digits) > 6 or not all_digits(digits):
        return None
    return -int(digits) if negative else int(digits)


def shift(command, start, amount):
    if command == "add-days":
        number = start + amount
        if number < 0 or number > LAST_DAY:
            return None
        return format_date(from_number(number))
    year, month, day = from_number(start)
    total = year * 12 + month - 1 + amount
    if total < 12 or total > 9999 * 12 + 11:
        return None
    year, month = total // 12, total % 12 + 1
    return format_date((year, month, min(day, month_days(year, month))))


def main():
    args = sys.argv[1:]
    if len(args) == 0 or args[0] not in ARITY or len(args) != ARITY[args[0]] + 1:
        print("usage: datecalc <command> <arguments>")
        return 1
    command = args[0]
    first = date_number(args[1])
    if first is None:
        print("error: invalid date " + args[1])
        return 1
    if command == "weekday":
        print(NAMES[first % 7])
        return 0
    if command == "diff":
        second = date_number(args[2])
        if second is None:
            print("error: invalid date " + args[2])
            return 1
        print(second - first)
        return 0
    amount = parse_amount(args[2])
    if amount is None:
        print("error: invalid number " + args[2])
        return 1
    result = shift(command, first, amount)
    if result is None:
        print("error: out of range")
        return 1
    print(result)
    return 0


if __name__ == "__main__":
    sys.exit(main())
