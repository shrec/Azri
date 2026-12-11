# commands: the command script and its dispatch. Every rule of the exchange is stated
# here once; the other modules implement it.
#
# RUN
# `main <script>` runs the command script <script> and prints to stdout. Without exactly
# one argument it prints "usage: main <script>" and exits 2; when it cannot read the
# script it prints "cannot read <script>" and exits 1; otherwise it exits 0.
# Each line loses one trailing CR and is split at spaces into tokens (empty tokens are
# dropped). A line without tokens, or whose first token starts with '#', is skipped;
# every other line is one command. A refused command prints exactly one line
# "error: <reason>" and changes nothing. After every command, refused or not, the
# account statuses are recomputed (RISK).
#
# VALUES
# A number is 1 to 10 digits 0-9 (no sign) within the bounds of its field, else
# "bad number <token>": price, stop and reference 1..1000000; quantity and display
# 1..1000000; amount 1..1000000000; order id 1..1000000000; fee 0..1000 basis points;
# clock time 0..1000000000; expire 1..1000000000; peg offset and position limit
# 0..1000000; interest rate 0..10000 basis points. All arithmetic is on integers; every
# division divides a non-negative value and rounds down.
# A symbol is 1-8 letters A-Z other than USD; an account or snapshot name is 1-16
# letters a-z; anything else in their place is "bad name <token>". The assets are USD
# and the instrument symbols. Arguments are checked left to right and the first failure
# is the reason. An unknown first token is "unknown command <token>"; a wrong number of
# tokens is "usage: <usage>", the usage as written below. Names that do not exist are
# "unknown account <name>", "unknown instrument <sym>", "unknown order <id>".
#
# COMMANDS (usage: output)
# instrument <sym> <ref>: "ok". A new instrument with base asset <sym> and quote asset
#   USD, reference price <ref>, phase closed, fees 0 0 and no last price.
#   "instrument <sym> exists".
# fees <sym> <maker> <taker>: "ok". The maker and taker fees in basis points; refused
#   with "instrument <sym> has open orders" while the instrument has an open order.
# phase <sym> <phase>: "phase <sym> <phase>", then the lines of the transition (PHASES).
#   A phase other than closed, auction, continuous, halted is "bad phase <token>".
# account <name>: "ok". A new account: status active, debt 0. "account <name> exists".
# deposit <name> <asset> <amount>: "ok". Any other asset is "unknown asset <token>".
# withdraw <name> <asset> <amount>: "ok". Needs available >= amount ("insufficient
#   <asset>"); with debt > 0 the account must stay active ("margin refused"), the
#   asset valued as in RISK.
# borrow <name> <amount>: "ok". USD balance and debt grow by amount; the account must
#   stay active ("margin refused").
# repay <name> <amount>: "ok". amount <= debt ("repay exceeds debt") and <= available
#   USD ("insufficient USD"); USD balance and debt shrink by amount.
# limit <name> <sym> <qty>: "ok". Sets the position limit of the account in the
#   instrument, qty 0..1000000, replacing an earlier one. It is checked when an order is
#   activated (ORDERS) and changes no order already open. Without a limit an account has
#   no limit.
# buy <name> <sym> <qty> <price>|market [options], and sell likewise: ORDERS.
# cancel <id>: "order <id> cancelled"; only an open order ("order <id> is <status>").
# amend <id> <qty> <price>: AMEND.
# clock <time>: "clock <time>", then the interest lines (RISK), then "order <id> expired"
#   for every open order whose expire is <= time, in id order. time < clock is "clock
#   goes back". The clock starts at 0.
# interest <bps>: "ok". Sets the borrow interest rate, bps 0..10000 basis points per
#   1,000 time units, replacing the earlier one; it starts at 0 and counts from the next
#   clock on (RISK).
# snapshot <name>: "snapshot <name>". It saves a deep copy of the whole state (not the
#   snapshots), the position limits, the pegs and minimums of orders, the interest rate
#   and the remainders of the accounts included; a name saved again is replaced.
# restore <name>: "restore <name>". The state becomes a deep copy of the snapshot (so the
#   limits, the rate, the remainders and the clock are those of the snapshot);
#   "unknown snapshot <name>".
# book <sym>, trades, portfolio <name>, order <id>, audit: REPORTS.
#
# ORDERS
# Options, in any order, each at most once: tif=GTC|IOC|FOK (default GTC),
# display=<qty> (an iceberg, at most qty), stop=<price> (a stop order),
# expire=<time>. tif and display need a price, not market. Anything else is
# "bad option <token>". Kinds: limit, market, stop-limit (a price and a stop),
# stop-market (market and a stop).
# Two more options: peg=<offset> (a pegged order) and min=<qty> (a minimum quantity,
# 1 to the order's qty). peg needs a price, not market, and cannot go with stop=; min
# cannot go with tif=FOK; of two options that cannot go together the later token is the
# "bad option <token>". A buy or sell has 5 to 11 tokens.
# An order that passes these checks takes the next order id (from 1) and stays in the
# order index. The first of these that holds rejects it, "order <id> rejected: <reason>":
# the account is liquidating ("account liquidating"); it is margin-call and the order a
# buy ("account in margin call"); the phase is closed ("market closed"); expire <= clock
# ("already expired"); the phase is auction, it is no stop order, and it is market or
# IOC or FOK ("needs continuous trading"). Otherwise a stop order prints "order <id>
# stop-waiting" and the stop check runs; in the halted phase the order is queued,
# "order <id> new"; anything else is activated.
# Activation (at entry, at a trigger, at the resume of a halt) ends with the line
# "order <id> <status>". It starts by pricing a pegged order (below). The two account
# checks above reject it again; then it is rejected "position limit" when its account
# has a limit in the instrument and, for a buy, the account's position + the quantity
# left of its other open buy orders in the instrument + the quantity left of the order is
# more than the limit (for a sell the same with the position negated and the open sell
# orders). It reserves: a limit buy price*qty + price*qty*max(maker, taker)/10000 USD, a
# market buy all available USD (more than 0), a sell qty of the base; available =
# balance - reserved, and too little is "rejected: insufficient funds". In the auction
# it rests. In continuous trading a FOK order is cancelled, with no trade, unless the
# remaining quantity of the crossing orders of other accounts covers it; an order with
# min is cancelled the same way ("order <id> cancelled") unless that quantity covers
# min; then the order matches. min is checked at activation only.
# After matching: nothing left is filled; a GTC limit rests at the back of its level
# (resting, or partially-filled after a fill); anything else is cancelled. A finished
# order (filled, cancelled, expired, rejected) releases what it still reserves.
# Matching: while the order has quantity left and the best level of the other side
# crosses it (best ask <= buy price, best bid >= sell price; a market order crosses
# every level), the first order R of that level, in time order:
#   R of the same account is cancelled, "order <R> cancelled" (self-trade
#   prevention), and matching goes on;
#   q = min(quantity left, R's visible quantity); a market buy lowers q to the largest
#   whose cost p*q + p*q*taker/10000 its reservation still pays, and q = 0 ends it;
#   q trades at R's price, R the maker and the order the taker. An iceberg R left with
#   quantity but none visible shows min(display, left) and moves to the back of its
#   level, losing its time priority; matching goes on in the same sweep.
# Settlement of q at p: n = p*q; each side's fee is n*bps/10000 with the bps of its
# role; the buyer pays n + fee USD out of its reservation and gets q of the base; the
# seller gives q of the base out of its reservation and gets n - fee USD; the fees go to
# the exchange; positions change by +q and -q; the last price becomes p; the line is
# "trade <n> <sym> <q>@<p> buy <id> sell <id> fees <buyer fee> <seller fee>", trades
# numbered from 1.
# Stop check, in continuous trading only: the stop-waiting order of the instrument with
# the smallest id whose stop holds (a buy when mark >= stop, a sell when mark <= stop)
# prints "order <id> triggered" and is activated as its limit or market order; this
# repeats until none holds (a cascade). It runs after a stop order enters, after every
# activation at entry or resume, after an amend, after an uncross and at a resume.
# Pegged orders: a pegged order's price is, for a buy, min(stated price, mark - offset)
# and, for a sell, max(stated price, mark + offset), never below 1. It is computed when
# its activation starts (a rejected order shows it); before that the order has its stated
# price, and in the auction and halted phases it is not computed again. In continuous
# trading the price is computed again by re-pricing, which opens every round of the stop
# check, so it runs after the matching of an order ends and after an uncross, before a
# trigger is looked for. A pass visits the pegged orders of the instrument in the book
# (resting or partially-filled) in id order, each priced with the mark of its turn (one
# that has left the book is skipped), and passes repeat until one changes no price. An
# order whose price changes needs the reservation of its quantity left at the new price:
# with less available (what it reserves itself counts as available) it is cancelled,
# "order <id> cancelled"; else it leaves its level, losing its time priority, reserves
# for the new price, prints "order <id> repriced <price>" and enters again like a new
# order with its id: it matches as taker, then the line "order <id> <status>". Its
# status stays as it was until that line. Re-pricing repeats neither the two account
# checks nor the position limit. order <id> and book show the current price and do not
# mark a pegged order.
#
# AMEND
# The order must be resting or partially-filled ("order <id> is <status>"), the phase
# auction or continuous ("amend needs auction or continuous") and the order not pegged
# ("order <id> is pegged"); qty is the new
# quantity left. The same price with qty <= left keeps the time priority: visible =
# min(visible, qty) and the reservation shrinks to that of the new quantity. Anything
# else loses it: the order leaves its level, reserves for the new price and quantity
# (too little available is "insufficient funds", and the order stays unchanged), and
# enters again like a new order with its id (in continuous trading it matches as
# taker). The lines: "order <id> amended", any trades, "order <id> <status>". An amend
# repeats neither the two account checks nor the position limit.
#
# PHASES
# Allowed moves: closed -> auction; auction -> continuous; continuous -> halted,
# auction or closed; halted -> continuous. Any other is "cannot go from <a> to <b>".
# An instrument starts closed. Auction -> continuous uncrosses the book: for each
# distinct price P of its orders, B = quantity left of the buys at >= P and S of the
# sells at <= P; the price with the largest min(B, S) wins, then the smallest |B - S|,
# then the smallest |P - mark|, then the lower price. It prints "uncross <sym> <P>
# <volume>", or "uncross <sym> none" when the volume is 0. Then the best buy (highest
# price, then time) and the best sell (lowest price, then time), while they are at P
# or better, trade min(their quantities left, volume still to trade) at P, both paying
# the maker fee; when both belong to one account the one with the larger id is
# cancelled instead. A filled order leaves the book; the others keep their priority and
# show min(display, left). The uncross ignores min and uses the prices pegged orders
# have. Then the stop check. In the halted phase nothing matches, no stop triggers and
# no pegged order is priced again; orders are queued. Halted -> continuous runs the stop
# check, then activates each queued order in id order.
#
# RISK
# mark = the last price, or the reference price before the first trade. equity = USD
# balance + the sum over instruments of base balance * mark - debt. Status: active when
# debt = 0 or 2*equity >= debt; else margin-call when 4*equity >= debt; else
# liquidating. Accounts are recomputed in name order; a change prints "account <name>
# <status>", and an account that becomes liquidating has each of its open orders
# cancelled in id order ("order <id> cancelled").
# Interest: one rate for the whole exchange, set by interest <bps> (0 at the start). An
# accepted clock <time> accrues it after its line "clock <time>" and before any order
# expires: dt = time - the clock before the command; for each account in name order,
# whatever its status, total = debt*rate*dt + carried; accrued = total / 10000000
# (rounded down: the rate is per 1,000 time units, 10000*1000); carried = total -
# accrued*10000000; debt grows by accrued; when accrued > 0 the line "interest <name>
# <accrued>". The debt and the rate are those when the clock command runs: the rate
# counts for the whole dt, and a new rate counts from the next clock on. carried (0 for a
# new account) stays with its account, also while its debt is 0, and is never dropped.
# A refused clock accrues nothing; a clock to the same time has dt = 0. The USD balance
# does not change, so the conservation check of audit is unchanged (debt is not a
# balance). portfolio shows the debt with its interest and not carried. The recompute of
# statuses after the command runs after the accrual and the expiries, so interest can
# start a margin call or a liquidation, which cancels open orders as above; nothing else
# in RISK changes. No script lets a debt exceed 10^15 (1000000000000000), the bound up to
# which Python and C++ give the same numbers.
#
# REPORTS
# book <sym>: "book <sym> <phase> last <price>|none", then every ask level from the
#   highest price down, then every bid level from the highest price down, each
#   "ask|bid <price> <visible total>: <id>/<visible> ..." in time order.
# trades: every trade line so far, or "no trades".
# portfolio <name>: "portfolio <name> <status> equity <e> debt <d>"; per asset in name
#   order with a non-zero balance or reservation "<asset> <balance> reserved <r>"; per
#   non-zero position "position <sym> <n>"; "open <id> ..." or "open none".
# order <id>: "order <id> <account> <side> <sym> <kind> qty <qty> filled <filled> price
#   <price>|market <status>"; qty is filled plus left.
# audit: "audit <check> pass|fail" for conservation (per asset the balances, plus the
#   fees for USD, equal deposits + borrows - withdrawals - repays), reservations (each
#   is between 0 and its balance), uncrossed (no continuous book has best bid >= best
#   ask) and index (every resting or partially-filled order is in exactly one level,
#   the one of its side and price, and every level entry is such an order).
# Open orders: new, stop-waiting, resting, partially-filled.

