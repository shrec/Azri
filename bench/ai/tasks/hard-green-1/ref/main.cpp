#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

struct Lot {
    std::string symbol;
    std::int64_t qty = 0;
    std::int64_t cost = 0;
};

struct Trade {
    bool sell = false;
    std::string symbol;
    std::int64_t qty = 0;
    std::int64_t price = 0;
    std::int64_t fee = 0;
};

bool read_file(const std::string& path, std::string& text) {
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error)) {
        return false;
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return false;
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    text = buffer.str();
    return true;
}

std::vector<std::string> split(const std::string& text, char separator) {
    std::vector<std::string> parts;
    std::size_t start = 0;
    for (std::size_t index = 0; index < text.size(); ++index) {
        if (text[index] == separator) {
            parts.push_back(text.substr(start, index - start));
            start = index + 1;
        }
    }
    parts.push_back(text.substr(start));
    return parts;
}

bool all_digits(const std::string& text) {
    if (text.empty()) {
        return false;
    }
    for (const char ch : text) {
        if (ch < '0' || ch > '9') {
            return false;
        }
    }
    return true;
}

std::int64_t digits_value(const std::string& text) {
    std::int64_t value = 0;
    for (const char ch : text) {
        value = value * 10 + (ch - '0');
    }
    return value;
}

std::int64_t parse_qty(const std::string& text) {
    if (text.size() > 5 || !all_digits(text)) {
        return -1;
    }
    const std::int64_t value = digits_value(text);
    return value >= 1 ? value : -1;
}

std::int64_t parse_amount(const std::string& text) {
    if (text.size() < 4 || text.size() > 9) {
        return -1;
    }
    const std::size_t point = text.size() - 3;
    if (text[point] != '.') {
        return -1;
    }
    const std::string whole = text.substr(0, point);
    const std::string fraction = text.substr(point + 1);
    if (!all_digits(whole) || !all_digits(fraction)) {
        return -1;
    }
    return digits_value(whole) * 100 + digits_value(fraction);
}

bool is_symbol(const std::string& text) {
    if (text.empty() || text.size() > 8) {
        return false;
    }
    for (const char ch : text) {
        if (ch < 'A' || ch > 'Z') {
            return false;
        }
    }
    return true;
}

bool parse_trade(const std::string& line, Trade& trade) {
    const std::vector<std::string> fields = split(line, ' ');
    if (fields.size() != 5 || (fields[0] != "buy" && fields[0] != "sell") || !is_symbol(fields[1])) {
        return false;
    }
    trade.sell = fields[0] == "sell";
    trade.symbol = fields[1];
    trade.qty = parse_qty(fields[2]);
    trade.price = parse_amount(fields[3]);
    trade.fee = parse_amount(fields[4]);
    return trade.qty >= 0 && trade.price >= 0 && trade.fee >= 0;
}

std::int64_t round_half_even(std::int64_t numerator, std::int64_t denominator) {
    std::int64_t quotient = numerator / denominator;
    const std::int64_t twice = (numerator % denominator) * 2;
    if (twice > denominator || (twice == denominator && quotient % 2 == 1)) {
        quotient += 1;
    }
    return quotient;
}

std::string format_amount(std::int64_t cents) {
    const std::string sign = cents < 0 ? "-" : "";
    const std::int64_t magnitude = cents < 0 ? -cents : cents;
    const std::int64_t fraction = magnitude % 100;
    return sign + std::to_string(magnitude / 100) + "." + (fraction < 10 ? "0" : "") +
           std::to_string(fraction);
}

std::int64_t consume(std::vector<Lot>& lots, const std::string& symbol, std::int64_t qty) {
    std::int64_t left = qty;
    std::int64_t basis = 0;
    for (Lot& lot : lots) {
        if (left == 0) {
            break;
        }
        if (lot.symbol != symbol || lot.qty == 0) {
            continue;
        }
        if (lot.qty <= left) {
            basis += lot.cost;
            left -= lot.qty;
            lot.qty = 0;
            lot.cost = 0;
        } else {
            const std::int64_t part = round_half_even(lot.cost * left, lot.qty);
            basis += part;
            lot.qty -= left;
            lot.cost -= part;
            left = 0;
        }
    }
    return basis;
}

std::int64_t held_units(const std::vector<Lot>& lots, const std::string& symbol) {
    std::int64_t total = 0;
    for (const Lot& lot : lots) {
        if (lot.symbol == symbol) {
            total += lot.qty;
        }
    }
    return total;
}

// Returns the error line, or an empty string after filling `output`.
std::string run(const std::string& text, std::vector<std::string>& output) {
    std::vector<std::string> lines = split(text, '\n');
    if (lines.back().empty()) {
        lines.pop_back();
    }
    std::vector<Lot> lots;
    std::int64_t total = 0;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const std::string prefix = "error: line " + std::to_string(index + 1) + ": ";
        if (lines[index].empty()) {
            continue;
        }
        Trade trade;
        if (!parse_trade(lines[index], trade)) {
            return prefix + "malformed";
        }
        if (!trade.sell) {
            lots.push_back(Lot{trade.symbol, trade.qty, trade.qty * trade.price + trade.fee});
            continue;
        }
        if (held_units(lots, trade.symbol) < trade.qty) {
            return prefix + "oversell " + trade.symbol;
        }
        const std::int64_t basis = consume(lots, trade.symbol, trade.qty);
        const std::int64_t proceeds = trade.qty * trade.price - trade.fee;
        total += proceeds - basis;
        output.push_back("sell " + trade.symbol + " " + std::to_string(trade.qty) + " proceeds " +
                         format_amount(proceeds) + " basis " + format_amount(basis) + " gain " +
                         format_amount(proceeds - basis));
    }
    std::map<std::string, std::pair<std::int64_t, std::int64_t>> holds;
    for (const Lot& lot : lots) {
        holds[lot.symbol].first += lot.qty;
        holds[lot.symbol].second += lot.cost;
    }
    for (const auto& [symbol, hold] : holds) {
        if (hold.first > 0) {
            output.push_back("hold " + symbol + " " + std::to_string(hold.first) + " cost " +
                             format_amount(hold.second));
        }
    }
    output.push_back("total gain " + format_amount(total));
    return "";
}

}  // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> args(argv + 1, argv + argc);
    if (args.size() != 1) {
        std::cout << "usage: fifo <file>\n";
        return 1;
    }
    std::string text;
    if (!read_file(args[0], text)) {
        std::cout << "error: cannot read file\n";
        return 1;
    }
    std::vector<std::string> output;
    const std::string error = run(text, output);
    if (!error.empty()) {
        std::cout << error << "\n";
        return 1;
    }
    for (const std::string& line : output) {
        std::cout << line << "\n";
    }
    return 0;
}
