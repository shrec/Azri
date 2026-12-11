// matching: activation, continuous matching, fill-or-kill, the uncross and amend
// (matching.hpp).

#include "matching.hpp"

#include <algorithm>
#include <cstdlib>
#include <set>
#include <tuple>

#include "accounts.hpp"
#include "risk.hpp"

namespace {

// Why the account cannot activate `order` now, or nullopt.
std::optional<std::string> refusal(const Exchange& ex, const Order& order) {
    const Account& acct = ex.accounts.at(order.account);
    if (acct.status == "liquidating") {
        return "account liquidating";
    }
    if (acct.status == "margin-call" && order.side == "buy") {
        return "account in margin call";
    }
    if (exceeds_limit(ex, order)) {
        return "position limit";
    }
    return std::nullopt;
}

// What `order` reserves when it is activated; nullopt when the account lacks it.
std::optional<Int> activation_amount(const Exchange& ex, const Instrument& inst, const Order& order) {
    const Account& acct = ex.accounts.at(order.account);
    if (order.side == "buy" && order.price == 0) {
        const Int amount = available(acct, "USD");
        return amount > 0 ? std::optional<Int>(amount) : std::nullopt;
    }
    const Int amount = reservation(inst, order.side, order.price, order.remaining());
    return amount <= available(acct, order.asset()) ? std::optional<Int>(amount) : std::nullopt;
}

// The remaining quantity of the crossing orders of other accounts.
Int fok_quantity(const Exchange& ex, const Instrument& inst, const Order& order) {
    Int total = 0;
    for (const auto& [price, ids] : inst.levels(opposite(order.side))) {
        if (!crosses(order, price)) {
            continue;
        }
        for (const Int id : ids) {
            const Order& other = ex.orders.at(id);
            if (other.account != order.account) {
                total += other.remaining();
            }
        }
    }
    return total;
}

// The largest quantity up to qty whose cost at price with bps fits in budget.
Int affordable(Int price, Int qty, Int bps, Int budget) {
    qty = std::min(qty, budget / price);
    while (qty > 0 && buy_cost(price, qty, bps) > budget) {
        qty -= 1;
    }
    return qty;
}

// A resting order traded qty: it is filled, or stays; an empty iceberg refills last.
void after_fill(Exchange& ex, Instrument& inst, Order& resting, Int qty) {
    resting.visible -= qty;
    if (resting.remaining() == 0) {
        close_order(ex, resting, "filled");
        return;
    }
    resting.status = "partially-filled";
    if (resting.visible == 0) {
        level_remove(inst, resting);
        resting.visible = show(resting);
        level_add(ex, inst, resting);
    }
}

Int buy_volume(const Exchange& ex, const Instrument& inst, Int price) {
    Int total = 0;
    for (const auto& [level, ids] : inst.bids) {
        if (level >= price) {
            for (const Int id : ids) {
                total += ex.orders.at(id).remaining();
            }
        }
    }
    return total;
}

Int sell_volume(const Exchange& ex, const Instrument& inst, Int price) {
    Int total = 0;
    for (const auto& [level, ids] : inst.asks) {
        if (level <= price) {
            for (const Int id : ids) {
                total += ex.orders.at(id).remaining();
            }
        }
    }
    return total;
}

struct Uncross {
    Int price = 0;
    Int volume = 0;
};

// The price and volume of the uncross, or nullopt when nothing trades.
std::optional<Uncross> uncross_price(const Exchange& ex, const Instrument& inst) {
    std::set<Int> prices;
    for (const auto& [price, ids] : inst.bids) {
        prices.insert(price);
    }
    for (const auto& [price, ids] : inst.asks) {
        prices.insert(price);
    }
    std::optional<std::tuple<Int, Int, Int, Int>> best;
    const Int mark = inst.mark();
    for (const Int price : prices) {
        const Int bought = buy_volume(ex, inst, price);
        const Int sold = sell_volume(ex, inst, price);
        const std::tuple<Int, Int, Int, Int> key{-std::min(bought, sold), std::abs(bought - sold),
                                                  std::abs(price - mark), price};
        if (!best || key < *best) {
            best = key;
        }
    }
    if (!best || std::get<0>(*best) == 0) {
        return std::nullopt;
    }
    return Uncross{std::get<3>(*best), -std::get<0>(*best)};
}

// The price of a pegged order now: a buy min(stated price, mark - offset), a sell
// max(stated price, mark + offset), never below 1.
Int peg_price(const Instrument& inst, const Order& order) {
    if (order.side == "buy") {
        return std::max<Int>(1, std::min<Int>(order.cap, inst.mark() - order.peg));
    }
    return std::max<Int>(order.cap, inst.mark() + order.peg);
}

// Moves a pegged order of the book to `price`: it is cancelled when its reservation at the
// new price is not covered, else it leaves its level and enters again as taker. Its status
// stays as it was while it is out of its level, so one that fills during the re-entry is
// closed as filled without leaving a level a second time.
void reprice_order(Exchange& ex, Instrument& inst, Order& order, Int price, Lines& out) {
    const Account& acct = ex.accounts.at(order.account);
    const Int need = reservation(inst, order.side, price, order.remaining());
    if (need > available(acct, order.asset()) + order.reserved) {
        close_order(ex, order, "cancelled");
        out.push_back("order " + std::to_string(order.id) + " cancelled");
        return;
    }
    level_remove(inst, order);
    release(ex, order);
    order.price = price;
    reserve(ex, order, need);
    out.push_back("order " + std::to_string(order.id) + " repriced " + std::to_string(price));
    match(ex, inst, order, out);
    finish_entry(ex, inst, order, out);
}

}  // namespace

