// accounts: balances, reservations, positions and the end of an order's life (accounts.hpp).

#include "accounts.hpp"

#include <algorithm>
#include <set>

namespace {

Int lookup(const std::map<std::string, Int>& values, const std::string& key) {
    const auto found = values.find(key);
    return found == values.end() ? 0 : found->second;
}

}  // namespace

Int balance(const Account& acct, const std::string& asset) {
    return lookup(acct.balances, asset);
}

Int reserved(const Account& acct, const std::string& asset) {
    return lookup(acct.reserved, asset);
}

Int available(const Account& acct, const std::string& asset) {
    return balance(acct, asset) - reserved(acct, asset);
}

void add_balance(Account& acct, const std::string& asset, Int amount) {
    acct.balances[asset] = balance(acct, asset) + amount;
}

void add_reserved(Account& acct, const std::string& asset, Int amount) {
    acct.reserved[asset] = reserved(acct, asset) + amount;
}

void add_position(Account& acct, const std::string& sym, Int amount) {
    acct.positions[sym] = lookup(acct.positions, sym) + amount;
}

void add_supply(Exchange& ex, const std::string& asset, Int amount) {
    ex.supply[asset] = lookup(ex.supply, asset) + amount;
}

Int fee(Int notional, Int bps) {
    return notional * bps / 10000;
}

Int buy_cost(Int price, Int qty, Int bps) {
    const Int notional = price * qty;
    return notional + fee(notional, bps);
}

Int reservation(const Instrument& inst, const std::string& side, Int price, Int qty) {
    if (side == "buy") {
        return buy_cost(price, qty, std::max(inst.maker, inst.taker));
    }
    return qty;
}

void reserve(Exchange& ex, Order& order, Int amount) {
    Account& acct = ex.accounts.at(order.account);
    add_reserved(acct, order.asset(), amount);
    order.reserved += amount;
}

void release(Exchange& ex, Order& order) {
    Account& acct = ex.accounts.at(order.account);
    add_reserved(acct, order.asset(), -order.reserved);
    order.reserved = 0;
}

// Ends `order` with `status`: it leaves its level (when it is in one: a re-priced order that
// ends during its re-entry is out of its level) and releases its reservation.
void close_order(Exchange& ex, Order& order, const std::string& status) {
    Instrument& inst = ex.instruments.at(order.sym);
    const Levels& levels = inst.levels(order.side);
    const auto level = levels.find(order.price);
    if (is_in_book(order.status) && level != levels.end() &&
        std::find(level->second.begin(), level->second.end(), order.id) != level->second.end()) {
        level_remove(inst, order);
    }
    release(ex, order);
    order.status = status;
}

std::string settle(Exchange& ex, Instrument& inst, Order& buy, Order& sell, Int price, Int qty,
                   Int buy_bps, Int sell_bps) {
    const Int notional = price * qty;
    const Int buyer_fee = fee(notional, buy_bps);
    const Int seller_fee = fee(notional, sell_bps);
    Account& buyer = ex.accounts.at(buy.account);
    Account& seller = ex.accounts.at(sell.account);
    add_balance(buyer, "USD", -(notional + buyer_fee));
    add_reserved(buyer, "USD", -(notional + buyer_fee));
    buy.reserved -= notional + buyer_fee;
    add_balance(buyer, inst.sym, qty);
    add_position(buyer, inst.sym, qty);
    add_balance(seller, inst.sym, -qty);
    add_reserved(seller, inst.sym, -qty);
    sell.reserved -= qty;
    add_balance(seller, "USD", notional - seller_fee);
    add_position(seller, inst.sym, -qty);
    ex.fees += buyer_fee + seller_fee;
    buy.filled += qty;
    sell.filled += qty;
    inst.last = price;
    std::string line = "trade " + std::to_string(ex.trades.size() + 1) + " " + inst.sym + " " +
                       std::to_string(qty) + "@" + std::to_string(price) + " buy " +
                       std::to_string(buy.id) + " sell " + std::to_string(sell.id) + " fees " +
                       std::to_string(buyer_fee) + " " + std::to_string(seller_fee);
    ex.trades.push_back(line);
    return line;
}

std::vector<std::string> asset_lines(const Account& acct) {
    std::set<std::string> assets;
    for (const auto& [asset, amount] : acct.balances) {
        assets.insert(asset);
    }
    for (const auto& [asset, amount] : acct.reserved) {
        assets.insert(asset);
    }
    std::vector<std::string> lines;
    for (const std::string& asset : assets) {
        const Int amount = balance(acct, asset);
        const Int held = reserved(acct, asset);
        if (amount != 0 || held != 0) {
            lines.push_back(asset + " " + std::to_string(amount) + " reserved " +
                            std::to_string(held));
        }
    }
    return lines;
}
