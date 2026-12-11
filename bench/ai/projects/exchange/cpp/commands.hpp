#pragma once

// commands: the command script and its dispatch. Every rule of the exchange is stated
// here once; the other modules implement it.
//
// RUN
// `main <script>` runs the command script <script> and prints to stdout. Without exactly
// one argument it prints "usage: main <script>" and exits 2; when it cannot read the
// script it prints "cannot read <script>" and exits 1; otherwise it exits 0.
// Each line loses one trailing CR and is split at spaces into tokens (empty tokens are
// dropped). A line without tokens, or whose first token starts with '#', is skipped;
// every other line is one command. A refused command prints exactly one line
// "error: <reason>" and changes nothing. After every command, refused or not, the
// account statuses are recomputed (RISK).
//
// VALUES
// A number is 1 to 10 digits 0-9 (no sign) within the bounds of its field, else
// "bad number <token>": price, stop and reference 1..1000000; quantity and display
// 1..1000000; amount 1..1000000000; order id 1..1000000000; fee 0..1000 basis points;
// clock time 0..1000000000; expire 1..1000000000; peg offset and position limit
// 0..1000000; interest rate 0..10000 basis points. All arithmetic is on integers; every
// division divides a non-negative value and rounds down.
// A symbol is 1-8 letters A-Z other than USD; an account or snapshot name is 1-16
// letters a-z; anything else in their place is "bad name <token>". The assets are USD
// and the instrument symbols. Arguments are checked left to right and the first failure
// is the reason. An unknown first token is "unknown command <token>"; a wrong number of
// tokens is "usage: <usage>", the usage as written below. Names that do not exist are
// "unknown account <name>", "unknown instrument <sym>", "unknown order <id>".
//
// COMMANDS (usage: output)
// instrument <sym> <ref>: "ok". A new instrument with base asset <sym> and quote asset
//   USD, reference price <ref>, phase closed, fees 0 0 and no last price.
//   "instrument <sym> exists".
// fees <sym> <maker> <taker>: "ok". The maker and taker fees in basis points; refused
//   with "instrument <sym> has open orders" while the instrument has an open order.
// phase <sym> <phase>: "phase <sym> <phase>", then the lines of the transition (PHASES).
//   A phase other than closed, auction, continuous, halted is "bad phase <token>".
// account <name>: "ok". A new account: status active, debt 0. "account <name> exists".
// deposit <name> <asset> <amount>: "ok". Any other asset is "unknown asset <token>".
// withdraw <name> <asset> <amount>: "ok". Needs available >= amount ("insufficient
//   <asset>"); with debt > 0 the account must stay active ("margin refused"), the
//   asset valued as in RISK.
// borrow <name> <amount>: "ok". USD balance and debt grow by amount; the account must
//   stay active ("margin refused").
// repay <name> <amount>: "ok". amount <= debt ("repay exceeds debt") and <= available
//   USD ("insufficient USD"); USD balance and debt shrink by amount.
// limit <name> <sym> <qty>: "ok". Sets the position limit of the account in the
//   instrument, qty 0..1000000, replacing an earlier one. It is checked when an order is
//   activated (ORDERS) and changes no order already open. Without a limit an account has
//   no limit.
// buy <name> <sym> <qty> <price>|market [options], and sell likewise: ORDERS.
// cancel <id>: "order <id> cancelled"; only an open order ("order <id> is <status>").
// amend <id> <qty> <price>: AMEND.
// clock <time>: "clock <time>", then the interest lines (RISK), then "order <id> expired"
//   for every open order whose expire is <= time, in id order. time < clock is "clock
//   goes back". The clock starts at 0.
// interest <bps>: "ok". Sets the borrow interest rate, bps 0..10000 basis points per
//   1,000 time units, replacing the earlier one; it starts at 0 and counts from the next
//   clock on (RISK).
// snapshot <name>: "snapshot <name>". It saves a deep copy of the whole state (not the
//   snapshots), the position limits, the pegs and minimums of orders, the interest rate
//   and the remainders of the accounts included; a name saved again is replaced.
// restore <name>: "restore <name>". The state becomes a deep copy of the snapshot (so the
//   limits, the rate, the remainders and the clock are those of the snapshot);
//   "unknown snapshot <name>".
// book <sym>, trades, portfolio <name>, order <id>, audit: REPORTS.
//
// ORDERS
// Options, in any order, each at most once: tif=GTC|IOC|FOK (default GTC),
// display=<qty> (an iceberg, at most qty), stop=<price> (a stop order),
// expire=<time>. tif and display need a price, not market. Anything else is
// "bad option <token>". Kinds: limit, market, stop-limit (a price and a stop),
// stop-market (market and a stop).
// Two more options: peg=<offset> (a pegged order) and min=<qty> (a minimum quantity,
// 1 to the order's qty). peg needs a price, not market, and cannot go with stop=; min
// cannot go with tif=FOK; of two options that cannot go together the later token is the
// "bad option <token>". A buy or sell has 5 to 11 tokens.
// An order that passes these checks takes the next order id (from 1) and stays in the
// order index. The first of these that holds rejects it, "order <id> rejected: <reason>":
// the account is liquidating ("account liquidating"); it is margin-call and the order a
// buy ("account in margin call"); the phase is closed ("market closed"); expire <= clock
// ("already expired"); the phase is auction, it is no stop order, and it is market or
// IOC or FOK ("needs continuous trading"). Otherwise a stop order prints "order <id>
// stop-waiting" and the stop check runs; in the halted phase the order is queued,
// "order <id> new"; anything else is activated.
// Activation (at entry, at a trigger, at the resume of a halt) ends with the line
// "order <id> <status>". It starts by pricing a pegged order (below). The two account
// checks above reject it again; then it is rejected "position limit" when its account
// has a limit in the instrument and, for a buy, the account's position + the quantity
// left of its other open buy orders in the instrument + the quantity left of the order is
// more than the limit (for a sell the same with the position negated and the open sell
// orders). It reserves: a limit buy price*qty + price*qty*max(maker, taker)/10000 USD, a
// market buy all available USD (more than 0), a sell qty of the base; available =
// balance - reserved, and too little is "rejected: insufficient funds". In the auction
// it rests. In continuous trading a FOK order is cancelled, with no trade, unless the
// remaining quantity of the crossing orders of other accounts covers it; an order with
// min is cancelled the same way ("order <id> cancelled") unless that quantity covers
// min; then the order matches. min is checked at activation only.
// After matching: nothing left is filled; a GTC limit rests at the back of its level
// (resting, or partially-filled after a fill); anything else is cancelled. A finished
// order (filled, cancelled, expired, rejected) releases what it still reserves.
// Matching: while the order has quantity left and the best level of the other side
// crosses it (best ask <= buy price, best bid >= sell price; a market order crosses
// every level), the first order R of that level, in time order:
//   R of the same account is cancelled, "order <R> cancelled" (self-trade
//   prevention), and matching goes on;
//   q = min(quantity left, R's visible quantity); a market buy lowers q to the largest
//   whose cost p*q + p*q*taker/10000 its reservation still pays, and q = 0 ends it;
//   q trades at R's price, R the maker and the order the taker. An iceberg R left with
//   quantity but none visible shows min(display, left) and moves to the back of its
//   level, losing its time priority; matching goes on in the same sweep.
// Settlement of q at p: n = p*q; each side's fee is n*bps/10000 with the bps of its
// role; the buyer pays n + fee USD out of its reservation and gets q of the base; the
// seller gives q of the base out of its reservation and gets n - fee USD; the fees go to
// the exchange; positions change by +q and -q; the last price becomes p; the line is
// "trade <n> <sym> <q>@<p> buy <id> sell <id> fees <buyer fee> <seller fee>", trades
// numbered from 1.
// Stop check, in continuous trading only: the stop-waiting order of the instrument with
// the smallest id whose stop holds (a buy when mark >= stop, a sell when mark <= stop)
// prints "order <id> triggered" and is activated as its limit or market order; this
// repeats until none holds (a cascade). It runs after a stop order enters, after every
// activation at entry or resume, after an amend, after an uncross and at a resume.
// Pegged orders: a pegged order's price is, for a buy, min(stated price, mark - offset)
// and, for a sell, max(stated price, mark + offset), never below 1. It is computed when
// its activation starts (a rejected order shows it); before that the order has its stated
// price, and in the auction and halted phases it is not computed again. In continuous
// trading the price is computed again by re-pricing, which opens every round of the stop
// check, so it runs after the matching of an order ends and after an uncross, before a
// trigger is looked for. A pass visits the pegged orders of the instrument in the book
// (resting or partially-filled) in id order, each priced with the mark of its turn (one
// that has left the book is skipped), and passes repeat until one changes no price. An
// order whose price changes needs the reservation of its quantity left at the new price:
// with less available (what it reserves itself counts as available) it is cancelled,
// "order <id> cancelled"; else it leaves its level, losing its time priority, reserves
// for the new price, prints "order <id> repriced <price>" and enters again like a new
// order with its id: it matches as taker, then the line "order <id> <status>". Its
// status stays as it was until that line. Re-pricing repeats neither the two account
// checks nor the position limit. order <id> and book show the current price and do not
// mark a pegged order.
//
// AMEND
// The order must be resting or partially-filled ("order <id> is <status>"), the phase
// auction or continuous ("amend needs auction or continuous") and the order not pegged
// ("order <id> is pegged"); qty is the new
// quantity left. The same price with qty <= left keeps the time priority: visible =
// min(visible, qty) and the reservation shrinks to that of the new quantity. Anything
// else loses it: the order leaves its level, reserves for the new price and quantity
// (too little available is "insufficient funds", and the order stays unchanged), and
// enters again like a new order with its id (in continuous trading it matches as
// taker). The lines: "order <id> amended", any trades, "order <id> <status>". An amend
// repeats neither the two account checks nor the position limit.
//
// PHASES
// Allowed moves: closed -> auction; auction -> continuous; continuous -> halted,
// auction or closed; halted -> continuous. Any other is "cannot go from <a> to <b>".
// An instrument starts closed. Auction -> continuous uncrosses the book: for each
// distinct price P of its orders, B = quantity left of the buys at >= P and S of the
// sells at <= P; the price with the largest min(B, S) wins, then the smallest |B - S|,
// then the smallest |P - mark|, then the lower price. It prints "uncross <sym> <P>
// <volume>", or "uncross <sym> none" when the volume is 0. Then the best buy (highest
// price, then time) and the best sell (lowest price, then time), while they are at P
// or better, trade min(their quantities left, volume still to trade) at P, both paying
// the maker fee; when both belong to one account the one with the larger id is
// cancelled instead. A filled order leaves the book; the others keep their priority and
// show min(display, left). The uncross ignores min and uses the prices pegged orders
// have. Then the stop check. In the halted phase nothing matches, no stop triggers and
// no pegged order is priced again; orders are queued. Halted -> continuous runs the stop
// check, then activates each queued order in id order.
//
// RISK
// mark = the last price, or the reference price before the first trade. equity = USD
// balance + the sum over instruments of base balance * mark - debt. Status: active when
// debt = 0 or 2*equity >= debt; else margin-call when 4*equity >= debt; else
// liquidating. Accounts are recomputed in name order; a change prints "account <name>
// <status>", and an account that becomes liquidating has each of its open orders
// cancelled in id order ("order <id> cancelled").
// Interest: one rate for the whole exchange, set by interest <bps> (0 at the start). An
// accepted clock <time> accrues it after its line "clock <time>" and before any order
// expires: dt = time - the clock before the command; for each account in name order,
// whatever its status, total = debt*rate*dt + carried; accrued = total / 10000000
// (rounded down: the rate is per 1,000 time units, 10000*1000); carried = total -
// accrued*10000000; debt grows by accrued; when accrued > 0 the line "interest <name>
// <accrued>". The debt and the rate are those when the clock command runs: the rate
// counts for the whole dt, and a new rate counts from the next clock on. carried (0 for a
// new account) stays with its account, also while its debt is 0, and is never dropped.
// A refused clock accrues nothing; a clock to the same time has dt = 0. The USD balance
// does not change, so the conservation check of audit is unchanged (debt is not a
// balance). portfolio shows the debt with its interest and not carried. The recompute of
// statuses after the command runs after the accrual and the expiries, so interest can
// start a margin call or a liquidation, which cancels open orders as above; nothing else
// in RISK changes. No script lets a debt exceed 10^15 (1000000000000000), the bound up to
// which Python and C++ give the same numbers.
//
// REPORTS
// book <sym>: "book <sym> <phase> last <price>|none", then every ask level from the
//   highest price down, then every bid level from the highest price down, each
//   "ask|bid <price> <visible total>: <id>/<visible> ..." in time order.
// trades: every trade line so far, or "no trades".
// portfolio <name>: "portfolio <name> <status> equity <e> debt <d>"; per asset in name
//   order with a non-zero balance or reservation "<asset> <balance> reserved <r>"; per
//   non-zero position "position <sym> <n>"; "open <id> ..." or "open none".
// order <id>: "order <id> <account> <side> <sym> <kind> qty <qty> filled <filled> price
//   <price>|market <status>"; qty is filled plus left.
// audit: "audit <check> pass|fail" for conservation (per asset the balances, plus the
//   fees for USD, equal deposits + borrows - withdrawals - repays), reservations (each
//   is between 0 and its balance), uncrossed (no continuous book has best bid >= best
//   ask) and index (every resting or partially-filled order is in exactly one level,
//   the one of its side and price, and every level entry is such an order).
// Open orders: new, stop-waiting, resting, partially-filled.

#include <map>
#include <string>
#include <vector>

#include "book.hpp"

struct Session {
    Exchange ex;
    std::map<std::string, Exchange> snapshots;
};

// Runs every command of the script text; the output lines.
std::vector<std::string> run_script(const std::string& text);
