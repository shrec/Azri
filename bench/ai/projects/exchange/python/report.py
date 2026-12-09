# report: the book, trades, portfolio and order reports and the audit of the four
# conservation invariants. The rules are stated once, in commands.py.

from accounts import asset_lines, balance
from book import IN_BOOK, best_price, open_orders
from risk import equity


def level_line(ex, name, price, ids):
    total = 0
    parts = []
    for oid in ids:
        visible = ex.orders[oid].visible
        total += visible
        parts.append(f"{oid}/{visible}")
    return f"{name} {price} {total}: " + " ".join(parts)


def book_lines(ex, inst):
    last = str(inst.last) if inst.last > 0 else "none"
    lines = [f"book {inst.sym} {inst.phase} last {last}"]
    for price in sorted(inst.asks, reverse=True):
        lines.append(level_line(ex, "ask", price, inst.asks[price]))
    for price in sorted(inst.bids, reverse=True):
        lines.append(level_line(ex, "bid", price, inst.bids[price]))
    return lines


def trades_lines(ex):
    return list(ex.trades) if ex.trades else ["no trades"]


def portfolio_lines(ex, acct):
    lines = [f"portfolio {acct.name} {acct.status} equity {equity(ex, acct)} debt {acct.debt}"]
    lines.extend(asset_lines(acct))
    for sym in sorted(acct.positions):
        if acct.positions[sym] != 0:
            lines.append(f"position {sym} {acct.positions[sym]}")
    ids = [str(order.id) for order in open_orders(ex, account=acct.name)]
    lines.append("open " + (" ".join(ids) if ids else "none"))
    return lines


def order_line(order):
    price = str(order.price) if order.price > 0 else "market"
    return (f"order {order.id} {order.account} {order.side} {order.sym} {order.kind()} "
            f"qty {order.qty} filled {order.filled} price {price} {order.status}")


def conserved(ex):
    assets = set(ex.supply)
    for acct in ex.accounts.values():
        assets |= set(acct.balances)
    for asset in assets:
        total = ex.fees if asset == "USD" else 0
        for acct in ex.accounts.values():
            total += balance(acct, asset)
        if total != ex.supply.get(asset, 0):
            return False
    return True


def reservations_hold(ex):
    for acct in ex.accounts.values():
        for asset in acct.reserved:
            if acct.reserved[asset] < 0 or acct.reserved[asset] > balance(acct, asset):
                return False
    return True


def uncrossed(ex):
    for inst in ex.instruments.values():
        bid = best_price(inst, "buy")
        ask = best_price(inst, "sell")
        if inst.phase == "continuous" and bid is not None and ask is not None and bid >= ask:
            return False
    return True


def indexed(ex):
    seen = {}
    for inst in ex.instruments.values():
        for side in ("buy", "sell"):
            levels = inst.levels(side)
            for price in levels:
                if not levels[price]:
                    return False
                for oid in levels[price]:
                    order = ex.orders.get(oid)
                    if order is None or order.status not in IN_BOOK or order.sym != inst.sym:
                        return False
                    if order.side != side or order.price != price:
                        return False
                    seen[oid] = seen.get(oid, 0) + 1
    for oid in ex.orders:
        expected = 1 if ex.orders[oid].status in IN_BOOK else 0
        if seen.get(oid, 0) != expected:
            return False
    return True


def audit_lines(ex):
    checks = (
        ("conservation", conserved(ex)),
        ("reservations", reservations_hold(ex)),
        ("uncrossed", uncrossed(ex)),
        ("index", indexed(ex)),
    )
    return [f"audit {name} {'pass' if ok else 'fail'}" for name, ok in checks]
