# accounts: balances, reservations, positions and the end of an order's life. The rules
# are stated once, in commands.py.

from book import IN_BOOK, level_remove


def balance(acct, asset):
    return acct.balances.get(asset, 0)


def reserved(acct, asset):
    return acct.reserved.get(asset, 0)


def available(acct, asset):
    return balance(acct, asset) - reserved(acct, asset)


def add_balance(acct, asset, amount):
    acct.balances[asset] = balance(acct, asset) + amount


def add_reserved(acct, asset, amount):
    acct.reserved[asset] = reserved(acct, asset) + amount


def add_position(acct, sym, amount):
    acct.positions[sym] = acct.positions.get(sym, 0) + amount


def add_supply(ex, asset, amount):
    ex.supply[asset] = ex.supply.get(asset, 0) + amount


def fee(notional, bps):
    return notional * bps // 10000


def buy_cost(price, qty, bps):
    """What a buy of qty at price costs with a fee of bps."""
    notional = price * qty
    return notional + fee(notional, bps)


def reservation(inst, side, price, qty):
    """What a limit order of side, price and qty reserves (USD for a buy, base for a sell)."""
    if side == "buy":
        return buy_cost(price, qty, max(inst.maker, inst.taker))
    return qty


def reserve(ex, order, amount):
    acct = ex.accounts[order.account]
    add_reserved(acct, order.asset(), amount)
    order.reserved += amount


def release(ex, order):
    """Releases everything `order` still reserves."""
    acct = ex.accounts[order.account]
    add_reserved(acct, order.asset(), -order.reserved)
    order.reserved = 0


def close_order(ex, order, status):
    """Ends `order` with `status`: it leaves its level (when it is in one: a re-priced
    order that ends during its re-entry is out of its level) and releases its reservation."""
    inst = ex.instruments[order.sym]
    if order.status in IN_BOOK and order.id in inst.levels(order.side).get(order.price, ()):
        level_remove(inst, order)
    release(ex, order)
    order.status = status


def settle(ex, inst, buy, sell, price, qty, buy_bps, sell_bps):
    """Settles a trade of qty at price between the orders buy and sell; its line."""
    notional = price * qty
    buyer_fee = fee(notional, buy_bps)
    seller_fee = fee(notional, sell_bps)
    buyer = ex.accounts[buy.account]
    seller = ex.accounts[sell.account]
    add_balance(buyer, "USD", -(notional + buyer_fee))
    add_reserved(buyer, "USD", -(notional + buyer_fee))
    buy.reserved -= notional + buyer_fee
    add_balance(buyer, inst.sym, qty)
    add_position(buyer, inst.sym, qty)
    add_balance(seller, inst.sym, -qty)
    add_reserved(seller, inst.sym, -qty)
    sell.reserved -= qty
    add_balance(seller, "USD", notional - seller_fee)
    add_position(seller, inst.sym, -qty)
    ex.fees += buyer_fee + seller_fee
    buy.filled += qty
    sell.filled += qty
    inst.last = price
    line = (f"trade {len(ex.trades) + 1} {inst.sym} {qty}@{price} buy {buy.id} sell {sell.id} "
            f"fees {buyer_fee} {seller_fee}")
    ex.trades.append(line)
    return line


def asset_lines(acct):
    """The portfolio lines of the assets with a non-zero balance or reservation."""
    lines = []
    for asset in sorted(set(acct.balances) | set(acct.reserved)):
        amount = balance(acct, asset)
        held = reserved(acct, asset)
        if amount != 0 or held != 0:
            lines.append(f"{asset} {amount} reserved {held}")
    return lines
