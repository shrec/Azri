import sys


class StockError(Exception):
    """A journal or command-line problem; main prints it and exits 1."""


class Record:
    """One parsed journal line."""

    def __init__(self, line, kind, sku, key, quantity, extra):
        self.line = line
        self.kind = kind
        self.sku = sku
        self.key = key
        self.quantity = quantity
        self.extra = extra


class Item:
    """The stock state of one SKU."""

    def __init__(self, sku, low, high):
        self.sku = sku
        self.low = low
        self.high = high
        self.on_hand = 0
        self.on_order = 0
        self.reserved = 0
        self.cost = 0


class Order:
    """One customer order and whether it is still open."""

    def __init__(self, key, sku, item, quantity):
        self.key = key
        self.sku = sku
        self.item = item
        self.quantity = quantity
        self.open = True


class Store:
    """All items and customer orders, in journal order."""

    def __init__(self):
        self.items = []
        self.orders = []


def fail_at(line, message):
    """Formats an error that belongs to one journal line."""
    return "error line " + str(line) + ": " + message


def is_digit(byte):
    """Tells whether a byte is an ASCII digit."""
    return 48 <= byte <= 57


def is_upper(byte):
    """Tells whether a byte is an ASCII capital letter."""
    return 65 <= byte <= 90


def parse_number(text):
    """Parses -?[0-9]+ into a 64-bit integer; None when it is not one."""
    digits = text[1:] if text.startswith("-") else text
    if digits == "":
        return None
    for char in digits:
        if char < "0" or char > "9":
            return None
    value = int(text)
    if value < -(2 ** 63) or value > 2 ** 63 - 1:
        return None
    return value


def sku_chars_ok(text):
    """Tells whether every character is A-Z, 0-9 or '-'."""
    index = 0
    while index < len(text):
        byte = ord(text[index])
        if not is_upper(byte) and not is_digit(byte) and byte != 45:
            return False
        index = index + 1
    return True


def key_chars_ok(text):
    """Tells whether every character is a digit."""
    index = 0
    while index < len(text):
        if not is_digit(ord(text[index])):
            return False
        index = index + 1
    return True


def format_cents(cents):
    """Formats a non-negative amount of cents as units.cents."""
    whole = cents // 100
    rest = cents % 100
    text = str(whole) + "."
    if rest < 10:
        text = text + "0"
    return text + str(rest)


def split_lines(text):
    """Splits text at LF; a last line without LF still counts."""
    lines = []
    start = 0
    index = 0
    while index < len(text):
        if text[index] == "\n":
            lines.append(text[start:index])
            start = index + 1
        index = index + 1
    if index > start:
        lines.append(text[start:index])
    return lines


def split_words(text):
    """Splits a line at spaces and drops empty words."""
    words = []
    start = 0
    index = 0
    while index < len(text):
        if text[index] == " ":
            if index > start:
                words.append(text[start:index])
            start = index + 1
        index = index + 1
    if index > start:
        words.append(text[start:index])
    return words


def parse_item(words, line):
    """Parses `item SKU LOW HIGH`."""
    if len(words) != 4:
        raise StockError(fail_at(line, "wrong field count"))
    if len(words[1]) > 8:
        raise StockError(fail_at(line, "bad sku"))
    if not sku_chars_ok(words[1]):
        raise StockError(fail_at(line, "bad sku"))
    low = parse_number(words[2])
    if low is None:
        raise StockError(fail_at(line, "bad quantity"))
    high = parse_number(words[3])
    if high is None:
        raise StockError(fail_at(line, "bad quantity"))
    if low < 0 or high > 1000000:
        raise StockError(fail_at(line, "bad quantity"))
    if high < low:
        raise StockError(fail_at(line, "bad levels"))
    return Record(line, "item", words[1], "", low, high)


def parse_movement(words, line):
    """Parses `receive|ship|return|buy|count|price SKU QUANTITY`."""
    if len(words) != 3:
        raise StockError(fail_at(line, "wrong field count"))
    if len(words[1]) > 8:
        raise StockError(fail_at(line, "bad sku"))
    if not sku_chars_ok(words[1]):
        raise StockError(fail_at(line, "bad sku"))
    quantity = parse_number(words[2])
    if quantity is None:
        raise StockError(fail_at(line, "bad quantity"))
    least = 1
    if words[0] == "count" or words[0] == "price":
        least = 0
    if quantity < least or quantity > 1000000:
        raise StockError(fail_at(line, "bad quantity"))
    return Record(line, words[0], words[1], "", quantity, 0)


