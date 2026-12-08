#include <algorithm>
#include <cstdint>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace {

struct Date {
    std::int64_t year = 0;
    std::int64_t month = 0;
    std::int64_t day = 0;
};

constexpr std::int64_t last_day = 3652058;
const char* const weekday_names[] = {"Monday", "Tuesday", "Wednesday", "Thursday",
                                     "Friday", "Saturday", "Sunday"};

bool is_leap(std::int64_t year) {
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

std::int64_t month_days(std::int64_t year, std::int64_t month) {
    if (month == 2) {
        return is_leap(year) ? 29 : 28;
    }
    if (month == 4 || month == 6 || month == 9 || month == 11) {
        return 30;
    }
    return 31;
}

std::int64_t days_before_year(std::int64_t year) {
    const std::int64_t past = year - 1;
    return 365 * past + past / 4 - past / 100 + past / 400;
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

std::optional<std::int64_t> date_number(const std::string& text) {
    if (text.size() != 10 || text[4] != '-' || text[7] != '-') {
        return std::nullopt;
    }
    const std::string year_text = text.substr(0, 4);
    const std::string month_text = text.substr(5, 2);
    const std::string day_text = text.substr(8, 2);
    if (!all_digits(year_text) || !all_digits(month_text) || !all_digits(day_text)) {
        return std::nullopt;
    }
    const std::int64_t year = digits_value(year_text);
    const std::int64_t month = digits_value(month_text);
    const std::int64_t day = digits_value(day_text);
    if (year < 1 || month < 1 || month > 12 || day < 1 || day > month_days(year, month)) {
        return std::nullopt;
    }
    std::int64_t total = days_before_year(year);
    for (std::int64_t earlier = 1; earlier < month; ++earlier) {
        total += month_days(year, earlier);
    }
    return total + day - 1;
}

Date from_number(std::int64_t number) {
    std::int64_t year = number / 366 + 1;
    while (days_before_year(year + 1) <= number) {
        ++year;
    }
    std::int64_t rest = number - days_before_year(year);
    std::int64_t month = 1;
    while (rest >= month_days(year, month)) {
        rest -= month_days(year, month);
        ++month;
    }
    return Date{year, month, rest + 1};
}

std::string pad(std::int64_t value, std::size_t width) {
    std::string text = std::to_string(value);
    while (text.size() < width) {
        text = "0" + text;
    }
    return text;
}

std::string format_date(const Date& date) {
    return pad(date.year, 4) + "-" + pad(date.month, 2) + "-" + pad(date.day, 2);
}

std::optional<std::int64_t> parse_amount(const std::string& text) {
    const bool negative = !text.empty() && text[0] == '-';
    const std::string digits = negative ? text.substr(1) : text;
    if (digits.size() > 6 || !all_digits(digits)) {
        return std::nullopt;
    }
    const std::int64_t value = digits_value(digits);
    return negative ? -value : value;
}

int fail(const std::string& message) {
    std::cout << message << "\n";
    return 1;
}

// Returns the shifted date, or nullopt when it is out of range.
std::optional<std::string> shift(const std::string& command, std::int64_t start, std::int64_t amount) {
    if (command == "add-days") {
        const std::int64_t number = start + amount;
        if (number < 0 || number > last_day) {
            return std::nullopt;
        }
        return format_date(from_number(number));
    }
    const Date date = from_number(start);
    const std::int64_t total = date.year * 12 + date.month - 1 + amount;
    if (total < 12 || total > 9999 * 12 + 11) {
        return std::nullopt;
    }
    const std::int64_t year = total / 12;
    const std::int64_t month = total % 12 + 1;
    return format_date(Date{year, month, std::min(date.day, month_days(year, month))});
}

}  // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> args(argv + 1, argv + argc);
    std::size_t arity = 0;
    if (!args.empty()) {
        if (args[0] == "add-days" || args[0] == "add-months" || args[0] == "diff") {
            arity = 2;
        } else if (args[0] == "weekday") {
            arity = 1;
        }
    }
    if (arity == 0 || args.size() != arity + 1) {
        return fail("usage: datecalc <command> <arguments>");
    }
    const std::string& command = args[0];
    const std::optional<std::int64_t> first = date_number(args[1]);
    if (!first) {
        return fail("error: invalid date " + args[1]);
    }
    if (command == "weekday") {
        std::cout << weekday_names[*first % 7] << "\n";
        return 0;
    }
    if (command == "diff") {
        const std::optional<std::int64_t> second = date_number(args[2]);
        if (!second) {
            return fail("error: invalid date " + args[2]);
        }
        std::cout << (*second - *first) << "\n";
        return 0;
    }
    const std::optional<std::int64_t> amount = parse_amount(args[2]);
    if (!amount) {
        return fail("error: invalid number " + args[2]);
    }
    const std::optional<std::string> result = shift(command, *first, *amount);
    if (!result) {
        return fail("error: out of range");
    }
    std::cout << *result << "\n";
    return 0;
}