import copy

from accounts import add_balance, add_supply, available, close_order
from book import IN_BOOK, OPEN, Account, Exchange, Instrument, Order, open_orders
from matching import amend
from phases import PHASES, activate_checked, advance_clock, check_stops, set_phase
from report import audit_lines, book_lines, order_line, portfolio_lines, trades_lines
from risk import asset_value, stays_active, update_statuses

PRICE = (1, 1000000)
QTY = (1, 1000000)
AMOUNT = (1, 1000000000)
ORDER_ID = (1, 1000000000)
FEE = (0, 1000)
TIME = (0, 1000000000)
EXPIRE = (1, 1000000000)
PEG = (0, 1000000)
LIMIT = (0, 1000000)
RATE = (0, 10000)
OPTIONS = ("tif", "display", "stop", "expire", "peg", "min")
DIGITS = "0123456789"

USAGE = {
    "instrument": ("instrument <sym> <ref>", 3, 3),
    "fees": ("fees <sym> <maker> <taker>", 4, 4),
    "phase": ("phase <sym> <phase>", 3, 3),
    "account": ("account <name>", 2, 2),
    "deposit": ("deposit <name> <asset> <amount>", 4, 4),
    "withdraw": ("withdraw <name> <asset> <amount>", 4, 4),
    "borrow": ("borrow <name> <amount>", 3, 3),
    "repay": ("repay <name> <amount>", 3, 3),
    "limit": ("limit <name> <sym> <qty>", 4, 4),
    "buy": ("buy <name> <sym> <qty> <price>|market [options]", 5, 11),
    "sell": ("sell <name> <sym> <qty> <price>|market [options]", 5, 11),
    "cancel": ("cancel <id>", 2, 2),
    "amend": ("amend <id> <qty> <price>", 4, 4),
    "clock": ("clock <time>", 2, 2),
    "interest": ("interest <bps>", 2, 2),
    "snapshot": ("snapshot <name>", 2, 2),
    "restore": ("restore <name>", 2, 2),
    "book": ("book <sym>", 2, 2),
    "trades": ("trades", 1, 1),
    "portfolio": ("portfolio <name>", 2, 2),
    "order": ("order <id>", 2, 2),
    "audit": ("audit", 1, 1),
}


