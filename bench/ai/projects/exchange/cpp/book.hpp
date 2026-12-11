#pragma once

// book: the state of the exchange (orders, price levels, instruments, accounts) and the
// price-level operations. The rules are stated once, in commands.hpp.

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

using Int = std::int64_t;

struct Order {
    Int id = 0;
    std::string account;
    std::string side;  // "buy" or "sell"
    std::string sym;
    Int qty = 0;       // filled plus remaining
    Int price = 0;     // 0 for a market order
    Int stop = 0;      // 0 when it is not a stop order
    std::string tif = "GTC";
    Int display = 0;   // 0 when it is not an iceberg
    Int expire = 0;    // 0 when it never expires
    Int filled = 0;
    Int visible = 0;   // the quantity shown in its level
    Int reserved = 0;  // what it still reserves (USD for a buy, the base for a sell)
    Int seq = 0;       // time priority: smaller is earlier
    Int cap = 0;       // the stated price; a pegged order's price follows the mark
    Int peg = -1;      // the peg offset; -1 when it is not pegged
    Int min_qty = 0;   // the minimum quantity at activation; 0 when there is none
    std::string status = "new";

    Int remaining() const { return qty - filled; }
    std::string kind() const;
    std::string asset() const { return side == "buy" ? "USD" : sym; }
};

using Levels = std::map<Int, std::vector<Int>>;  // price -> order ids in time order

struct Instrument {
    std::string sym;
    Int ref = 0;
    Int last = 0;  // 0 before the first trade
    std::string phase = "closed";
    Int maker = 0;
    Int taker = 0;
    Levels bids;
    Levels asks;

    Int mark() const { return last > 0 ? last : ref; }
    Levels& levels(const std::string& side) { return side == "buy" ? bids : asks; }
    const Levels& levels(const std::string& side) const { return side == "buy" ? bids : asks; }
};

struct Account {
    std::string name;
    std::map<std::string, Int> balances;
    std::map<std::string, Int> reserved;
    std::map<std::string, Int> positions;
    std::map<std::string, Int> limits;  // sym -> position limit; a sym without one has none
    Int debt = 0;
    Int carried = 0;  // the interest remainder, in units of 1/10000000 USD
    std::string status = "active";
};

struct Exchange {
    std::map<std::string, Instrument> instruments;
    std::map<std::string, Account> accounts;
    std::map<Int, Order> orders;
    std::vector<std::string> trades;  // the trade lines
    Int next_order = 0;
    Int next_seq = 0;
    Int clock = 0;
    Int fees = 0;                        // USD collected
    std::map<std::string, Int> supply;  // asset -> deposits + borrows - withdrawals - repays
    Int interest = 0;                    // the borrow interest rate: basis points per 1,000 time units
};

bool is_open(const std::string& status);     // new, stop-waiting, resting, partially-filled
bool is_in_book(const std::string& status);  // resting, partially-filled

std::string opposite(const std::string& side);
// The best price of the levels of `side`: the highest bid or the lowest ask.
std::optional<Int> best_price(const Instrument& inst, const std::string& side);
// Whether `order` trades with a level of the other side at `price`.
bool crosses(const Order& order, Int price);
// Puts `order` at the back of its level with a new sequence number.
void level_add(Exchange& ex, Instrument& inst, Order& order);
void level_remove(Instrument& inst, const Order& order);
// The first order of the best level of `side`, or null.
Order* first_order(Exchange& ex, Instrument& inst, const std::string& side);
// The visible quantity of an order in a level: min(display, remaining) or remaining.
Int show(const Order& order);
// The open orders, in id order, of one instrument or one account (empty: any).
std::vector<Order*> open_orders(Exchange& ex, const std::string& sym, const std::string& account);
// The pegged orders of one instrument that are in its book, in id order.
std::vector<Order*> pegged_orders(Exchange& ex, const std::string& sym);
