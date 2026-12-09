// report: the reports and the audit (report.hpp).

#include "report.hpp"

#include <map>
#include <optional>
#include <set>

#include "accounts.hpp"
#include "risk.hpp"

namespace {

std::string level_line(const Exchange& ex, const std::string& name, Int price,
                       const std::vector<Int>& ids) {
    Int total = 0;
    std::string parts;
    for (const Int id : ids) {
        const Int visible = ex.orders.at(id).visible;
        total += visible;
        parts += (parts.empty() ? "" : " ") + std::to_string(id) + "/" + std::to_string(visible);
    }
    return name + " " + std::to_string(price) + " " + std::to_string(total) + ": " + parts;
}

bool conserved(const Exchange& ex) {
    std::set<std::string> assets;
    for (const auto& [asset, amount] : ex.supply) {
        assets.insert(asset);
    }
    for (const auto& [name, acct] : ex.accounts) {
        for (const auto& [asset, amount] : acct.balances) {
            assets.insert(asset);
        }
    }
    for (const std::string& asset : assets) {
        Int total = asset == "USD" ? ex.fees : 0;
        for (const auto& [name, acct] : ex.accounts) {
            total += balance(acct, asset);
        }
        const auto supply = ex.supply.find(asset);
        if (total != (supply == ex.supply.end() ? 0 : supply->second)) {
            return false;
        }
    }
    return true;
}

bool reservations_hold(const Exchange& ex) {
    for (const auto& [name, acct] : ex.accounts) {
        for (const auto& [asset, amount] : acct.reserved) {
            if (amount < 0 || amount > balance(acct, asset)) {
                return false;
            }
        }
    }
    return true;
}

bool uncrossed(const Exchange& ex) {
    for (const auto& [sym, inst] : ex.instruments) {
        const std::optional<Int> bid = best_price(inst, "buy");
        const std::optional<Int> ask = best_price(inst, "sell");
        if (inst.phase == "continuous" && bid && ask && *bid >= *ask) {
            return false;
        }
    }
    return true;
}

bool indexed(const Exchange& ex) {
    std::map<Int, Int> seen;
    for (const auto& [sym, inst] : ex.instruments) {
        for (const std::string side : {"buy", "sell"}) {
            for (const auto& [price, ids] : inst.levels(side)) {
                if (ids.empty()) {
                    return false;
                }
                for (const Int id : ids) {
                    const auto found = ex.orders.find(id);
                    if (found == ex.orders.end()) {
                        return false;
                    }
                    const Order& order = found->second;
                    if (!is_in_book(order.status) || order.sym != inst.sym) {
                        return false;
                    }
                    if (order.side != side || order.price != price) {
                        return false;
                    }
                    seen[id] += 1;
                }
            }
        }
    }
    for (const auto& [id, order] : ex.orders) {
        const Int expected = is_in_book(order.status) ? 1 : 0;
        const auto found = seen.find(id);
        if ((found == seen.end() ? 0 : found->second) != expected) {
            return false;
        }
    }
    return true;
}

}  // namespace

std::vector<std::string> book_lines(const Exchange& ex, const Instrument& inst) {
    const std::string last = inst.last > 0 ? std::to_string(inst.last) : "none";
    std::vector<std::string> lines{"book " + inst.sym + " " + inst.phase + " last " + last};
    for (auto it = inst.asks.rbegin(); it != inst.asks.rend(); ++it) {
        lines.push_back(level_line(ex, "ask", it->first, it->second));
    }
    for (auto it = inst.bids.rbegin(); it != inst.bids.rend(); ++it) {
        lines.push_back(level_line(ex, "bid", it->first, it->second));
    }
    return lines;
}

std::vector<std::string> trades_lines(const Exchange& ex) {
    if (ex.trades.empty()) {
        return {"no trades"};
    }
    return ex.trades;
}

std::vector<std::string> portfolio_lines(Exchange& ex, const Account& acct) {
    std::vector<std::string> lines{"portfolio " + acct.name + " " + acct.status + " equity " +
                                   std::to_string(equity(ex, acct)) + " debt " +
                                   std::to_string(acct.debt)};
    for (const std::string& line : asset_lines(acct)) {
        lines.push_back(line);
    }
    for (const auto& [sym, amount] : acct.positions) {
        if (amount != 0) {
            lines.push_back("position " + sym + " " + std::to_string(amount));
        }
    }
    std::string ids;
    for (const Order* order : open_orders(ex, "", acct.name)) {
        ids += (ids.empty() ? "" : " ") + std::to_string(order->id);
    }
    lines.push_back("open " + (ids.empty() ? std::string("none") : ids));
    return lines;
}

std::string order_line(const Order& order) {
    const std::string price = order.price > 0 ? std::to_string(order.price) : "market";
    return "order " + std::to_string(order.id) + " " + order.account + " " + order.side + " " +
           order.sym + " " + order.kind() + " qty " + std::to_string(order.qty) + " filled " +
           std::to_string(order.filled) + " price " + price + " " + order.status;
}

std::vector<std::string> audit_lines(const Exchange& ex) {
    const std::vector<std::pair<std::string, bool>> checks{
        {"conservation", conserved(ex)},
        {"reservations", reservations_hold(ex)},
        {"uncrossed", uncrossed(ex)},
        {"index", indexed(ex)},
    };
    std::vector<std::string> lines;
    for (const auto& [name, ok] : checks) {
        lines.push_back("audit " + name + " " + (ok ? "pass" : "fail"));
    }
    return lines;
}