def parse_order(words, line):
    """Parses `order ID SKU QUANTITY`."""
    if len(words) != 4:
        raise StockError(fail_at(line, "wrong field count"))
    if len(words[1]) > 6:
        raise StockError(fail_at(line, "bad order id"))
    if not key_chars_ok(words[1]):
        raise StockError(fail_at(line, "bad order id"))
    if len(words[2]) > 8:
        raise StockError(fail_at(line, "bad sku"))
    if not sku_chars_ok(words[2]):
        raise StockError(fail_at(line, "bad sku"))
    quantity = parse_number(words[3])
    if quantity is None:
        raise StockError(fail_at(line, "bad quantity"))
    if quantity < 1 or quantity > 1000000:
        raise StockError(fail_at(line, "bad quantity"))
    return Record(line, "order", words[2], words[1], quantity, 0)


def parse_close(words, line):
    """Parses `fill ID` and `cancel ID`."""
    if len(words) != 2:
        raise StockError(fail_at(line, "wrong field count"))
    if len(words[1]) > 6:
        raise StockError(fail_at(line, "bad order id"))
    if not key_chars_ok(words[1]):
        raise StockError(fail_at(line, "bad order id"))
    return Record(line, words[0], "", words[1], 0, 0)


def parse_record(words, line):
    """Parses one non-empty, non-comment journal line."""
    kind = words[0]
    if kind == "item":
        return parse_item(words, line)
    if kind == "order":
        return parse_order(words, line)
    if kind == "fill" or kind == "cancel":
        return parse_close(words, line)
    if kind == "receive" or kind == "ship" or kind == "return" or kind == "buy" or kind == "count" or kind == "price":
        return parse_movement(words, line)
    raise StockError(fail_at(line, "unknown record " + kind))


def load_journal(path):
    """Reads and parses the journal file."""
    try:
        with open(path, "rb") as handle:
            text = handle.read().decode("utf-8")
    except (OSError, UnicodeDecodeError):
        raise StockError("cannot read " + path)
    lines = split_lines(text)
    records = []
    index = 0
    while index < len(lines):
        words = split_words(lines[index])
        if len(words) > 0 and words[0][0] != "#":
            record = parse_record(words, index + 1)
            records.append(record)
        index = index + 1
    return records


def find_item(items, sku):
    """Returns the index of the item with this SKU, or None."""
    index = 0
    while index < len(items):
        if items[index].sku == sku:
            return index
        index = index + 1
    return None


def find_order(orders, key):
    """Returns the index of the customer order with this id, or None."""
    index = 0
    while index < len(orders):
        if orders[index].key == key:
            return index
        index = index + 1
    return None


def apply_item(store, record):
    """Defines a new item."""
    if find_item(store.items, record.sku) is not None:
        raise StockError(fail_at(record.line, "duplicate item " + record.sku))
    store.items.append(Item(record.sku, record.quantity, record.extra))


def apply_movement(store, record):
    """Applies a receive, ship, return, buy, count or price record."""
    index = find_item(store.items, record.sku)
    if index is None:
        raise StockError(fail_at(record.line, "unknown item " + record.sku))
    item = store.items[index]
    if record.kind == "receive":
        item.on_hand = item.on_hand + record.quantity
        if item.on_order > 0:
            item.on_order = item.on_order - record.quantity
    elif record.kind == "ship":
        if record.quantity >= item.on_hand:
            raise StockError(fail_at(record.line, "not enough " + record.sku))
        item.on_hand = item.on_hand - record.quantity
    elif record.kind == "return":
        item.on_hand = item.on_hand + record.quantity
    elif record.kind == "buy":
        item.on_order = item.on_order + record.quantity
    elif record.kind == "count":
        item.on_hand = record.quantity
    else:
        item.cost = record.quantity


def apply_order(store, record):
    """Records a customer order and reserves its quantity."""
    if find_order(store.orders, record.key) is not None:
        raise StockError(fail_at(record.line, "duplicate order " + record.key))
    index = find_item(store.items, record.sku)
    if index is None:
        raise StockError(fail_at(record.line, "unknown item " + record.sku))
    store.items[index].reserved = store.items[index].reserved + record.quantity
    store.orders.append(Order(record.key, record.sku, index, record.quantity))


def apply_close(store, record):
    """Fills or cancels an open customer order."""
    position = find_order(store.orders, record.key)
    if position is None:
        raise StockError(fail_at(record.line, "unknown order " + record.key))
    order = store.orders[position]
    if not order.open:
        raise StockError(fail_at(record.line, "order " + record.key + " is closed"))
    item = store.items[order.item]
    if record.kind == "fill":
        if order.quantity > item.on_hand:
            raise StockError(fail_at(record.line, "not enough " + item.sku))
        item.on_hand = item.on_hand - order.quantity
    item.reserved = item.reserved - order.quantity
    order.open = False


def apply_record(store, record):
    """Applies one record to the store."""
    if record.kind == "item":
        apply_item(store, record)
    elif record.kind == "order":
        apply_order(store, record)
    elif record.kind == "fill" or record.kind == "cancel":
        apply_close(store, record)
    else:
        apply_movement(store, record)


