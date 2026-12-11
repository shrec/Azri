# matching: activation, continuous matching with self-trade prevention, fill-or-kill,
# the auction uncross and amend. The rules are stated once, in commands.py.

from accounts import available, buy_cost, close_order, release, reservation, reserve, settle
from book import (IN_BOOK, best_price, crosses, first_order, level_add, level_remove,
                  opposite, pegged_orders, show)
from risk import exceeds_limit


def refusal(ex, order):
    """Why the account cannot activate `order` now, or None."""
    acct = ex.accounts[order.account]
    if acct.status == "liquidating":
        return "account liquidating"
    if acct.status == "margin-call" and order.side == "buy":
        return "account in margin call"
    if exceeds_limit(ex, order):
        return "position limit"
    return None


def activation_amount(ex, inst, order):
    """What `order` reserves when it is activated; None when the account lacks it."""
    acct = ex.accounts[order.account]
    if order.side == "buy" and order.price == 0:
        amount = available(acct, "USD")
        return amount if amount > 0 else None
    amount = reservation(inst, order.side, order.price, order.remaining())
    return amount if amount <= available(acct, order.asset()) else None


def activate(ex, order, out):
    """Activates `order`: it reserves, then rests (auction) or matches (continuous)."""
    inst = ex.instruments[order.sym]
    if order.peg >= 0:
        order.price = peg_price(inst, order)
    reason = refusal(ex, order)
    amount = None
    if reason is None:
        amount = activation_amount(ex, inst, order)
        if amount is None:
            reason = "insufficient funds"
    if reason is not None:
        order.status = "rejected"
        out.append(f"order {order.id} rejected: {reason}")
        return
    reserve(ex, order, amount)
    if inst.phase == "continuous":
        if order.tif == "FOK" and fok_quantity(ex, inst, order) < order.remaining():
            close_order(ex, order, "cancelled")
            out.append(f"order {order.id} cancelled")
            return
        if order.min_qty > 0 and fok_quantity(ex, inst, order) < order.min_qty:
            close_order(ex, order, "cancelled")
            out.append(f"order {order.id} cancelled")
            return
        match(ex, inst, order, out)
    finish_entry(ex, inst, order, out)


def finish_entry(ex, inst, order, out):
    """After matching: filled, resting at the back of its level, or cancelled; its line."""
    if order.remaining() == 0:
        close_order(ex, order, "filled")
    elif order.price > 0 and order.tif == "GTC":
        order.status = "partially-filled" if order.filled > 0 else "resting"
        order.visible = show(order)
        level_add(ex, inst, order)
    else:
        close_order(ex, order, "cancelled")
    out.append(f"order {order.id} {order.status}")


def fok_quantity(ex, inst, order):
    """The remaining quantity of the crossing orders of other accounts."""
    total = 0
    levels = inst.levels(opposite(order.side))
    for price in sorted(levels):
        if not crosses(order, price):
            continue
        for oid in levels[price]:
            other = ex.orders[oid]
            if other.account != order.account:
                total += other.remaining()
    return total


