#pragma once

// matching: activation, continuous matching with self-trade prevention, fill-or-kill,
// the auction uncross and amend. The rules are stated once, in commands.hpp.

#include <optional>
#include <string>
#include <vector>

#include "book.hpp"

using Lines = std::vector<std::string>;

// Activates `order`: it reserves, then rests (auction) or matches (continuous).
void activate(Exchange& ex, Order& order, Lines& out);
// After matching: filled, resting at the back of its level, or cancelled; its line.
void finish_entry(Exchange& ex, Instrument& inst, Order& order, Lines& out);
// Matches the incoming `order` (the taker) against the other side of the book.
void match(Exchange& ex, Instrument& inst, Order& order, Lines& out);
// The auction uncross: one price, best buy against best sell, both pay the maker fee.
void uncross(Exchange& ex, Instrument& inst, Lines& out);
// Amends a resting order; the reason when it is refused (then nothing changes).
std::optional<std::string> amend(Exchange& ex, Order& order, Int qty, Int price, Lines& out);
// Re-prices the pegged orders of the book in id order, pass after pass, until no price
// changes. Each is priced with the mark of its turn; one that left the book is skipped.
void reprice(Exchange& ex, Instrument& inst, Lines& out);
