import sys


class Transaction:
    """One statement line: a date, an account, an amount in cents and a category."""

    def __init__(self, date, account, cents, category):
        self.date = date
        self.account = account
        self.cents = cents
        self.category = category


class Budget:
    """One budget line: a category and its spending limit in cents."""

    def __init__(self, category, limit):
        self.category = category
        self.limit = limit


class Problem:
    """A parse error: the 1-based line number and the reason."""

    def __init__(self, line, reason):
        self.line = line
        self.reason = reason


def is_digit(char):
    """Tells whether char is an ASCII digit."""
    return "0" <= char <= "9"


def pad_right(text, width):
    """Appends spaces to text until it is at least width characters long."""
    padded = text
    while len(padded) < width:
        padded = padded + " "
    return padded


def format_cents(cents):
    """Formats an amount in cents with two decimals."""
    whole = abs(cents) // 100
    if cents < 0:
        whole = -whole
    fraction = abs(cents) % 100
    text = str(whole) + "."
    if fraction < 10:
        text = text + "0"
    return text + str(fraction)


def parse_cents(text):
    """Reads an amount such as -12.50 or 7 as cents; None when malformed."""
    length = len(text)
    index = 0
    negative = False
    if length > 0 and text[0] == "-":
        negative = True
        index = 1
    whole_start = index
    whole = 0
    while index < length and is_digit(text[index]):
        if index - whole_start < 9:
            whole = whole * 10 + int(text[index])
        index = index + 1
    whole_digits = index - whole_start
    if whole_digits == 0 or whole_digits > 9:
        return None
    fraction = 0
    if index < length:
        if text[index] != ".":
            return None
        index = index + 1
        fraction_start = index
        while index < length and is_digit(text[index]):
            if index - fraction_start < 2:
                fraction = fraction * 10 + int(text[index])
            index = index + 1
        fraction_digits = index - fraction_start
        if fraction_digits == 0 or fraction_digits > 2:
            return None
    if index != length:
        return None
    cents = whole * 100 + fraction
    if negative:
        return 0 - cents
    return cents


def all_digits(text, start, end):
    """Tells whether every character of text[start:end] is a digit."""
    valid = True
    index = start
    while index < end:
        if not is_digit(text[index]):
            valid = False
        index = index + 1
    return valid


def digits_value(text, start, end):
    """The decimal value of the digits text[start:end]."""
    value = 0
    index = start
    while index < end:
        value = value * 10 + int(text[index])
        index = index + 1
    return value


def is_valid_date(text):
    """Tells whether text is a date YYYY-MM-DD with month 01-12 and day 01-31."""
    if len(text) != 10:
        return False
    if text[4] != "-" or text[7] != "-":
        return False
    if not all_digits(text, 0, 4) or not all_digits(text, 5, 7) or not all_digits(text, 8, 10):
        return False
    month = digits_value(text, 5, 7)
    day = digits_value(text, 8, 10)
    return month >= 1 and month <= 12 and day >= 1 and day <= 31


def is_valid_month(text):
    """Tells whether text is a month YYYY-MM with month 01-12."""
    if len(text) != 7:
        return False
    if text[4] != "-":
        return False
    if not all_digits(text, 0, 4) or not all_digits(text, 5, 7):
        return False
    month = digits_value(text, 5, 7)
    return month >= 1 and month <= 12


def parse_count(text):
    """Reads a positive count of at most 6 digits; None when malformed."""
    length = len(text)
    if length == 0 or length > 6:
        return None
    if not all_digits(text, 0, length):
        return None
    count = digits_value(text, 0, length)
    if count == 0:
        return None
    return count


def matches_at(text, part, start):
    """Tells whether part occurs in text at position start."""
    same = True
    index = 0
    while index < len(part) and same:
        if text[start + index] != part[index]:
            same = False
        index = index + 1
    return same


def contains(text, part):
    """Tells whether part occurs anywhere in text."""
    found = False
    start = 0
    while start + len(part) <= len(text) and not found:
        if matches_at(text, part, start):
            found = True
        start = start + 1
    return found


def split_fields(line):
    """Splits a line at spaces, skipping empty fields."""
    fields = []
    length = len(line)
    start = 0
    index = 0
    while index < length:
        if line[index] == " ":
            if index > start:
                fields.append(line[start:index])
            start = index + 1
        index = index + 1
    if length > start:
        fields.append(line[start:length])
    return fields


def split_lines(text):
    """Splits a text into its lines."""
    lines = []
    length = len(text)
    start = 0
    index = 0
    while index < length:
        if text[index] == "\n":
            lines.append(text[start:index])
            start = index + 1
        index = index + 1
    return lines


