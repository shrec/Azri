#pragma once

// accounts: balances, reservations, positions and the end of an order's life. The rules
// are stated once, in commands.hpp.

#include <string>
#include <vector>

#include "book.hpp"

Int balance(const Account& acct, const std::string& asset);
Int reserved(const Account& acct, const std::string& asset);
Int available(const Account& acct, const std::string& asset);
void add_balance(Account& acct, const std::string& asset, Int amount);
void add_reserved(Account& acct, const std::string& asset, Int amount);
void add_position(Account& acct, const std::string& sym, Int amount);
void add_supply(Exchange& ex, const std::string& asset, Int amount);

Int fee(Int notional, Int bps);
// What a buy of qty at price costs with a fee of bps.
Int buy_cost(Int price, Int qty, Int bps);
// What a limit order of side, price and qty reserves (USD for a buy, base for a sell).
Int reservation(const Instrument& inst, const std::string& side, Int price, Int qty);
void reserve(Exchange& ex, Order& order, Int amount);
// Releases everything `order` still reserves.
void release(Exchange& ex, Order& order);
// Ends `order` with `status`: it leaves its level and releases its reservation.
void close_order(Exchange& ex, Order& order, const std::string& status);
// Settles a trade of qty at price between the orders buy and sell; its line.
std::string settle(Exchange& ex, Instrument& inst, Order& buy, Order& sell, Int price, Int qty,
                   Int buy_bps, Int sell_bps);
// The portfolio lines of the assets with a non-zero balance or reservation.
std::vector<std::string> asset_lines(const Account& acct);
