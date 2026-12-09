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
// clock time 0..1000000000; expire 1..1000000000. All arithmetic is on integers; every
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
// buy <name> <sym> <qty> <price>|market [options], and sell likewise: ORDERS.
// cancel <id>: "order <id> cancelled"; only an open order ("order <id> is <status>").
// amend <id> <qty> <price>: AMEND.
// clock <time>: "clock <time>", then "order <id> expired" for every open order whose
//   expire is <= time, in id order. time < clock is "clock goes back". The clock
//   starts at 0.
// snapshot <name>: "snapshot <name>". It saves a deep copy of the whole state (not the
//   snapshots); a name saved again is replaced.
// restore <name>: "restore <name>". The state becomes a deep copy of the snapshot;
//   "unknown snapshot <name>".
// book <sym>, trades, portfolio <name>, order <id>, audit: REPORTS.
//
// ORDERS
// Options, in any order, each at most once: tif=GTC|IOC|FOK (default GTC),
// display=<qty> (an iceberg, at most qty), stop=<price> (a stop order),
// expire=<time>. tif and display need a price, not market. Anything else is
// "bad option <token>". Kinds: limit, market, stop-limit (a price and a stop),
// stop-market (market and a stop).
// An order that passes these checks takes the next order id (from 1) and stays in the
// order index. The first of these that holds rejects it, "order <id> rejected: <reason>":
// the account is liquidating ("account liquidating"); it is margin-call and the order a
// buy ("account in margin call"); the phase is closed ("market closed"); expire <= clock
// ("already expired"); the phase is auction, it is no stop order, and it is market or
// IOC or FOK ("needs continuous trading"). Otherwise a stop order prints "order <id>
// stop-waiting" and the stop check runs; in the halted phase the order is queued,
// "order <id> new"; anything else is activated.
// Activation (at entry, at a trigger, at the resume of a halt) ends with the line
// "order <id> <status>". The two account checks above reject it again. It reserves: a
// limit buy price*qty + price*qty*max(maker, taker)/10000 USD, a market buy all
// available USD (more than 0), a sell qty of the base; available = balance - reserved,
// and too little is "rejected: insufficient funds". In the auction it rests. In
// continuous trading a FOK order is cancelled, with no trade, unless the remaining
// quantity of the crossing orders of other accounts covers it; then the order matches.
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
//
// AMEND
// The order must be resting or partially-filled ("order <id> is <status>") and the
// phase auction or continuous ("amend needs auction or continuous"); qty is the new
// quantity left. The same price with qty <= left keeps the time priority: visible =
// min(visible, qty) and the reservation shrinks to that of the new quantity. Anything
// else loses it: the order leaves its level, reserves for the new price and quantity
// (too little available is "insufficient funds", and the order stays unchanged), and
// enters again like a new order with its id (in continuous trading it matches as
// taker). The lines: "order <id> amended", any trades, "order <id> <status>".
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
// show min(display, left). Then the stop check. In the halted phase nothing matches and
// no stop triggers; orders are queued. Halted -> continuous runs the stop check, then
// activates each queued order in id order.
//
// RISK
// mark = the last price, or the reference price before the first trade. equity = USD
// balance + the sum over instruments of base balance * mark - debt. Status: active when
// debt = 0 or 2*equity >= debt; else margin-call when 4*equity >= debt; else
// liquidating. Accounts are recomputed in name order; a change prints "account <name>
// <status>", and an account that becomes liquidating has each of its open orders
// cancelled in id order ("order <id> cancelled").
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
