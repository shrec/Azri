// book: the exchange state and the price-level operations (book.hpp).

#include "book.hpp"

#include <algorithm>

std::string Order::kind() const {
    if (stop > 0) {
        return price > 0 ? "stop-limit" : "stop-market";
    }
    return price > 0 ? "limit" : "market";
}

bool is_open(const std::string& status) {
    return status == "new" || status == "stop-waiting" || is_in_book(status);
}

bool is_in_book(const std::string& status) {
    return status == "resting" || status == "partially-filled";
}

std::string opposite(const std::string& side) {
    return side == "buy" ? "sell" : "buy";
}

std::optional<Int> best_price(const Instrument& inst, const std::string& side) {
    const Levels& levels = inst.levels(side);
    if (levels.empty()) {
        return std::nullopt;
    }
    return side == "buy" ? levels.rbegin()->first : levels.begin()->first;
}

bool crosses(const Order& order, Int price) {
    if (order.price == 0) {
        return true;
    }
    if (order.side == "buy") {
        return price <= order.price;
    }
    return price >= order.price;
}

void level_add(Exchange& ex, Instrument& inst, Order& order) {
    ex.next_seq += 1;
    order.seq = ex.next_seq;
    inst.levels(order.side)[order.price].push_back(order.id);
}

void level_remove(Instrument& inst, const Order& order) {
    Levels& levels = inst.levels(order.side);
    std::vector<Int>& ids = levels[order.price];
    ids.erase(std::find(ids.begin(), ids.end(), order.id));
    if (ids.empty()) {
        levels.erase(order.price);
    }
}

Order* first_order(Exchange& ex, Instrument& inst, const std::string& side) {
    const std::optional<Int> price = best_price(inst, side);
    if (!price) {
        return nullptr;
    }
    return &ex.orders.at(inst.levels(side).at(*price).front());
}

Int show(const Order& order) {
    if (order.display > 0) {
        return std::min(order.display, order.remaining());
    }
    return order.remaining();
}

std::vector<Order*> open_orders(Exchange& ex, const std::string& sym, const std::string& account) {
    std::vector<Order*> found;
    for (auto& [id, order] : ex.orders) {
        if (!is_open(order.status)) {
            continue;
        }
        if (!sym.empty() && order.sym != sym) {
            continue;
        }
        if (!account.empty() && order.account != account) {
            continue;
        }
        found.push_back(&order);
    }
    return found;
}

std::vector<Order*> pegged_orders(Exchange& ex, const std::string& sym) {
    std::vector<Order*> found;
    for (Order* order : open_orders(ex, sym, "")) {
        if (order->peg >= 0 && is_in_book(order->status)) {
            found.push_back(order);
        }
    }
    return found;
}
