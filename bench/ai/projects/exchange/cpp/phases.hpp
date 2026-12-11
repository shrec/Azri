#pragma once

// phases: market phases (closed, auction, continuous, halted), the stop check with its
// trigger cascade, the resume of a halt, and expiry on the clock. The rules are stated
// once, in commands.hpp.

#include <optional>
#include <string>

#include "book.hpp"
#include "matching.hpp"

bool is_phase(const std::string& name);  // closed, auction, continuous, halted
// In continuous trading, re-prices the pegged orders, triggers the waiting stop of the
// smallest id whose stop holds, activates it, and repeats both until none holds (the
// trigger cascade).
void check_stops(Exchange& ex, Instrument& inst, Lines& out);
// Activates `order`, then runs the stop check of its instrument.
void activate_checked(Exchange& ex, Order& order, Lines& out);
// Moves the instrument to `phase`; the reason when the move is not allowed.
std::optional<std::string> set_phase(Exchange& ex, Instrument& inst, const std::string& phase,
                                     Lines& out);
// Sets the clock; every open order whose expiry has come expires, in id order.
void advance_clock(Exchange& ex, Int time, Lines& out);