class Refused(Exception):
    """A refused command; its text is the reason of the error line."""


class Session:
    def __init__(self):
        self.ex = Exchange()
        self.snapshots = {}


def number(token, bounds):
    if not 1 <= len(token) <= 10 or any(c not in DIGITS for c in token):
        raise Refused(f"bad number {token}")
    value = int(token)
    if value < bounds[0] or value > bounds[1]:
        raise Refused(f"bad number {token}")
    return value


def is_symbol(token):
    return 1 <= len(token) <= 8 and all("A" <= c <= "Z" for c in token) and token != "USD"


def is_name(token):
    return 1 <= len(token) <= 16 and all("a" <= c <= "z" for c in token)


def symbol(ex, token):
    if not is_symbol(token):
        raise Refused(f"bad name {token}")
    if token not in ex.instruments:
        raise Refused(f"unknown instrument {token}")
    return ex.instruments[token]


def account(ex, token):
    if not is_name(token):
        raise Refused(f"bad name {token}")
    if token not in ex.accounts:
        raise Refused(f"unknown account {token}")
    return ex.accounts[token]


def asset(ex, token):
    if token != "USD" and token not in ex.instruments:
        raise Refused(f"unknown asset {token}")
    return token


def order_of(ex, token):
    oid = number(token, ORDER_ID)
    if oid not in ex.orders:
        raise Refused(f"unknown order {oid}")
    return ex.orders[oid]


