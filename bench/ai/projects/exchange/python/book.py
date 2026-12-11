# book: the state of the exchange (orders, price levels, instruments, accounts) and the
# price-level operations. The rules are stated once, in commands.py.

OPEN = ("new", "stop-waiting", "resting", "partially-filled")
IN_BOOK = ("resting", "partially-filled")
FINISHED = ("filled", "cancelled", "expired", "rejected")


class Order:
    def __init__(self, oid, account, side, sym, qty, price):
        self.id = oid
        self.account = account
        self.side = side      # "buy" or "sell"
        self.sym = sym
        self.qty = qty        # filled plus remaining
        self.price = price    # 0 for a market order
        self.stop = 0         # 0 when it is not a stop order
        self.tif = "GTC"
        self.display = 0      # 0 when it is not an iceberg
        self.expire = 0       # 0 when it never expires
        self.cap = price      # the stated price; a pegged order's price follows the mark
        self.peg = -1         # the peg offset; -1 when it is not pegged
        self.min_qty = 0      # the minimum quantity at activation; 0 when there is none
        self.filled = 0
        self.visible = 0      # the quantity shown in its level
        self.reserved = 0     # what it still reserves (USD for a buy, the base for a sell)
        self.seq = 0          # time priority: smaller is earlier
        self.status = "new"

    def remaining(self):
        return self.qty - self.filled

    def kind(self):
        if self.stop > 0:
            return "stop-limit" if self.price > 0 else "stop-market"
        return "limit" if self.price > 0 else "market"

    def asset(self):
        return "USD" if self.side == "buy" else self.sym


class Instrument:
    def __init__(self, sym, ref):
        self.sym = sym
        self.ref = ref
        self.last = 0         # 0 before the first trade
        self.phase = "closed"
        self.maker = 0
        self.taker = 0
        self.bids = {}        # price -> order ids in time order
        self.asks = {}

    def mark(self):
        return self.last if self.last > 0 else self.ref

    def levels(self, side):
        return self.bids if side == "buy" else self.asks


class Account:
    def __init__(self, name):
        self.name = name
        self.balances = {}
        self.reserved = {}
        self.positions = {}
        self.debt = 0
        self.carried = 0      # the interest remainder, in units of 1/10000000 USD
        self.status = "active"
        self.limits = {}      # sym -> position limit; a sym without one has no limit


class Exchange:
    def __init__(self):
        self.instruments = {}
        self.accounts = {}
        self.orders = {}
        self.trades = []      # the trade lines
        self.next_order = 0
        self.next_seq = 0
        self.clock = 0
        self.fees = 0         # USD collected
        self.supply = {}      # asset -> deposits + borrows - withdrawals - repays
        self.interest = 0     # the borrow interest rate: basis points per 1,000 time units


def opposite(side):
    return "sell" if side == "buy" else "buy"


def best_price(inst, side):
    """The best price of the levels of `side`: the highest bid or the lowest ask."""
    levels = inst.levels(side)
    if not levels:
        return None
    return max(levels) if side == "buy" else min(levels)


def crosses(order, price):
    """Whether `order` trades with a level of the other side at `price`."""
    if order.price == 0:
        return True
    if order.side == "buy":
        return price <= order.price
    return price >= order.price


def level_add(ex, inst, order):
    """Puts `order` at the back of its level with a new sequence number."""
    ex.next_seq += 1
    order.seq = ex.next_seq
    levels = inst.levels(order.side)
    if order.price not in levels:
        levels[order.price] = []
    levels[order.price].append(order.id)


def level_remove(inst, order):
    levels = inst.levels(order.side)
    ids = levels[order.price]
    ids.remove(order.id)
    if not ids:
        del levels[order.price]


def first_order(ex, inst, side):
    """The first order of the best level of `side`, or None."""
    price = best_price(inst, side)
    if price is None:
        return None
    return ex.orders[inst.levels(side)[price][0]]


def show(order):
    """The visible quantity of an order in a level: min(display, remaining) or remaining."""
    if order.display > 0:
        return min(order.display, order.remaining())
    return order.remaining()


def open_orders(ex, sym=None, account=None):
    """The open orders, in id order, of one instrument or one account (or all)."""
    found = []
    for oid in sorted(ex.orders):
        order = ex.orders[oid]
        if order.status not in OPEN:
            continue
        if sym is not None and order.sym != sym:
            continue
        if account is not None and order.account != account:
            continue
        found.append(order)
    return found


def pegged_orders(ex, sym):
    """The pegged orders of one instrument that are in its book, in id order."""
    return [order for order in open_orders(ex, sym=sym) if order.peg >= 0 and order.status in IN_BOOK]