void activate(Exchange& ex, Order& order, Lines& out) {
    Instrument& inst = ex.instruments.at(order.sym);
    if (order.peg >= 0) {
        order.price = peg_price(inst, order);
    }
    std::optional<std::string> reason = refusal(ex, order);
    std::optional<Int> amount;
    if (!reason) {
        amount = activation_amount(ex, inst, order);
        if (!amount) {
            reason = "insufficient funds";
        }
    }
    if (reason) {
        order.status = "rejected";
        out.push_back("order " + std::to_string(order.id) + " rejected: " + *reason);
        return;
    }
    reserve(ex, order, *amount);
    if (inst.phase == "continuous") {
        if (order.tif == "FOK" && fok_quantity(ex, inst, order) < order.remaining()) {
            close_order(ex, order, "cancelled");
            out.push_back("order " + std::to_string(order.id) + " cancelled");
            return;
        }
        if (order.min_qty > 0 && fok_quantity(ex, inst, order) < order.min_qty) {
            close_order(ex, order, "cancelled");
            out.push_back("order " + std::to_string(order.id) + " cancelled");
            return;
        }
        match(ex, inst, order, out);
    }
    finish_entry(ex, inst, order, out);
}

void finish_entry(Exchange& ex, Instrument& inst, Order& order, Lines& out) {
    if (order.remaining() == 0) {
        close_order(ex, order, "filled");
    } else if (order.price > 0 && order.tif == "GTC") {
        order.status = order.filled > 0 ? "partially-filled" : "resting";
        order.visible = show(order);
        level_add(ex, inst, order);
    } else {
        close_order(ex, order, "cancelled");
    }
    out.push_back("order " + std::to_string(order.id) + " " + order.status);
}

void match(Exchange& ex, Instrument& inst, Order& order, Lines& out) {
    const std::string side = opposite(order.side);
    while (order.remaining() > 0) {
        const std::optional<Int> price = best_price(inst, side);
        if (!price || !crosses(order, *price)) {
            return;
        }
        Order& resting = *first_order(ex, inst, side);
        if (resting.account == order.account) {
            close_order(ex, resting, "cancelled");
            out.push_back("order " + std::to_string(resting.id) + " cancelled");
            continue;
        }
        Int qty = std::min(order.remaining(), resting.visible);
        if (order.side == "buy" && order.price == 0) {
            qty = affordable(*price, qty, inst.taker, order.reserved);
            if (qty == 0) {
                return;
            }
        }
        if (order.side == "buy") {
            out.push_back(settle(ex, inst, order, resting, *price, qty, inst.taker, inst.maker));
        } else {
            out.push_back(settle(ex, inst, resting, order, *price, qty, inst.maker, inst.taker));
        }
        after_fill(ex, inst, resting, qty);
    }
}

void uncross(Exchange& ex, Instrument& inst, Lines& out) {
    const std::optional<Uncross> found = uncross_price(ex, inst);
    if (!found) {
        out.push_back("uncross " + inst.sym + " none");
        return;
    }
    const Int price = found->price;
    const Int volume = found->volume;
    out.push_back("uncross " + inst.sym + " " + std::to_string(price) + " " + std::to_string(volume));
    Int done = 0;
    while (done < volume) {
        Order* buy = first_order(ex, inst, "buy");
        Order* sell = first_order(ex, inst, "sell");
        if (buy == nullptr || sell == nullptr || buy->price < price || sell->price > price) {
            return;
        }
        if (buy->account == sell->account) {
            Order& victim = buy->id > sell->id ? *buy : *sell;
            close_order(ex, victim, "cancelled");
            out.push_back("order " + std::to_string(victim.id) + " cancelled");
            continue;
        }
        const Int qty = std::min({buy->remaining(), sell->remaining(), volume - done});
        out.push_back(settle(ex, inst, *buy, *sell, price, qty, inst.maker, inst.maker));
        done += qty;
        for (Order* order : {buy, sell}) {
            if (order->remaining() == 0) {
                close_order(ex, *order, "filled");
            } else {
                order->status = "partially-filled";
                order->visible = show(*order);
            }
        }
    }
}

std::optional<std::string> amend(Exchange& ex, Order& order, Int qty, Int price, Lines& out) {
    Instrument& inst = ex.instruments.at(order.sym);
    const Account& acct = ex.accounts.at(order.account);
    const std::string id = std::to_string(order.id);
    if (price == order.price && qty <= order.remaining()) {
        order.qty = order.filled + qty;
        order.visible = std::min(order.visible, qty);
        const Int keep = reservation(inst, order.side, price, qty);
        release(ex, order);
        reserve(ex, order, keep);
        out.push_back("order " + id + " amended");
        out.push_back("order " + id + " " + order.status);
        return std::nullopt;
    }
    const Int need = reservation(inst, order.side, price, qty);
    if (need > available(acct, order.asset()) + order.reserved) {
        return "insufficient funds";
    }
    level_remove(inst, order);
    release(ex, order);
    order.price = price;
    order.qty = order.filled + qty;
    order.status = "new";
    reserve(ex, order, need);
    out.push_back("order " + id + " amended");
    if (inst.phase == "continuous") {
        match(ex, inst, order, out);
    }
    finish_entry(ex, inst, order, out);
    return std::nullopt;
}

void reprice(Exchange& ex, Instrument& inst, Lines& out) {
    bool changed = true;
    while (changed) {
        changed = false;
        for (Order* order : pegged_orders(ex, inst.sym)) {
            if (!is_in_book(order->status)) {
                continue;
            }
            const Int price = peg_price(inst, *order);
            if (price != order->price) {
                changed = true;
                reprice_order(ex, inst, *order, price, out);
            }
        }
    }
}