def snapshot_name(token):
    if not is_name(token):
        raise Refused(f"bad name {token}")
    return token


def cmd_instrument(session, args, out):
    ex = session.ex
    if not is_symbol(args[0]):
        raise Refused(f"bad name {args[0]}")
    if args[0] in ex.instruments:
        raise Refused(f"instrument {args[0]} exists")
    ref = number(args[1], PRICE)
    ex.instruments[args[0]] = Instrument(args[0], ref)
    out.append("ok")


def cmd_fees(session, args, out):
    ex = session.ex
    inst = symbol(ex, args[0])
    maker = number(args[1], FEE)
    taker = number(args[2], FEE)
    if open_orders(ex, sym=inst.sym):
        raise Refused(f"instrument {inst.sym} has open orders")
    inst.maker = maker
    inst.taker = taker
    out.append("ok")


def cmd_phase(session, args, out):
    inst = symbol(session.ex, args[0])
    if args[1] not in PHASES:
        raise Refused(f"bad phase {args[1]}")
    reason = set_phase(session.ex, inst, args[1], out)
    if reason is not None:
        raise Refused(reason)


def cmd_account(session, args, out):
    ex = session.ex
    if not is_name(args[0]):
        raise Refused(f"bad name {args[0]}")
    if args[0] in ex.accounts:
        raise Refused(f"account {args[0]} exists")
    ex.accounts[args[0]] = Account(args[0])
    out.append("ok")