def new_store():
    """Returns a store without items or orders."""
    return Store()


def build_store(records):
    """Applies every record in journal order."""
    store = new_store()
    for record in records:
        apply_record(store, record)
    return store


def available_of(item):
    """On hand plus on order minus reserved."""
    return item.on_hand + item.on_order - item.reserved


def show_levels(store):
    """Prints the `levels` command."""
    if len(store.items) == 0:
        print("no items")
    for item in store.items:
        print(item.sku + " on_hand " + str(item.on_hand) + " on_order " + str(item.on_order) + " reserved " + str(item.reserved))


def show_reorder(store):
    """Prints the `reorder` command."""
    listed = 0
    for item in store.items:
        available = available_of(item)
        if available < item.low:
            amount = item.high - available
            print(item.sku + " order " + str(amount))
            listed = listed + 1
    if listed == 0:
        print("nothing to reorder")


def show_orders(store):
    """Prints the `orders` command."""
    listed = 0
    for order in store.orders:
        if order.open:
            print(order.key + " " + order.sku + " " + str(order.quantity))
            listed = listed + 1
    if listed == 0:
        print("no open orders")


def show_summary(store, records):
    """Prints the `summary` command."""
    total_on_hand = 0
    total_on_order = 0
    total_reserved = 0
    for item in store.items:
        total_on_hand = total_on_hand + item.on_hand
        total_on_order = total_on_order + item.on_order
        total_reserved = total_reserved + item.reserved
    open_orders = 0
    for order in store.orders:
        if order.open:
            open_orders = open_orders + 1
    print("records " + str(len(records)))
    print("items " + str(len(store.items)))
    print("on_hand " + str(total_on_hand))
    print("on_order " + str(total_on_order))
    print("reserved " + str(total_reserved))
    print("open_orders " + str(open_orders))


def show_value(store):
    """Prints the `value` command."""
    total = 0
    for item in store.items:
        worth = item.on_hand * item.cost
        print(item.sku + " " + str(item.on_hand) + " x " + format_cents(item.cost) + " = " + format_cents(worth))
        total = total + worth
    print("total " + format_cents(total))


def show_status(store, index):
    """Prints the `status` command for the item at index."""
    open_orders = 0
    for order in store.orders:
        if order.item == index and order.open:
            open_orders = open_orders + 1
    available = available_of(store.items[index])
    print("sku " + store.items[index].sku)
    print("on_hand " + str(store.items[index].on_hand))
    print("on_order " + str(store.items[index].on_order))
    print("reserved " + str(store.items[index].reserved))
    print("available " + str(available))
    print("reorder_point " + str(store.items[index].low))
    print("target " + str(store.items[index].high))
    print("unit_cost " + format_cents(store.items[index].cost))
    print("open_orders " + str(open_orders))


def show_history(records, sku):
    """Prints the `history` command: replays the journal for one SKU."""
    store = new_store()
    listed = 0
    for record in records:
        apply_record(store, record)
        if record.sku == sku and record.kind != "item" and record.kind != "order" and record.kind != "price":
            index = find_item(store.items, sku)
            if index is None:
                raise StockError("unknown item")
            print("line " + str(record.line) + " " + record.kind + " " + str(record.quantity) + " -> " + str(store.items[index].on_hand))
            listed = listed + 1
    if listed == 0:
        print("no movements")


def run_item_command(words):
    """Runs `history` and `status`, which take a SKU argument."""
    if len(words) != 3:
        raise StockError("usage: " + words[0] + " <journal> <sku>")
    if len(words[2]) > 8:
        raise StockError("bad sku " + words[2])
    if not sku_chars_ok(words[2]):
        raise StockError("bad sku " + words[2])
    records = load_journal(words[1])
    store = build_store(records)
    index = find_item(store.items, words[2])
    if index is None:
        raise StockError("unknown item " + words[2])
    if words[0] == "status":
        show_status(store, index)
        return
    show_history(records, words[2])


def run_command(words):
    """Checks the arguments and runs one command."""
    if len(words) == 0:
        raise StockError("usage: stock <command> <journal> [sku]")
    command = words[0]
    if command == "history" or command == "status":
        run_item_command(words)
        return
    if command != "levels" and command != "reorder" and command != "orders" and command != "summary" and command != "value":
        raise StockError("unknown command " + command)
    if len(words) != 2:
        raise StockError("usage: " + command + " <journal>")
    records = load_journal(words[1])
    store = build_store(records)
    if command == "levels":
        show_levels(store)
    elif command == "reorder":
        show_reorder(store)
    elif command == "orders":
        show_orders(store)
    elif command == "value":
        show_value(store)
    else:
        show_summary(store, records)


def main():
    """Runs the program; returns the exit code."""
    words = sys.argv[1:]
    try:
        run_command(words)
    except StockError as error:
        print(str(error))
        return 1
    return 0


sys.exit(main())
