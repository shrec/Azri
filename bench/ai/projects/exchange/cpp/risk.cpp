// risk: equity, the account status and liquidation (risk.hpp).

#include "risk.hpp"

#include "accounts.hpp"

Int equity(const Exchange& ex, const Account& acct) {
    Int total = balance(acct, "USD") - acct.debt;
    for (const auto& [sym, inst] : ex.instruments) {
        total += balance(acct, sym) * inst.mark();
    }
    return total;
}

std::string status_for(Int equity_value, Int debt) {
    if (debt == 0 || 2 * equity_value >= debt) {
        return "active";
    }
    if (4 * equity_value >= debt) {
        return "margin-call";
    }
    return "liquidating";
}

bool stays_active(const Exchange& ex, const Account& acct, Int equity_change, Int debt_change) {
    return status_for(equity(ex, acct) + equity_change, acct.debt + debt_change) == "active";
}

Int asset_value(const Exchange& ex, const std::string& asset, Int amount) {
    if (asset == "USD") {
        return amount;
    }
    return amount * ex.instruments.at(asset).mark();
}

void update_statuses(Exchange& ex, std::vector<std::string>& out) {
    for (auto& [name, acct] : ex.accounts) {
        const std::string status = status_for(equity(ex, acct), acct.debt);
        if (status == acct.status) {
            continue;
        }
        acct.status = status;
        out.push_back("account " + name + " " + status);
        if (status == "liquidating") {
            for (Order* order : open_orders(ex, "", name)) {
                close_order(ex, *order, "cancelled");
                out.push_back("order " + std::to_string(order->id) + " cancelled");
            }
        }
    }
}