def cmd_deposit(session, args, out):
    ex = session.ex
    acct = account(ex, args[0])
    name = asset(ex, args[1])
    amount = number(args[2], AMOUNT)
    add_balance(acct, name, amount)
    add_supply(ex, name, amount)
    out.append("ok")


def cmd_withdraw(session, args, out):
    ex = session.ex
    acct = account(ex, args[0])
    name = asset(ex, args[1])
    amount = number(args[2], AMOUNT)
    if available(acct, name) < amount:
        raise Refused(f"insufficient {name}")
    if acct.debt > 0 and not stays_active(ex, acct, -asset_value(ex, name, amount), 0):
        raise Refused("margin refused")
    add_balance(acct, name, -amount)
    add_supply(ex, name, -amount)
    out.append("ok")


def cmd_borrow(session, args, out):
    ex = session.ex
    acct = account(ex, args[0])
    amount = number(args[1], AMOUNT)
    if not stays_active(ex, acct, 0, amount):
        raise Refused("margin refused")
    add_balance(acct, "USD", amount)
    acct.debt += amount
    add_supply(ex, "USD", amount)
    out.append("ok")


def cmd_repay(session, args, out):
    ex = session.ex
    acct = account(ex, args[0])
    amount = number(args[1], AMOUNT)
    if amount > acct.debt:
        raise Refused("repay exceeds debt")
    if amount > available(acct, "USD"):
        raise Refused("insufficient USD")
    add_balance(acct, "USD", -amount)
    acct.debt -= amount
    add_supply(ex, "USD", -amount)
    out.append("ok")


