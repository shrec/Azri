// commands: the command script and its dispatch (the rules: commands.hpp).

#include "commands.hpp"

#include <map>
#include <set>
#include <tuple>
#include <utility>

#include "accounts.hpp"
#include "matching.hpp"
#include "phases.hpp"
#include "report.hpp"
#include "risk.hpp"

namespace {

using Args = std::vector<std::string>;
using Bounds = std::pair<Int, Int>;

constexpr Bounds price_bounds{1, 1000000};
constexpr Bounds qty_bounds{1, 1000000};
constexpr Bounds amount_bounds{1, 1000000000};
constexpr Bounds order_id_bounds{1, 1000000000};
constexpr Bounds fee_bounds{0, 1000};
constexpr Bounds time_bounds{0, 1000000000};
constexpr Bounds expire_bounds{1, 1000000000};
constexpr Bounds peg_bounds{0, 1000000};
constexpr Bounds limit_bounds{0, 1000000};
constexpr Bounds rate_bounds{0, 10000};

// A refused command; its reason is the text of the error line.
struct Refused {
    std::string reason;
};

struct Usage {
    std::string text;
    std::size_t low = 0;
    std::size_t high = 0;
};

const std::map<std::string, Usage> usages{
    {"instrument", {"instrument <sym> <ref>", 3, 3}},
    {"fees", {"fees <sym> <maker> <taker>", 4, 4}},
    {"phase", {"phase <sym> <phase>", 3, 3}},
    {"account", {"account <name>", 2, 2}},
    {"deposit", {"deposit <name> <asset> <amount>", 4, 4}},
    {"withdraw", {"withdraw <name> <asset> <amount>", 4, 4}},
    {"borrow", {"borrow <name> <amount>", 3, 3}},
    {"repay", {"repay <name> <amount>", 3, 3}},
    {"limit", {"limit <name> <sym> <qty>", 4, 4}},
    {"buy", {"buy <name> <sym> <qty> <price>|market [options]", 5, 11}},
    {"sell", {"sell <name> <sym> <qty> <price>|market [options]", 5, 11}},
    {"cancel", {"cancel <id>", 2, 2}},
    {"amend", {"amend <id> <qty> <price>", 4, 4}},
    {"clock", {"clock <time>", 2, 2}},
    {"interest", {"interest <bps>", 2, 2}},
    {"snapshot", {"snapshot <name>", 2, 2}},
    {"restore", {"restore <name>", 2, 2}},
    {"book", {"book <sym>", 2, 2}},
    {"trades", {"trades", 1, 1}},
    {"portfolio", {"portfolio <name>", 2, 2}},
    {"order", {"order <id>", 2, 2}},
    {"audit", {"audit", 1, 1}},
};

Int number(const std::string& token, Bounds bounds) {
    if (token.empty() || token.size() > 10) {
        throw Refused{"bad number " + token};
    }
    Int value = 0;
    for (const char c : token) {
        if (c < '0' || c > '9') {
            throw Refused{"bad number " + token};
        }
        value = value * 10 + (c - '0');
    }
    if (value < bounds.first || value > bounds.second) {
        throw Refused{"bad number " + token};
    }
    return value;
}

bool all_in(const std::string& token, char low, char high) {
    for (const char c : token) {
        if (c < low || c > high) {
            return false;
        }
    }
    return true;
}

bool is_symbol(const std::string& token) {
    return !token.empty() && token.size() <= 8 && all_in(token, 'A', 'Z') && token != "USD";
}

bool is_name(const std::string& token) {
    return !token.empty() && token.size() <= 16 && all_in(token, 'a', 'z');
}

Instrument& symbol(Exchange& ex, const std::string& token) {
    if (!is_symbol(token)) {
        throw Refused{"bad name " + token};
    }
    const auto found = ex.instruments.find(token);
    if (found == ex.instruments.end()) {
        throw Refused{"unknown instrument " + token};
    }
    return found->second;
}

Account& account(Exchange& ex, const std::string& token) {
    if (!is_name(token)) {
        throw Refused{"bad name " + token};
    }
    const auto found = ex.accounts.find(token);
    if (found == ex.accounts.end()) {
        throw Refused{"unknown account " + token};
    }
    return found->second;
}

std::string asset(const Exchange& ex, const std::string& token) {
    if (token != "USD" && !ex.instruments.contains(token)) {
        throw Refused{"unknown asset " + token};
    }
    return token;
}

Order& order_of(Exchange& ex, const std::string& token) {
    const Int id = number(token, order_id_bounds);
    const auto found = ex.orders.find(id);
    if (found == ex.orders.end()) {
        throw Refused{"unknown order " + std::to_string(id)};
    }
    return found->second;
}

std::string snapshot_name(const std::string& token) {
    if (!is_name(token)) {
        throw Refused{"bad name " + token};
    }
    return token;
}

void cmd_instrument(Session& session, const Args& args, Lines& out) {
    Exchange& ex = session.ex;
    if (!is_symbol(args[0])) {
        throw Refused{"bad name " + args[0]};
    }
    if (ex.instruments.contains(args[0])) {
        throw Refused{"instrument " + args[0] + " exists"};
    }
    const Int ref = number(args[1], price_bounds);
    Instrument inst;
    inst.sym = args[0];
    inst.ref = ref;
    ex.instruments[args[0]] = inst;
    out.push_back("ok");
}

void cmd_fees(Session& session, const Args& args, Lines& out) {
    Exchange& ex = session.ex;
    Instrument& inst = symbol(ex, args[0]);
    const Int maker = number(args[1], fee_bounds);
    const Int taker = number(args[2], fee_bounds);
    if (!open_orders(ex, inst.sym, "").empty()) {
        throw Refused{"instrument " + inst.sym + " has open orders"};
    }
    inst.maker = maker;
    inst.taker = taker;
    out.push_back("ok");
}

void cmd_phase(Session& session, const Args& args, Lines& out) {
    Instrument& inst = symbol(session.ex, args[0]);
    if (!is_phase(args[1])) {
        throw Refused{"bad phase " + args[1]};
    }
    if (const std::optional<std::string> reason = set_phase(session.ex, inst, args[1], out)) {
        throw Refused{*reason};
    }
}

void cmd_account(Session& session, const Args& args, Lines& out) {
    Exchange& ex = session.ex;
    if (!is_name(args[0])) {
        throw Refused{"bad name " + args[0]};
    }
    if (ex.accounts.contains(args[0])) {
        throw Refused{"account " + args[0] + " exists"};
    }
    Account acct;
    acct.name = args[0];
    ex.accounts[args[0]] = acct;
    out.push_back("ok");
}

void cmd_deposit(Session& session, const Args& args, Lines& out) {
    Exchange& ex = session.ex;
    Account& acct = account(ex, args[0]);
    const std::string name = asset(ex, args[1]);
    const Int amount = number(args[2], amount_bounds);
    add_balance(acct, name, amount);
    add_supply(ex, name, amount);
    out.push_back("ok");
}

void cmd_withdraw(Session& session, const Args& args, Lines& out) {
    Exchange& ex = session.ex;
    Account& acct = account(ex, args[0]);
    const std::string name = asset(ex, args[1]);
    const Int amount = number(args[2], amount_bounds);
    if (available(acct, name) < amount) {
        throw Refused{"insufficient " + name};
    }
    if (acct.debt > 0 && !stays_active(ex, acct, -asset_value(ex, name, amount), 0)) {
        throw Refused{"margin refused"};
    }
    add_balance(acct, name, -amount);
    add_supply(ex, name, -amount);
    out.push_back("ok");
}

void cmd_borrow(Session& session, const Args& args, Lines& out) {
    Exchange& ex = session.ex;
    Account& acct = account(ex, args[0]);
    const Int amount = number(args[1], amount_bounds);
    if (!stays_active(ex, acct, 0, amount)) {
        throw Refused{"margin refused"};
    }
    add_balance(acct, "USD", amount);
    acct.debt += amount;
    add_supply(ex, "USD", amount);
    out.push_back("ok");
}

void cmd_repay(Session& session, const Args& args, Lines& out) {
    Exchange& ex = session.ex;
    Account& acct = account(ex, args[0]);
    const Int amount = number(args[1], amount_bounds);
    if (amount > acct.debt) {
        throw Refused{"repay exceeds debt"};
    }
    if (amount > available(acct, "USD")) {
        throw Refused{"insufficient USD"};
    }
    add_balance(acct, "USD", -amount);
    acct.debt -= amount;
    add_supply(ex, "USD", -amount);
    out.push_back("ok");
}

void cmd_limit(Session& session, const Args& args, Lines& out) {
    Exchange& ex = session.ex;
    Account& acct = account(ex, args[0]);
    const Instrument& inst = symbol(ex, args[1]);
    acct.limits[inst.sym] = number(args[2], limit_bounds);
    out.push_back("ok");
}

struct Options {
    std::string tif = "GTC";
    Int display = 0;
    Int stop = 0;
    Int expire = 0;
    Int peg = -1;
    Int min_qty = 0;
};

void option_value(const std::string& key, const std::string& value, Int qty, Int price,
                  const std::string& token, Options& options) {
    if (key == "tif") {
        if ((value != "GTC" && value != "IOC" && value != "FOK") || price == 0) {
            throw Refused{"bad option " + token};
        }
        options.tif = value;
        return;
    }
    const Bounds bounds = key == "display" || key == "min" ? qty_bounds
                          : key == "stop"                  ? price_bounds
                          : key == "peg"                   ? peg_bounds
                                                           : expire_bounds;
    Int result = 0;
    try {
        result = number(value, bounds);
    } catch (const Refused&) {
        throw Refused{"bad option " + token};
    }
    if ((key == "display" && (price == 0 || result > qty)) || (key == "peg" && price == 0) ||
        (key == "min" && result > qty)) {
        throw Refused{"bad option " + token};
    }
    if (key == "display") {
        options.display = result;
    } else if (key == "stop") {
        options.stop = result;
    } else if (key == "peg") {
        options.peg = result;
    } else if (key == "min") {
        options.min_qty = result;
    } else {
        options.expire = result;
    }
}

Options parse_options(const Args& args, std::size_t first, Int qty, Int price) {
    Options options;
    std::set<std::string> seen;
    for (std::size_t index = first; index < args.size(); ++index) {
        const std::string& token = args[index];
        const std::size_t sep = token.find('=');
        const std::string key = sep == std::string::npos ? token : token.substr(0, sep);
        const bool known = key == "tif" || key == "display" || key == "stop" || key == "expire" ||
                           key == "peg" || key == "min";
        if (sep == std::string::npos || !known || seen.contains(key)) {
            throw Refused{"bad option " + token};
        }
        seen.insert(key);
        option_value(key, token.substr(sep + 1), qty, price, token, options);
        if ((seen.contains("peg") && seen.contains("stop")) ||
            (seen.contains("min") && options.tif == "FOK")) {
            throw Refused{"bad option " + token};
        }
    }
    return options;
}

std::optional<std::string> entry_refusal(const Exchange& ex, const Instrument& inst,
                                         const Account& acct, const Order& order) {
    if (acct.status == "liquidating") {
        return "account liquidating";
    }
    if (acct.status == "margin-call" && order.side == "buy") {
        return "account in margin call";
    }
    if (inst.phase == "closed") {
        return "market closed";
    }
    if (order.expire > 0 && order.expire <= ex.clock) {
        return "already expired";
    }
    if (inst.phase == "auction" && order.stop == 0 && (order.price == 0 || order.tif != "GTC")) {
        return "needs continuous trading";
    }
    return std::nullopt;
}

void cmd_order(Session& session, const std::string& side, const Args& args, Lines& out) {
    Exchange& ex = session.ex;
    Account& acct = account(ex, args[0]);
    Instrument& inst = symbol(ex, args[1]);
    const Int qty = number(args[2], qty_bounds);
    const Int price = args[3] == "market" ? 0 : number(args[3], price_bounds);
    const Options options = parse_options(args, 4, qty, price);
    ex.next_order += 1;
    Order& order = ex.orders[ex.next_order];
    order.id = ex.next_order;
    order.account = acct.name;
    order.side = side;
    order.sym = inst.sym;
    order.qty = qty;
    order.price = price;
    order.cap = price;
    order.tif = options.tif;
    order.display = options.display;
    order.stop = options.stop;
    order.expire = options.expire;
    order.peg = options.peg;
    order.min_qty = options.min_qty;
    const std::string id = std::to_string(order.id);
    if (const std::optional<std::string> reason = entry_refusal(ex, inst, acct, order)) {
        order.status = "rejected";
        out.push_back("order " + id + " rejected: " + *reason);
    } else if (order.stop > 0) {
        order.status = "stop-waiting";
        out.push_back("order " + id + " stop-waiting");
        check_stops(ex, inst, out);
    } else if (inst.phase == "halted") {
        out.push_back("order " + id + " new");
    } else {
        activate_checked(ex, order, out);
    }
}

void cmd_cancel(Session& session, const Args& args, Lines& out) {
    Order& order = order_of(session.ex, args[0]);
    if (!is_open(order.status)) {
        throw Refused{"order " + std::to_string(order.id) + " is " + order.status};
    }
    close_order(session.ex, order, "cancelled");
    out.push_back("order " + std::to_string(order.id) + " cancelled");
}

void cmd_amend(Session& session, const Args& args, Lines& out) {
    Exchange& ex = session.ex;
    Order& order = order_of(ex, args[0]);
    const Int qty = number(args[1], qty_bounds);
    const Int price = number(args[2], price_bounds);
    if (!is_in_book(order.status)) {
        throw Refused{"order " + std::to_string(order.id) + " is " + order.status};
    }
    Instrument& inst = ex.instruments.at(order.sym);
    if (inst.phase != "auction" && inst.phase != "continuous") {
        throw Refused{"amend needs auction or continuous"};
    }
    if (order.peg >= 0) {
        throw Refused{"order " + std::to_string(order.id) + " is pegged"};
    }
    if (const std::optional<std::string> reason = amend(ex, order, qty, price, out)) {
        throw Refused{*reason};
    }
    check_stops(ex, inst, out);
}

void cmd_clock(Session& session, const Args& args, Lines& out) {
    const Int time = number(args[0], time_bounds);
    if (time < session.ex.clock) {
        throw Refused{"clock goes back"};
    }
    advance_clock(session.ex, time, out);
}

void cmd_interest(Session& session, const Args& args, Lines& out) {
    session.ex.interest = number(args[0], rate_bounds);
    out.push_back("ok");
}

void cmd_snapshot(Session& session, const Args& args, Lines& out) {
    const std::string name = snapshot_name(args[0]);
    session.snapshots[name] = session.ex;
    out.push_back("snapshot " + name);
}

void cmd_restore(Session& session, const Args& args, Lines& out) {
    const std::string name = snapshot_name(args[0]);
    const auto found = session.snapshots.find(name);
    if (found == session.snapshots.end()) {
        throw Refused{"unknown snapshot " + name};
    }
    session.ex = found->second;
    out.push_back("restore " + name);
}

void append(Lines& out, const std::vector<std::string>& lines) {
    out.insert(out.end(), lines.begin(), lines.end());
}

// The reports: book, trades, portfolio, order, audit.
void cmd_report(Session& session, const std::string& name, const Args& args, Lines& out) {
    Exchange& ex = session.ex;
    if (name == "book") {
        append(out, book_lines(ex, symbol(ex, args[0])));
    } else if (name == "trades") {
        append(out, trades_lines(ex));
    } else if (name == "portfolio") {
        append(out, portfolio_lines(ex, account(ex, args[0])));
    } else if (name == "order") {
        out.push_back(order_line(order_of(ex, args[0])));
    } else {
        append(out, audit_lines(ex));
    }
}

void dispatch(Session& session, const std::string& name, const Args& args, Lines& out) {
    using Handler = void (*)(Session&, const Args&, Lines&);
    static const std::map<std::string, Handler> handlers{
        {"instrument", cmd_instrument}, {"fees", cmd_fees},       {"phase", cmd_phase},
        {"account", cmd_account},       {"deposit", cmd_deposit}, {"withdraw", cmd_withdraw},
        {"borrow", cmd_borrow},         {"repay", cmd_repay},     {"cancel", cmd_cancel},
        {"amend", cmd_amend},           {"clock", cmd_clock},     {"snapshot", cmd_snapshot},
        {"restore", cmd_restore},
        {"limit", cmd_limit},
        {"interest", cmd_interest},
    };
    if (name == "buy" || name == "sell") {
        cmd_order(session, name, args, out);
    } else if (const auto found = handlers.find(name); found != handlers.end()) {
        found->second(session, args, out);
    } else {
        cmd_report(session, name, args, out);
    }
}

void run_command(Session& session, const Args& tokens, Lines& out) {
    const auto usage = usages.find(tokens[0]);
    if (usage == usages.end()) {
        throw Refused{"unknown command " + tokens[0]};
    }
    if (tokens.size() < usage->second.low || tokens.size() > usage->second.high) {
        throw Refused{"usage: " + usage->second.text};
    }
    dispatch(session, tokens[0], Args(tokens.begin() + 1, tokens.end()), out);
}

Args split_tokens(const std::string& line) {
    Args tokens;
    std::string token;
    for (const char c : line) {
        if (c == ' ') {
            if (!token.empty()) {
                tokens.push_back(token);
            }
            token.clear();
        } else {
            token += c;
        }
    }
    if (!token.empty()) {
        tokens.push_back(token);
    }
    return tokens;
}

}  // namespace

std::vector<std::string> run_script(const std::string& text) {
    Session session;
    Lines out;
    std::size_t begin = 0;
    while (begin <= text.size()) {
        std::size_t end = text.find('\n', begin);
        if (end == std::string::npos) {
            end = text.size();
        }
        std::string line = text.substr(begin, end - begin);
        begin = end + 1;
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        const Args tokens = split_tokens(line);
        if (tokens.empty() || tokens[0][0] == '#') {
            continue;
        }
        try {
            run_command(session, tokens, out);
        } catch (const Refused& refused) {
            out.push_back("error: " + refused.reason);
        }
        update_statuses(session.ex, out);
    }
    return out;
}
