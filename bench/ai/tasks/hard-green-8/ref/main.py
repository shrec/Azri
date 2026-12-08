import sys


def digits(text):
    return text != "" and all("0" <= ch <= "9" for ch in text)


def parse_principal(text):
    whole = text
    fraction = None
    if len(text) >= 3 and text[-3] == ".":
        whole = text[:-3]
        fraction = text[-2:]
    if len(whole) < 1 or len(whole) > 7 or not digits(whole):
        return 0
    cents = int(whole) * 100
    if fraction is not None:
        if not digits(fraction):
            return 0
        cents += int(fraction)
    return cents


def parse_rate(text):
    point = text.rfind(".")
    whole = text if point < 0 else text[:point]
    if len(whole) < 1 or len(whole) > 3 or not digits(whole):
        return -1
    value = int(whole) * 100
    if point >= 0:
        fraction = text[point + 1:]
        if len(fraction) < 1 or len(fraction) > 2 or not digits(fraction):
            return -1
        value += int(fraction) * (10 if len(fraction) == 1 else 1)
    if value > 10000:
        return -1
    return value


def parse_months(text):
    if len(text) < 1 or len(text) > 3 or not digits(text):
        return 0
    value = int(text)
    if value > 600:
        return 0
    return value


def month_interest(balance, rate):
    quotient, remainder = divmod(balance * rate, 120000)
    if remainder * 2 > 120000 or (remainder * 2 == 120000 and quotient % 2 == 1):
        return quotient + 1
    return quotient


def ends_within(principal, rate, payment, months):
    balance = principal
    for _ in range(months):
        owed = balance + month_interest(balance, rate)
        if owed <= payment:
            return True
        following = owed - payment
        if following >= balance:
            return False
        balance = following
    return False


def find_payment(principal, rate, months):
    low = 1
    high = principal + month_interest(principal, rate)
    while low < high:
        middle = (low + high) // 2
        if ends_within(principal, rate, middle, months):
            high = middle
        else:
            low = middle + 1
    return low


def money(cents):
    return "%d.%02d" % (cents // 100, cents % 100)


def main():
    args = sys.argv[1:]
    if len(args) != 3:
        print("usage: loan <principal> <rate> <months>")
        return 1
    principal = parse_principal(args[0])
    if principal < 1:
        print("error: bad principal")
        return 1
    rate = parse_rate(args[1])
    if rate < 0:
        print("error: bad rate")
        return 1
    months = parse_months(args[2])
    if months < 1:
        print("error: bad months")
        return 1
    payment = find_payment(principal, rate, months)
    print("payment " + money(payment))
    balance = principal
    month = 1
    paid = 0
    charged = 0
    while balance > 0:
        fee = month_interest(balance, rate)
        amount = min(payment, balance + fee)
        balance = balance + fee - amount
        paid += amount
        charged += fee
        print("%d %s %s %s %s" % (month, money(amount), money(fee), money(amount - fee), money(balance)))
        month += 1
    print("total " + money(paid) + " " + money(charged))
    return 0


if __name__ == "__main__":
    sys.exit(main())