def cmd_limit(session, args, out):
    ex = session.ex
    acct = account(ex, args[0])
    inst = symbol(ex, args[1])
    acct.limits[inst.sym] = number(args[2], LIMIT)
    out.append("ok")


def option_value(key, value, qty, price, token):
    if key == "tif":
        if value not in ("GTC", "IOC", "FOK") or price == 0:
            raise Refused(f"bad option {token}")
        return value
    bounds = {"display": QTY, "stop": PRICE, "expire": EXPIRE, "peg": PEG, "min": QTY}[key]
    try:
        result = number(value, bounds)
    except Refused:
        raise Refused(f"bad option {token}") from None
    if key == "display" and (price == 0 or result > qty):
        raise Refused(f"bad option {token}")
    if (key == "peg" and price == 0) or (key == "min" and result > qty):
        raise Refused(f"bad option {token}")
    return result


def parse_options(tokens, qty, price):
    options = {}
    for token in tokens:
        key, sep, value = token.partition("=")
        if sep != "=" or key not in OPTIONS or key in options:
            raise Refused(f"bad option {token}")
        options[key] = option_value(key, value, qty, price, token)
        if ("peg" in options and "stop" in options) or (
                "min" in options and options.get("tif") == "FOK"):
            raise Refused(f"bad option {token}")
    return options


def entry_refusal(ex, inst, acct, order):
    if acct.status == "liquidating":
        return "account liquidating"
    if acct.status == "margin-call" and order.side == "buy":
        return "account in margin call"
    if inst.phase == "closed":
        return "market closed"
    if 0 < order.expire <= ex.clock:
        return "already expired"
    if inst.phase == "auction" and order.stop == 0 and (order.price == 0 or order.tif != "GTC"):
        return "needs continuous trading"
    return None


def cmd_order(session, side, args, out):
    ex = session.ex
    acct = account(ex, args[0])
    inst = symbol(ex, args[1])
    qty = number(args[2], QTY)
    price = 0 if args[3] == "market" else number(args[3], PRICE)
    options = parse_options(args[4:], qty, price)
    ex.next_order += 1
    order = Order(ex.next_order, acct.name, side, inst.sym, qty, price)
    order.tif = options.get("tif", "GTC")
    order.display = options.get("display", 0)
    order.stop = options.get("stop", 0)
    order.expire = options.get("expire", 0)
    order.peg = options.get("peg", -1)
    order.min_qty = options.get("min", 0)
    ex.orders[order.id] = order
    reason = entry_refusal(ex, inst, acct, order)
    if reason is not None:
        order.status = "rejected"
        out.append(f"order {order.id} rejected: {reason}")
    elif order.stop > 0:
        order.status = "stop-waiting"
        out.append(f"order {order.id} stop-waiting")
        check_stops(ex, inst, out)
    elif inst.phase == "halted":
        out.append(f"order {order.id} new")
    else:
        activate_checked(ex, order, out)


