#pragma once

// report: the book, trades, portfolio and order reports and the audit of the four
// conservation invariants. The rules are stated once, in commands.hpp.

#include <string>
#include <vector>

#include "book.hpp"

std::vector<std::string> book_lines(const Exchange& ex, const Instrument& inst);
std::vector<std::string> trades_lines(const Exchange& ex);
std::vector<std::string> portfolio_lines(Exchange& ex, const Account& acct);
std::string order_line(const Order& order);
std::vector<std::string> audit_lines(const Exchange& ex);