def parse_line(line, number, transactions):
    """Adds the transaction of one statement line; returns a Problem or None."""
    if len(line) > 0 and line[0] == "#":
        return None
    fields = split_fields(line)
    if len(fields) == 0:
        return None
    if len(fields) != 4:
        return Problem(number, "expected 4 fields")
    if not is_valid_date(fields[0]):
        return Problem(number, "bad date")
    amount = parse_cents(fields[2])
    if amount is None:
        return Problem(number, "bad amount")
    transactions.append(Transaction(fields[0], fields[1], amount, fields[3]))
    return None


def parse_statement(text):
    """Parses a statement: (transactions, None), or (None, problem)."""
    lines = split_lines(text)
    transactions = []
    index = 0
    while index < len(lines):
        problem = parse_line(lines[index], index + 1, transactions)
        if problem is not None:
            return None, problem
        index = index + 1
    return transactions, None


def parse_budget_line(line, number, budgets):
    """Adds the budget of one budget line; returns a Problem or None."""
    if len(line) > 0 and line[0] == "#":
        return None
    fields = split_fields(line)
    if len(fields) == 0:
        return None
    if len(fields) != 2:
        return Problem(number, "expected 2 fields")
    amount = parse_cents(fields[1])
    if amount is None:
        return Problem(number, "bad amount")
    budgets.append(Budget(fields[0], amount))
    return None


def parse_budget(text):
    """Parses a budget file: (budgets, None), or (None, problem)."""
    lines = split_lines(text)
    budgets = []
    index = 0
    while index < len(lines):
        problem = parse_budget_line(lines[index], index + 1, budgets)
        if problem is not None:
            return None, problem
        index = index + 1
    return budgets, None


def describe_problem(problem):
    """The error line printed for a parse problem."""
    return "error line " + str(problem.line) + ": " + problem.reason


def describe_transaction(transaction):
    """One transaction as date, account, category and amount."""
    return transaction.date + " " + transaction.account + " " + transaction.category + " " + format_cents(transaction.cents)


def insert_sorted(names, name):
    """Inserts name into the sorted list names unless it is already there."""
    index = 0
    while index < len(names) and names[index] < name:
        index = index + 1
    if index < len(names) and names[index] == name:
        return
    names.append(name)
    position = len(names) - 1
    while position > index:
        names[position] = names[position - 1]
        position = position - 1
    names[index] = name


def collect_accounts(transactions):
    """The sorted distinct account names."""
    names = []
    for transaction in transactions:
        insert_sorted(names, transaction.account)
    return names


def collect_categories(transactions):
    """The sorted distinct category names, transfers left out."""
    names = []
    for transaction in transactions:
        if transaction.category != "transfer":
            insert_sorted(names, transaction.category)
    return names


def sum_account(transactions, account):
    """The sum of the amounts of one account."""
    total = 0
    for transaction in transactions:
        if transaction.account == account:
            total = total + transaction.cents
    return total


def sum_category(transactions, category):
    """The sum of the amounts of one category."""
    total = 0
    for transaction in transactions:
        if transaction.category == category:
            total = total + transaction.cents
    return total


def run_check(transactions):
    """Command check: reports how many transactions the statement holds."""
    print("ok " + str(len(transactions)) + " transactions")
    return 0


def run_balance(transactions):
    """Command balance: the balance of every account, then the total."""
    names = collect_accounts(transactions)
    total = 0
    for name in names:
        amount = sum_account(transactions, name)
        total = total + amount
        print(pad_right(name, 12) + " " + format_cents(amount))
    print(pad_right("total", 12) + " " + format_cents(total))
    return 0


def run_categories(transactions):
    """Command categories: the sum of every category."""
    names = collect_categories(transactions)
    if len(names) == 0:
        print("no categories")
        return 0
    for name in names:
        amount = sum_category(transactions, name)
        print(pad_right(name, 12) + " " + format_cents(amount))
    return 0


def run_month(transactions, month):
    """Command month: income, expenses and net of one month."""
    if not is_valid_month(month):
        print("error: bad month " + month)
        return 1
    income = 0
    expenses = 0
    for transaction in transactions:
        prefix = transaction.date[0:7]
        if prefix == month and transaction.category != "transfer":
            if transaction.cents > 0:
                income = income + transaction.cents
            else:
                expenses = expenses + transaction.cents
    print(pad_right("income", 12) + " " + format_cents(income))
    print(pad_right("expenses", 12) + " " + format_cents(expenses))
    print(pad_right("net", 12) + " " + format_cents(income + expenses))
    return 0