def cmd_cancel(session, args, out):
    order = order_of(session.ex, args[0])
    if order.status not in OPEN:
        raise Refused(f"order {order.id} is {order.status}")
    close_order(session.ex, order, "cancelled")
    out.append(f"order {order.id} cancelled")


def cmd_amend(session, args, out):
    ex = session.ex
    order = order_of(ex, args[0])
    qty = number(args[1], QTY)
    price = number(args[2], PRICE)
    if order.status not in IN_BOOK:
        raise Refused(f"order {order.id} is {order.status}")
    inst = ex.instruments[order.sym]
    if inst.phase not in ("auction", "continuous"):
        raise Refused("amend needs auction or continuous")
    if order.peg >= 0:
        raise Refused(f"order {order.id} is pegged")
    reason = amend(ex, order, qty, price, out)
    if reason is not None:
        raise Refused(reason)
    check_stops(ex, inst, out)


def cmd_clock(session, args, out):
    time = number(args[0], TIME)
    if time < session.ex.clock:
        raise Refused("clock goes back")
    advance_clock(session.ex, time, out)


def cmd_interest(session, args, out):
    session.ex.interest = number(args[0], RATE)
    out.append("ok")


def cmd_snapshot(session, args, out):
    name = snapshot_name(args[0])
    session.snapshots[name] = copy.deepcopy(session.ex)
    out.append(f"snapshot {name}")


def cmd_restore(session, args, out):
    name = snapshot_name(args[0])
    if name not in session.snapshots:
        raise Refused(f"unknown snapshot {name}")
    session.ex = copy.deepcopy(session.snapshots[name])
    out.append(f"restore {name}")


def cmd_book(session, args, out):
    out.extend(book_lines(session.ex, symbol(session.ex, args[0])))


def cmd_trades(session, args, out):
    out.extend(trades_lines(session.ex))


def cmd_portfolio(session, args, out):
    out.extend(portfolio_lines(session.ex, account(session.ex, args[0])))


def cmd_order_report(session, args, out):
    out.append(order_line(order_of(session.ex, args[0])))


def cmd_audit(session, args, out):
    out.extend(audit_lines(session.ex))


HANDLERS = {
    "instrument": cmd_instrument,
    "fees": cmd_fees,
    "phase": cmd_phase,
    "account": cmd_account,
    "deposit": cmd_deposit,
    "withdraw": cmd_withdraw,
    "borrow": cmd_borrow,
    "repay": cmd_repay,
    "limit": cmd_limit,
    "buy": lambda session, args, out: cmd_order(session, "buy", args, out),
    "sell": lambda session, args, out: cmd_order(session, "sell", args, out),
    "cancel": cmd_cancel,
    "amend": cmd_amend,
    "clock": cmd_clock,
    "interest": cmd_interest,
    "snapshot": cmd_snapshot,
    "restore": cmd_restore,
    "book": cmd_book,
    "trades": cmd_trades,
    "portfolio": cmd_portfolio,
    "order": cmd_order_report,
    "audit": cmd_audit,
}


def run_command(session, tokens, out):
    if tokens[0] not in USAGE:
        raise Refused(f"unknown command {tokens[0]}")
    usage, low, high = USAGE[tokens[0]]
    if not low <= len(tokens) <= high:
        raise Refused(f"usage: {usage}")
    HANDLERS[tokens[0]](session, tokens[1:], out)


def run_script(text):
    """Runs every command of the script text; the output lines."""
    session = Session()
    out = []
    for line in text.split("\n"):
        if line.endswith("\r"):
            line = line[:-1]
        tokens = [token for token in line.split(" ") if token]
        if not tokens or tokens[0].startswith("#"):
            continue
        try:
            run_command(session, tokens, out)
        except Refused as refused:
            out.append(f"error: {refused}")
        update_statuses(session.ex, out)
    return out
