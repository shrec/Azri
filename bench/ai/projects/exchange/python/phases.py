# phases: market phases (closed, auction, continuous, halted), the stop check with its
# trigger cascade, the resume of a halt, and expiry on the clock. The rules are stated
# once, in commands.py.

from accounts import close_order
from book import OPEN, open_orders
from matching import activate, reprice, uncross

PHASES = ("closed", "auction", "continuous", "halted")
TRANSITIONS = (
    ("closed", "auction"),
    ("auction", "continuous"),
    ("continuous", "halted"),
    ("continuous", "auction"),
    ("continuous", "closed"),
    ("halted", "continuous"),
)


def stop_holds(order, mark):
    if order.side == "buy":
        return mark >= order.stop
    return mark <= order.stop


def check_stops(ex, inst, out):
    """In continuous trading, re-prices the pegged orders, triggers the waiting stop of the
    smallest id whose stop holds, activates it, and repeats both until none holds (the
    trigger cascade)."""
    while inst.phase == "continuous":
        reprice(ex, inst, out)
        found = None
        for order in open_orders(ex, sym=inst.sym):
            if order.status == "stop-waiting" and stop_holds(order, inst.mark()):
                found = order
                break
        if found is None:
            return
        found.status = "triggered"
        out.append(f"order {found.id} triggered")
        activate(ex, found, out)


def activate_checked(ex, order, out):
    """Activates `order`, then runs the stop check of its instrument."""
    activate(ex, order, out)
    check_stops(ex, ex.instruments[order.sym], out)


def set_phase(ex, inst, phase, out):
    """Moves the instrument to `phase`; the reason when the move is not allowed."""
    if (inst.phase, phase) not in TRANSITIONS:
        return f"cannot go from {inst.phase} to {phase}"
    old = inst.phase
    inst.phase = phase
    out.append(f"phase {inst.sym} {phase}")
    if old == "auction":
        uncross(ex, inst, out)
        check_stops(ex, inst, out)
    elif old == "halted":
        check_stops(ex, inst, out)
        for order in open_orders(ex, sym=inst.sym):
            if order.status == "new":
                activate_checked(ex, order, out)
    return None


INTEREST_UNIT = 10000000  # 10000 basis points * 1,000 time units


def accrue_interest(ex, elapsed, out):
    """Accrues the borrow interest of every account over `elapsed` time, in name order."""
    for name in sorted(ex.accounts):
        acct = ex.accounts[name]
        total = acct.debt * ex.interest * elapsed + acct.carried
        accrued = total // INTEREST_UNIT
        acct.carried = total - accrued * INTEREST_UNIT
        acct.debt += accrued
        if accrued > 0:
            out.append(f"interest {name} {accrued}")


def advance_clock(ex, time, out):
    """Sets the clock; the interest accrues, then every open order whose expiry has come
    expires, in id order."""
    elapsed = time - ex.clock
    ex.clock = time
    out.append(f"clock {time}")
    accrue_interest(ex, elapsed, out)
    for oid in sorted(ex.orders):
        order = ex.orders[oid]
        if order.status in OPEN and 0 < order.expire <= time:
            close_order(ex, order, "expired")
            out.append(f"order {oid} expired")
