#pragma once

// risk: equity, the account status (active, margin-call, liquidating) and liquidation.
// The rules are stated once, in commands.hpp.

#include <string>
#include <vector>

#include "book.hpp"

Int equity(const Exchange& ex, const Account& acct);
std::string status_for(Int equity_value, Int debt);
// Whether the account would be active after its equity and debt change.
bool stays_active(const Exchange& ex, const Account& acct, Int equity_change, Int debt_change);
// The equity value of `amount` of `asset`: USD itself, a base asset at its mark.
Int asset_value(const Exchange& ex, const std::string& asset, Int amount);
// Recomputes every account's status in name order; liquidation cancels its orders.
void update_statuses(Exchange& ex, std::vector<std::string>& out);