def run_register(transactions, account):
    """Command register: the transactions of one account with a running balance."""
    running = 0
    found = False
    for transaction in transactions:
        if transaction.account == account:
            running = running + transaction.cents
            found = True
            print(transaction.date + " " + transaction.category + " " + format_cents(transaction.cents) + " " + format_cents(running))
    if not found:
        print("unknown account " + account)
        return 1
    return 0


def find_largest_expense(transactions, taken):
    """The index of the largest expense not yet taken, or -1."""
    best = -1
    index = 0
    while index < len(transactions):
        cents = transactions[index].cents
        usable = not taken[index] and cents < 0 and transactions[index].category != "transfer"
        if usable:
            if best < 0 or cents < transactions[best].cents:
                best = index
        index = index + 1
    return best


def run_top(transactions, count_text):
    """Command top: the largest expenses, largest first."""
    count = parse_count(count_text)
    if count is None:
        print("error: bad count " + count_text)
        return 1
    taken = []
    index = 0
    while index < len(transactions):
        taken.append(False)
        index = index + 1
    printed = 0
    finished = False
    while printed < count and not finished:
        best = find_largest_expense(transactions, taken)
        if best < 0:
            finished = True
        else:
            taken[best] = True
            print(describe_transaction(transactions[best]))
            printed = printed + 1
    if printed == 0:
        print("no expenses")
    return 0


def run_search(transactions, part):
    """Command search: the transactions whose account or category contains part."""
    found = 0
    for transaction in transactions:
        if contains(transaction.account, part) or contains(transaction.category, part):
            print(describe_transaction(transaction))
            found = found + 1
    if found == 0:
        print("no matches")
    return 0


def run_summary(transactions):
    """Command summary: count, first and last date, income and expenses."""
    if len(transactions) == 0:
        print("no transactions")
        return 0
    first = transactions[0].date
    last = transactions[0].date
    income = 0
    expenses = 0
    for transaction in transactions:
        if transaction.date < first:
            first = transaction.date
        if transaction.date > last:
            last = transaction.date
        if transaction.category != "transfer":
            if transaction.cents > 0:
                income = income + transaction.cents
            else:
                expenses = expenses + transaction.cents
    print("transactions " + str(len(transactions)))
    print("first " + first)
    print("last " + last)
    print("income " + format_cents(income))
    print("expenses " + format_cents(expenses))
    return 0


def print_budgets(transactions, budgets):
    """Prints the spending of every budget category against its limit."""
    for budget in budgets:
        spent = 0 - sum_category(transactions, budget.category)
        line = budget.category + " spent " + format_cents(spent) + " of " + format_cents(budget.limit)
        if spent > budget.limit:
            line = line + " over"
        print(line)
    return 0


def run_budget(transactions, path):
    """Command budget: reads the budget file at path and prints the budgets."""
    try:
        with open(path, "rb") as handle:
            text = handle.read().decode("utf-8")
    except (OSError, UnicodeDecodeError):
        print("cannot read " + path)
        return 1
    budgets, problem = parse_budget(text)
    if problem is not None:
        print(describe_problem(problem))
        return 1
    return print_budgets(transactions, budgets)


def command_arity(command):
    """The argument count of a command, the command included; 0 if unknown."""
    name = command
    if name == "check" or name == "balance" or name == "categories" or name == "summary":
        return 2
    if name == "month" or name == "register" or name == "top" or name == "search" or name == "budget":
        return 3
    return 0


def dispatch(words, transactions):
    """Runs the command words[0] on the parsed transactions."""
    command = words[0]
    if command == "check":
        return run_check(transactions)
    if command == "balance":
        return run_balance(transactions)
    if command == "categories":
        return run_categories(transactions)
    if command == "summary":
        return run_summary(transactions)
    if command == "month":
        return run_month(transactions, words[2])
    if command == "register":
        return run_register(transactions, words[2])
    if command == "top":
        return run_top(transactions, words[2])
    if command == "search":
        return run_search(transactions, words[2])
    return run_budget(transactions, words[2])


def run_file(words):
    """Reads and parses the statement words[1], then runs the command."""
    path = words[1]
    try:
        with open(path, "rb") as handle:
            text = handle.read().decode("utf-8")
    except (OSError, UnicodeDecodeError):
        print("cannot read " + path)
        return 1
    transactions, problem = parse_statement(text)
    if problem is not None:
        print(describe_problem(problem))
        return 1
    return dispatch(words, transactions)


def main():
    """Checks the command and its argument count, then runs it."""
    words = sys.argv[1:]
    if len(words) == 0:
        print("usage: ledger <command> <file> [argument]")
        return 1
    arity = command_arity(words[0])
    if arity == 0:
        print("unknown command " + words[0])
        return 1
    if len(words) != arity:
        print("usage: ledger <command> <file> [argument]")
        return 1
    return run_file(words)


sys.exit(main())
