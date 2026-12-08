#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct Person {
    std::string name;
    std::int64_t weight = 0;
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

bool all_in_range(const std::string& text, char low, char high) {
    if (text.empty()) {
        return false;
    }
    for (const char ch : text) {
        if (ch < low || ch > high) {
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

std::int64_t amount_mills(const std::string& text) {
    if (text.size() < 5 || text.size() > 11) {
        return -1;
    }
    const std::size_t point = text.size() - 4;
    if (text[point] != '.') {
        return -1;
    }
    const std::string whole = text.substr(0, point);
    const std::string fraction = text.substr(point + 1);
    if (!all_in_range(whole, '0', '9') || !all_in_range(fraction, '0', '9')) {
        return -1;
    }
    return digits_value(whole) * 1000 + digits_value(fraction);
}

std::int64_t weight_value(const std::string& text) {
    if (text.size() > 6 || !all_in_range(text, '0', '9')) {
        return -1;
    }
    return digits_value(text);
}

int line_kind(const std::vector<std::string>& fields) {
    if (fields.size() != 3) {
        return 0;
    }
    if (fields[0] == "pay" && amount_mills(fields[1]) >= 0 && fields[2].size() == 3 &&
        all_in_range(fields[2], 'A', 'Z')) {
        return 1;
    }
    if (fields[0] == "share" && fields[1].size() <= 12 && all_in_range(fields[1], 'a', 'z') &&
        weight_value(fields[2]) >= 0) {
        return 2;
    }
    return 0;
}

std::int64_t round_mills(std::int64_t mills) {
    std::int64_t cents = mills / 10;
    const std::int64_t rest = mills % 10;
    if (rest > 5 || (rest == 5 && cents % 2 == 1)) {
        cents += 1;
    }
    return cents;
}

std::string format_cents(std::int64_t cents) {
    const std::int64_t fraction = cents % 100;
    return std::to_string(cents / 100) + "." + (fraction < 10 ? "0" : "") + std::to_string(fraction);
}

// Returns the error line, or an empty string after filling `output`.
std::string run(const std::string& text, std::vector<std::string>& output) {
    std::vector<std::string> lines = split(text, '\n');
    if (lines.back().empty()) {
        lines.pop_back();
    }
    std::string currency;
    std::int64_t mills = 0;
    std::vector<Person> people;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const std::string prefix = "error: line " + std::to_string(index + 1) + ": ";
        if (lines[index].empty()) {
            continue;
        }
        const std::vector<std::string> fields = split(lines[index], ' ');
        const int kind = line_kind(fields);
        if (kind == 0) {
            return prefix + "malformed";
        }
        if (kind == 1) {
            if (!currency.empty() && fields[2] != currency) {
                return prefix + "mixed currency " + fields[2];
            }
            currency = fields[2];
            mills += amount_mills(fields[1]);
            continue;
        }
        for (const Person& person : people) {
            if (person.name == fields[1]) {
                return prefix + "duplicate name " + fields[1];
            }
        }
        people.push_back(Person{fields[1], weight_value(fields[2])});
    }
    if (currency.empty()) {
        return "error: nothing to pay";
    }
    if (people.empty()) {
        return "error: no participants";
    }
    std::int64_t total_weight = 0;
    for (const Person& person : people) {
        total_weight += person.weight;
    }
    if (total_weight == 0) {
        return "error: zero total weight";
    }
    const std::int64_t cents = round_mills(mills);
    std::vector<std::int64_t> shares;
    std::vector<std::int64_t> remainders;
    std::vector<std::size_t> order;
    std::int64_t leftover = cents;
    for (std::size_t index = 0; index < people.size(); ++index) {
        const std::int64_t exact = cents * people[index].weight;
        shares.push_back(exact / total_weight);
        remainders.push_back(exact % total_weight);
        order.push_back(index);
        leftover -= exact / total_weight;
    }
    std::stable_sort(order.begin(), order.end(), [&remainders](std::size_t left, std::size_t right) {
        return remainders[left] > remainders[right];
    });
    for (std::int64_t given = 0; given < leftover; ++given) {
        shares[order[static_cast<std::size_t>(given)]] += 1;
    }
    for (std::size_t index = 0; index < people.size(); ++index) {
        output.push_back(people[index].name + " " + format_cents(shares[index]) + " " + currency);
    }
    output.push_back("total " + format_cents(cents) + " " + currency);
    return "";
}

}  // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> args(argv + 1, argv + argc);
    if (args.size() != 1) {
        std::cout << "usage: split <file>\n";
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
