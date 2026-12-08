#include <cstdint>
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

namespace {

// The value of text[start, end) as decimal digits, or -1 when it is empty or has a non-digit.
std::int64_t digits_value(const std::string& text, std::size_t start, std::size_t end) {
    if (start >= end) {
        return -1;
    }
    std::int64_t value = 0;
    for (std::size_t index = start; index < end; ++index) {
        if (text[index] < '0' || text[index] > '9') {
            return -1;
        }
        value = value * 10 + (text[index] - '0');
    }
    return value;
}

std::int64_t parse_principal(const std::string& text) {
    const std::size_t length = text.size();
    std::size_t point = length;
    if (length >= 3 && text[length - 3] == '.') {
        point = length - 3;
    }
    if (point < 1 || point > 7) {
        return 0;
    }
    const std::int64_t whole = digits_value(text, 0, point);
    if (whole < 0) {
        return 0;
    }
    if (point == length) {
        return whole * 100;
    }
    const std::int64_t fraction = digits_value(text, point + 1, length);
    return fraction < 0 ? 0 : whole * 100 + fraction;
}

std::int64_t parse_rate(const std::string& text) {
    const std::size_t found = text.rfind('.');
    const std::size_t point = found == std::string::npos ? text.size() : found;
    if (point < 1 || point > 3) {
        return -1;
    }
    const std::int64_t whole = digits_value(text, 0, point);
    if (whole < 0) {
        return -1;
    }
    std::int64_t value = whole * 100;
    if (point < text.size()) {
        const std::size_t places = text.size() - point - 1;
        if (places > 2) {
            return -1;
        }
        const std::int64_t fraction = digits_value(text, point + 1, text.size());
        if (fraction < 0) {
            return -1;
        }
        value += places == 1 ? fraction * 10 : fraction;
    }
    return value > 10000 ? -1 : value;
}

std::int64_t parse_months(const std::string& text) {
    if (text.size() > 3) {
        return 0;
    }
    const std::int64_t value = digits_value(text, 0, text.size());
    return value < 1 || value > 600 ? 0 : value;
}

std::int64_t month_interest(std::int64_t balance, std::int64_t rate) {
    const std::int64_t product = balance * rate;
    const std::int64_t quotient = product / 120000;
    const std::int64_t remainder = product % 120000;
    if (remainder * 2 > 120000 || (remainder * 2 == 120000 && quotient % 2 == 1)) {
        return quotient + 1;
    }
    return quotient;
}

bool ends_within(std::int64_t principal, std::int64_t rate, std::int64_t payment,
                 std::int64_t months) {
    std::int64_t balance = principal;
    for (std::int64_t month = 1; month <= months; ++month) {
        const std::int64_t owed = balance + month_interest(balance, rate);
        if (owed <= payment) {
            return true;
        }
        const std::int64_t following = owed - payment;
        if (following >= balance) {
            return false;
        }
        balance = following;
    }
    return false;
}

std::int64_t find_payment(std::int64_t principal, std::int64_t rate, std::int64_t months) {
    std::int64_t low = 1;
    std::int64_t high = principal + month_interest(principal, rate);
    while (low < high) {
        const std::int64_t middle = (low + high) / 2;
        if (ends_within(principal, rate, middle, months)) {
            high = middle;
        } else {
            low = middle + 1;
        }
    }
    return low;
}

std::string money(std::int64_t cents) {
    const std::int64_t fraction = cents % 100;
    return std::to_string(cents / 100) + (fraction < 10 ? ".0" : ".") + std::to_string(fraction);
}

}  // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> args(argv + 1, argv + argc);
    if (args.size() != 3) {
        std::cout << "usage: loan <principal> <rate> <months>\n";
        return 1;
    }
    const std::int64_t principal = parse_principal(args[0]);
    if (principal < 1) {
        std::cout << "error: bad principal\n";
        return 1;
    }
    const std::int64_t rate = parse_rate(args[1]);
    if (rate < 0) {
        std::cout << "error: bad rate\n";
        return 1;
    }
    const std::int64_t months = parse_months(args[2]);
    if (months < 1) {
        std::cout << "error: bad months\n";
        return 1;
    }
    const std::int64_t payment = find_payment(principal, rate, months);
    std::cout << "payment " << money(payment) << "\n";
    std::int64_t balance = principal;
    std::int64_t paid = 0;
    std::int64_t charged = 0;
    for (std::int64_t month = 1; balance > 0; ++month) {
        const std::int64_t fee = month_interest(balance, rate);
        const std::int64_t amount = balance + fee <= payment ? balance + fee : payment;
        balance = balance + fee - amount;
        paid += amount;
        charged += fee;
        std::cout << month << " " << money(amount) << " " << money(fee) << " " << money(amount - fee)
                  << " " << money(balance) << "\n";
    }
    std::cout << "total " << money(paid) << " " << money(charged) << "\n";
    return 0;
}
