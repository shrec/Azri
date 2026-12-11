# risk: equity, the account status (active, margin-call, liquidating) and liquidation.
# The rules are stated once, in commands.py.

from accounts import balance, close_order
from book import open_orders


def equity(ex, acct):
    total = balance(acct, "USD") - acct.debt
    for sym in sorted(ex.instruments):
        total += balance(acct, sym) * ex.instruments[sym].mark()
    return total


def status_for(equity_value, debt):
    if debt == 0 or 2 * equity_value >= debt:
        return "active"
    if 4 * equity_value >= debt:
        return "margin-call"
    return "liquidating"


def stays_active(ex, acct, equity_change, debt_change):
    """Whether the account would be active after its equity and debt change."""
    return status_for(equity(ex, acct) + equity_change, acct.debt + debt_change) == "active"


def asset_value(ex, asset, amount):
    """The equity value of `amount` of `asset`: USD itself, a base asset at its mark."""
    if asset == "USD":
        return amount
    return amount * ex.instruments[asset].mark()


def update_statuses(ex, out):
    """Recomputes every account's status in name order; liquidation cancels its orders."""
    for name in sorted(ex.accounts):
        acct = ex.accounts[name]
        status = status_for(equity(ex, acct), acct.debt)
        if status == acct.status:
            continue
        acct.status = status
        out.append(f"account {name} {status}")
        if status == "liquidating":
            for order in open_orders(ex, account=name):
                close_order(ex, order, "cancelled")
                out.append(f"order {order.id} cancelled")


def exceeds_limit(ex, order):
    """Whether activating `order` would take its account past its position limit in the
    instrument: position (negated for a sell) + the quantity left of the account's other
    open orders of its side in the instrument + its own quantity left > the limit."""
    acct = ex.accounts[order.account]
    if order.sym not in acct.limits:
        return False
    position = acct.positions.get(order.sym, 0)
    total = (position if order.side == "buy" else -position) + order.remaining()
    for other in open_orders(ex, sym=order.sym, account=order.account):
        if other.side == order.side and other.id != order.id:
            total += other.remaining()
    return total > acct.limits[order.sym]