def affordable(price, qty, bps, budget):
    """The largest quantity up to qty whose cost at price with bps fits in budget."""
    qty = min(qty, budget // price)
    while qty > 0 and buy_cost(price, qty, bps) > budget:
        qty -= 1
    return qty


def match(ex, inst, order, out):
    """Matches the incoming `order` (the taker) against the other side of the book."""
    side = opposite(order.side)
    while order.remaining() > 0:
        price = best_price(inst, side)
        if price is None or not crosses(order, price):
            return
        resting = first_order(ex, inst, side)
        if resting.account == order.account:
            close_order(ex, resting, "cancelled")
            out.append(f"order {resting.id} cancelled")
            continue
        qty = min(order.remaining(), resting.visible)
        if order.side == "buy" and order.price == 0:
            qty = affordable(price, qty, inst.taker, order.reserved)
            if qty == 0:
                return
        if order.side == "buy":
            out.append(settle(ex, inst, order, resting, price, qty, inst.taker, inst.maker))
        else:
            out.append(settle(ex, inst, resting, order, price, qty, inst.maker, inst.taker))
        after_fill(ex, inst, resting, qty)


def after_fill(ex, inst, resting, qty):
    """A resting order traded qty: it is filled, or stays; an empty iceberg refills last."""
    resting.visible -= qty
    if resting.remaining() == 0:
        close_order(ex, resting, "filled")
        return
    resting.status = "partially-filled"
    if resting.visible == 0:
        level_remove(inst, resting)
        resting.visible = show(resting)
        level_add(ex, inst, resting)


def buy_volume(ex, inst, price):
    total = 0
    for level in inst.bids:
        if level >= price:
            for oid in inst.bids[level]:
                total += ex.orders[oid].remaining()
    return total


def sell_volume(ex, inst, price):
    total = 0
    for level in inst.asks:
        if level <= price:
            for oid in inst.asks[level]:
                total += ex.orders[oid].remaining()
    return total


def uncross_price(ex, inst):
    """(price, volume) of the uncross, or None when nothing trades."""
    best = None
    mark = inst.mark()
    for price in sorted(set(inst.bids) | set(inst.asks)):
        bought = buy_volume(ex, inst, price)
        sold = sell_volume(ex, inst, price)
        key = (-min(bought, sold), abs(bought - sold), abs(price - mark), price)
        if best is None or key < best:
            best = key
    if best is None or best[0] == 0:
        return None
    return best[3], -best[0]


def uncross(ex, inst, out):
    """The auction uncross: one price, best buy against best sell, both pay the maker fee."""
    found = uncross_price(ex, inst)
    if found is None:
        out.append(f"uncross {inst.sym} none")
        return
    price, volume = found
    out.append(f"uncross {inst.sym} {price} {volume}")
    done = 0
    while done < volume:
        buy = first_order(ex, inst, "buy")
        sell = first_order(ex, inst, "sell")
        if buy is None or sell is None or buy.price < price or sell.price > price:
            return
        if buy.account == sell.account:
            victim = buy if buy.id > sell.id else sell
            close_order(ex, victim, "cancelled")
            out.append(f"order {victim.id} cancelled")
            continue
        qty = min(buy.remaining(), sell.remaining(), volume - done)
        out.append(settle(ex, inst, buy, sell, price, qty, inst.maker, inst.maker))
        done += qty
        for order in (buy, sell):
            if order.remaining() == 0:
                close_order(ex, order, "filled")
            else:
                order.status = "partially-filled"
                order.visible = show(order)


def amend(ex, order, qty, price, out):
    """Amends a resting order; the reason when it is refused (then nothing changes)."""
    inst = ex.instruments[order.sym]
    acct = ex.accounts[order.account]
    if price == order.price and qty <= order.remaining():
        order.qty = order.filled + qty
        order.visible = min(order.visible, qty)
        keep = reservation(inst, order.side, price, qty)
        release(ex, order)
        reserve(ex, order, keep)
        out.append(f"order {order.id} amended")
        out.append(f"order {order.id} {order.status}")
        return None
    need = reservation(inst, order.side, price, qty)
    if need > available(acct, order.asset()) + order.reserved:
        return "insufficient funds"
    level_remove(inst, order)
    release(ex, order)
    order.price = price
    order.qty = order.filled + qty
    order.status = "new"
    reserve(ex, order, need)
    out.append(f"order {order.id} amended")
    if inst.phase == "continuous":
        match(ex, inst, order, out)
    finish_entry(ex, inst, order, out)
    return None


def peg_price(inst, order):
    """The price of a pegged order now: a buy min(stated price, mark - offset), a sell
    max(stated price, mark + offset), never below 1."""
    if order.side == "buy":
        return max(1, min(order.cap, inst.mark() - order.peg))
    return max(order.cap, inst.mark() + order.peg)


def reprice_order(ex, inst, order, price, out):
    """Moves a pegged order of the book to `price`: it is cancelled when its reservation
    at the new price is not covered, else it leaves its level and enters again as taker.
    Its status stays as it was while it is out of its level, so one that fills during the
    re-entry is closed as filled without leaving a level a second time."""
    acct = ex.accounts[order.account]
    need = reservation(inst, order.side, price, order.remaining())
    if need > available(acct, order.asset()) + order.reserved:
        close_order(ex, order, "cancelled")
        out.append(f"order {order.id} cancelled")
        return
    level_remove(inst, order)
    release(ex, order)
    order.price = price
    reserve(ex, order, need)
    out.append(f"order {order.id} repriced {price}")
    match(ex, inst, order, out)
    finish_entry(ex, inst, order, out)


def reprice(ex, inst, out):
    """Re-prices the pegged orders of the book in id order, pass after pass, until no
    price changes. Each is priced with the mark of its turn; one that left the book is
    skipped."""
    changed = True
    while changed:
        changed = False
        for order in pegged_orders(ex, inst.sym):
            if order.status not in IN_BOOK:
                continue
            price = peg_price(inst, order)
            if price != order.price:
                changed = True
                reprice_order(ex, inst, order, price, out)
