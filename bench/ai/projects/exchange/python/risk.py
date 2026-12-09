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
