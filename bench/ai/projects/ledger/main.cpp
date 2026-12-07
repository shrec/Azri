#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

// One statement line: a date, an account, an amount in cents and a category.
struct Transaction {
    std::string date;
    std::string account;
    std::int64_t cents = 0;
    std::string category;
};

// One budget line: a category and its spending limit in cents.
struct Budget {
    std::string category;
    std::int64_t limit = 0;
};

// A parse error: the 1-based line number and the reason.
struct Problem {
    std::int64_t line = 0;
    std::string reason;
};

// Tells whether byte is an ASCII digit.
bool is_digit(char byte) {
    return byte >= '0' && byte <= '9';
}

// Appends spaces to text until it is at least width characters long.
std::string pad_right(const std::string& text, std::size_t width) {
    std::string padded = text;
    while (padded.size() < width) {
        padded = padded + " ";
    }
    return padded;
}

// Formats an amount in cents with two decimals.
std::string format_cents(std::int64_t cents) {
    const std::int64_t whole = cents / 100;
    std::int64_t fraction = cents % 100;
    if (fraction < 0) {
        fraction = 0 - fraction;
    }
    std::string text = std::to_string(whole) + ".";
    if (fraction < 10) {
        text = text + "0";
    }
    return text + std::to_string(fraction);
}

// Reads an amount such as -12.50 or 7 as cents; nullopt when malformed.
std::optional<std::int64_t> parse_cents(const std::string& text) {
    const std::size_t length = text.size();
    std::size_t index = 0;
    bool negative = false;
    if (length > 0 && text[0] == '-') {
        negative = true;
        index = 1;
    }
    const std::size_t whole_start = index;
    std::int64_t whole = 0;
    while (index < length && is_digit(text[index])) {
        if (index - whole_start < 9) {
            whole = whole * 10 + (text[index] - '0');
        }
        index = index + 1;
    }
    const std::size_t whole_digits = index - whole_start;
    if (whole_digits == 0 || whole_digits > 9) {
        return std::nullopt;
    }
    std::int64_t fraction = 0;
    if (index < length) {
        if (text[index] != '.') {
            return std::nullopt;
        }
        index = index + 1;
        const std::size_t fraction_start = index;
        while (index < length && is_digit(text[index])) {
            if (index - fraction_start < 2) {
                fraction = fraction * 10 + (text[index] - '0');
            }
            index = index + 1;
        }
        const std::size_t fraction_digits = index - fraction_start;
        if (fraction_digits == 0 || fraction_digits > 2) {
            return std::nullopt;
        }
    }
    if (index != length) {
        return std::nullopt;
    }
    const std::int64_t cents = whole * 100 + fraction;
    if (negative) {
        return 0 - cents;
    }
    return cents;
}

// Tells whether every byte of text in [start, end) is a digit.
bool all_digits(const std::string& text, std::size_t start, std::size_t end) {
    bool valid = true;
    std::size_t index = start;
    while (index < end) {
        if (!is_digit(text[index])) {
            valid = false;
        }
        index = index + 1;
    }
    return valid;
}

// The decimal value of the digits of text in [start, end).
std::int64_t digits_value(const std::string& text, std::size_t start, std::size_t end) {
    std::int64_t value = 0;
    std::size_t index = start;
    while (index < end) {
        value = value * 10 + (text[index] - '0');
        index = index + 1;
    }
    return value;
}

// Tells whether text is a date YYYY-MM-DD with month 01-12 and day 01-31.
bool is_valid_date(const std::string& text) {
    if (text.size() != 10) {
        return false;
    }
    if (text[4] != '-' || text[7] != '-') {
        return false;
    }
    if (!all_digits(text, 0, 4) || !all_digits(text, 5, 7) || !all_digits(text, 8, 10)) {
        return false;
    }
    const std::int64_t month = digits_value(text, 5, 7);
    const std::int64_t day = digits_value(text, 8, 10);
    return month >= 1 && month <= 12 && day >= 1 && day <= 31;
}

// Tells whether text is a month YYYY-MM with month 01-12.
bool is_valid_month(const std::string& text) {
    if (text.size() != 7) {
        return false;
    }
    if (text[4] != '-') {
        return false;
    }
    if (!all_digits(text, 0, 4) || !all_digits(text, 5, 7)) {
        return false;
    }
    const std::int64_t month = digits_value(text, 5, 7);
    return month >= 1 && month <= 12;
}

// Reads a positive count of at most 6 digits; nullopt when malformed.
std::optional<std::int64_t> parse_count(const std::string& text) {
    const std::size_t length = text.size();
    if (length == 0 || length > 6) {
        return std::nullopt;
    }
    if (!all_digits(text, 0, length)) {
        return std::nullopt;
    }
    const std::int64_t count = digits_value(text, 0, length);
    if (count == 0) {
        return std::nullopt;
    }
    return count;
}

// Tells whether part occurs in text at position start.
bool matches_at(const std::string& text, const std::string& part, std::size_t start) {
    bool same = true;
    std::size_t index = 0;
    while (index < part.size() && same) {
        if (text[start + index] != part[index]) {
            same = false;
        }
        index = index + 1;
    }
    return same;
}

// Tells whether part occurs anywhere in text.
bool contains(const std::string& text, const std::string& part) {
    bool found = false;
    std::size_t start = 0;
    while (start + part.size() <= text.size() && !found) {
        if (matches_at(text, part, start)) {
            found = true;
        }
        start = start + 1;
    }
    return found;
}

// Splits a line at spaces, skipping empty fields.
std::vector<std::string> split_fields(const std::string& line) {
    std::vector<std::string> fields;
    const std::size_t length = line.size();
    std::size_t start = 0;
    std::size_t index = 0;
    while (index < length) {
        if (line[index] == ' ') {
            if (index > start) {
                fields.push_back(line.substr(start, index - start));
            }
            start = index + 1;
        }
        index = index + 1;
    }
    if (length > start) {
        fields.push_back(line.substr(start, length - start));
    }
    return fields;
}

// Splits a text into its lines.
std::vector<std::string> split_lines(const std::string& text) {
    std::vector<std::string> lines;
    const std::size_t length = text.size();
    std::size_t start = 0;
    std::size_t index = 0;
    while (index < length) {
        if (text[index] == '\n') {
            lines.push_back(text.substr(start, index - start));
            start = index + 1;
        }
        index = index + 1;
    }
    return lines;
}

// Adds the transaction of one statement line; returns the problem, if any.
std::optional<Problem> parse_line(const std::string& line, std::int64_t number,
                                  std::vector<Transaction>& transactions) {
    if (line.size() > 0 && line[0] == '#') {
        return std::nullopt;
    }
    const std::vector<std::string> fields = split_fields(line);
    if (fields.size() == 0) {
        return std::nullopt;
    }
    if (fields.size() != 4) {
        return Problem{number, "expected 4 fields"};
    }
    if (!is_valid_date(fields[0])) {
        return Problem{number, "bad date"};
    }
    const std::optional<std::int64_t> amount = parse_cents(fields[2]);
    if (!amount) {
        return Problem{number, "bad amount"};
    }
    transactions.push_back(Transaction{fields[0], fields[1], *amount, fields[3]});
    return std::nullopt;
}

// Parses a statement into transactions; returns the first problem, if any.
std::optional<Problem> parse_statement(const std::string& text,
                                       std::vector<Transaction>& transactions) {
    const std::vector<std::string> lines = split_lines(text);
    std::size_t index = 0;
    while (index < lines.size()) {
        const std::optional<Problem> problem =
            parse_line(lines[index], static_cast<std::int64_t>(index) + 1, transactions);
        if (problem) {
            return problem;
        }
        index = index + 1;
    }
    return std::nullopt;
}

// Adds the budget of one budget line; returns the problem, if any.
std::optional<Problem> parse_budget_line(const std::string& line, std::int64_t number,
                                         std::vector<Budget>& budgets) {
    if (line.size() > 0 && line[0] == '#') {
        return std::nullopt;
    }
    const std::vector<std::string> fields = split_fields(line);
    if (fields.size() == 0) {
        return std::nullopt;
    }
    if (fields.size() != 2) {
        return Problem{number, "expected 2 fields"};
    }
    const std::optional<std::int64_t> amount = parse_cents(fields[1]);
    if (!amount) {
        return Problem{number, "bad amount"};
    }
    budgets.push_back(Budget{fields[0], *amount});
    return std::nullopt;
}

// Parses a budget file into budgets; returns the first problem, if any.
std::optional<Problem> parse_budget(const std::string& text, std::vector<Budget>& budgets) {
    const std::vector<std::string> lines = split_lines(text);
    std::size_t index = 0;
    while (index < lines.size()) {
        const std::optional<Problem> problem =
            parse_budget_line(lines[index], static_cast<std::int64_t>(index) + 1, budgets);
        if (problem) {
            return problem;
        }
        index = index + 1;
    }
    return std::nullopt;
}

// The error line printed for a parse problem.
std::string describe_problem(const Problem& problem) {
    return "error line " + std::to_string(problem.line) + ": " + problem.reason;
}

// One transaction as date, account, category and amount.
std::string describe_transaction(const Transaction& transaction) {
    return transaction.date + " " + transaction.account + " " + transaction.category + " " +
           format_cents(transaction.cents);
}

// Inserts name into the sorted names unless it is already there.
void insert_sorted(std::vector<std::string>& names, const std::string& name) {
    std::size_t index = 0;
    while (index < names.size() && names[index] < name) {
        index = index + 1;
    }
    if (index < names.size() && names[index] == name) {
        return;
    }
    names.push_back(name);
    std::size_t position = names.size() - 1;
    while (position > index) {
        names[position] = names[position - 1];
        position = position - 1;
    }
    names[index] = name;
}

// The sorted distinct account names.
std::vector<std::string> collect_accounts(const std::vector<Transaction>& transactions) {
    std::vector<std::string> names;
    for (const Transaction& transaction : transactions) {
        insert_sorted(names, transaction.account);
    }
    return names;
}

// The sorted distinct category names, transfers left out.
std::vector<std::string> collect_categories(const std::vector<Transaction>& transactions) {
    std::vector<std::string> names;
    for (const Transaction& transaction : transactions) {
        if (transaction.category != "transfer") {
            insert_sorted(names, transaction.category);
        }
    }
    return names;
}

// The sum of the amounts of one account.
std::int64_t sum_account(const std::vector<Transaction>& transactions, const std::string& account) {
    std::int64_t total = 0;
    for (const Transaction& transaction : transactions) {
        if (transaction.account == account) {
            total = total + transaction.cents;
        }
    }
    return total;
}

// The sum of the amounts of one category.
std::int64_t sum_category(const std::vector<Transaction>& transactions,
                          const std::string& category) {
    std::int64_t total = 0;
    for (const Transaction& transaction : transactions) {
        if (transaction.category == category) {
            total = total + transaction.cents;
        }
    }
    return total;
}

// Command check: reports how many transactions the statement holds.
int run_check(const std::vector<Transaction>& transactions) {
    std::cout << "ok " << transactions.size() << " transactions\n";
    return 0;
}

// Command balance: the balance of every account, then the total.
int run_balance(const std::vector<Transaction>& transactions) {
    const std::vector<std::string> names = collect_accounts(transactions);
    std::int64_t total = 0;
    for (const std::string& name : names) {
        const std::int64_t amount = sum_account(transactions, name);
        total = total + amount;
        std::cout << pad_right(name, 12) << " " << format_cents(amount) << "\n";
    }
    std::cout << pad_right("total", 12) << " " << format_cents(total) << "\n";
    return 0;
}

// Command categories: the sum of every category.
int run_categories(const std::vector<Transaction>& transactions) {
    const std::vector<std::string> names = collect_categories(transactions);
    if (names.size() == 0) {
        std::cout << "no categories\n";
        return 0;
    }
    for (const std::string& name : names) {
        const std::int64_t amount = sum_category(transactions, name);
        std::cout << pad_right(name, 12) << " " << format_cents(amount) << "\n";
    }
    return 0;
}

// Command month: income, expenses and net of one month.
int run_month(const std::vector<Transaction>& transactions, const std::string& month) {
    if (!is_valid_month(month)) {
        std::cout << "error: bad month " << month << "\n";
        return 1;
    }
    std::int64_t income = 0;
    std::int64_t expenses = 0;
    for (const Transaction& transaction : transactions) {
        const std::string prefix = transaction.date.substr(0, 7);
        if (prefix == month && transaction.category != "transfer") {
            if (transaction.cents > 0) {
                income = income + transaction.cents;
            } else {
                expenses = expenses + transaction.cents;
            }
        }
    }
    std::cout << pad_right("income", 12) << " " << format_cents(income) << "\n";
    std::cout << pad_right("expenses", 12) << " " << format_cents(expenses) << "\n";
    std::cout << pad_right("net", 12) << " " << format_cents(income + expenses) << "\n";
    return 0;
}

// Command register: the transactions of one account with a running balance.
int run_register(const std::vector<Transaction>& transactions, const std::string& account) {
    std::int64_t running = 0;
    bool found = false;
    for (const Transaction& transaction : transactions) {
        if (transaction.account == account) {
            running = running + transaction.cents;
            found = true;
            std::cout << transaction.date << " " << transaction.category << " "
                      << format_cents(transaction.cents) << " " << format_cents(running) << "\n";
        }
    }
    if (!found) {
        std::cout << "unknown account " << account << "\n";
        return 1;
    }
    return 0;
}

// The index of the largest expense not yet taken, or -1.
std::int64_t find_largest_expense(const std::vector<Transaction>& transactions,
                                  const std::vector<bool>& taken) {
    std::int64_t best = -1;
    std::size_t index = 0;
    while (index < transactions.size()) {
        const std::int64_t cents = transactions[index].cents;
        const bool usable =
            !taken[index] && cents < 0 && transactions[index].category != "transfer";
        if (usable) {
            if (best < 0 || cents < transactions[static_cast<std::size_t>(best)].cents) {
                best = static_cast<std::int64_t>(index);
            }
        }
        index = index + 1;
    }
    return best;
}

// Command top: the largest expenses, largest first.
int run_top(const std::vector<Transaction>& transactions, const std::string& count_text) {
    const std::optional<std::int64_t> parsed = parse_count(count_text);
    if (!parsed) {
        std::cout << "error: bad count " << count_text << "\n";
        return 1;
    }
    const std::int64_t count = *parsed;
    std::vector<bool> taken;
    std::size_t index = 0;
    while (index < transactions.size()) {
        taken.push_back(false);
        index = index + 1;
    }
    std::int64_t printed = 0;
    bool finished = false;
    while (printed < count && !finished) {
        const std::int64_t best = find_largest_expense(transactions, taken);
        if (best < 0) {
            finished = true;
        } else {
            taken[static_cast<std::size_t>(best)] = true;
            std::cout << describe_transaction(transactions[static_cast<std::size_t>(best)]) << "\n";
            printed = printed + 1;
        }
    }
    if (printed == 0) {
        std::cout << "no expenses\n";
    }
    return 0;
}

// Command search: the transactions whose account or category contains part.
int run_search(const std::vector<Transaction>& transactions, const std::string& part) {
    std::int64_t found = 0;
    for (const Transaction& transaction : transactions) {
        if (contains(transaction.account, part) || contains(transaction.category, part)) {
            std::cout << describe_transaction(transaction) << "\n";
            found = found + 1;
        }
    }
    if (found == 0) {
        std::cout << "no matches\n";
    }
    return 0;
}

// Command summary: count, first and last date, income and expenses.
int run_summary(const std::vector<Transaction>& transactions) {
    if (transactions.size() == 0) {
        std::cout << "no transactions\n";
        return 0;
    }
    std::string first = transactions[0].date;
    std::string last = transactions[0].date;
    std::int64_t income = 0;
    std::int64_t expenses = 0;
    for (const Transaction& transaction : transactions) {
        if (transaction.date < first) {
            first = transaction.date;
        }
        if (transaction.date > last) {
            last = transaction.date;
        }
        if (transaction.category != "transfer") {
            if (transaction.cents > 0) {
                income = income + transaction.cents;
            } else {
                expenses = expenses + transaction.cents;
            }
        }
    }
    std::cout << "transactions " << transactions.size() << "\n";
    std::cout << "first " << first << "\n";
    std::cout << "last " << last << "\n";
    std::cout << "income " << format_cents(income) << "\n";
    std::cout << "expenses " << format_cents(expenses) << "\n";
    return 0;
}

// Prints the spending of every budget category against its limit.
int print_budgets(const std::vector<Transaction>& transactions,
                  const std::vector<Budget>& budgets) {
    for (const Budget& budget : budgets) {
        const std::int64_t spent = 0 - sum_category(transactions, budget.category);
        std::string line = budget.category + " spent " + format_cents(spent) + " of " +
                           format_cents(budget.limit);
        if (spent > budget.limit) {
            line = line + " over";
        }
        std::cout << line << "\n";
    }
    return 0;
}

// Command budget: reads the budget file at path and prints the budgets.
int run_budget(const std::vector<Transaction>& transactions, const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        std::cout << "cannot read " << path << "\n";
        return 1;
    }
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    std::vector<Budget> budgets;
    const std::optional<Problem> problem = parse_budget(text, budgets);
    if (problem) {
        std::cout << describe_problem(*problem) << "\n";
        return 1;
    }
    return print_budgets(transactions, budgets);
}

// The argument count of a command, the command included; 0 if unknown.
std::size_t command_arity(const std::string& command) {
    const std::string name = command;
    if (name == "check" || name == "balance" || name == "categories" || name == "summary") {
        return 2;
    }
    if (name == "month" || name == "register" || name == "top" || name == "search" || name == "budget") {
        return 3;
    }
    return 0;
}

// Runs the command words[0] on the parsed transactions.
int dispatch(const std::vector<std::string>& words, const std::vector<Transaction>& transactions) {
    const std::string command = words[0];
    if (command == "check") {
        return run_check(transactions);
    }
    if (command == "balance") {
        return run_balance(transactions);
    }
    if (command == "categories") {
        return run_categories(transactions);
    }
    if (command == "summary") {
        return run_summary(transactions);
    }
    if (command == "month") {
        return run_month(transactions, words[2]);
    }
    if (command == "register") {
        return run_register(transactions, words[2]);
    }
    if (command == "top") {
        return run_top(transactions, words[2]);
    }
    if (command == "search") {
        return run_search(transactions, words[2]);
    }
    return run_budget(transactions, words[2]);
}

// Reads and parses the statement words[1], then runs the command.
int run_file(const std::vector<std::string>& words) {
    const std::string path = words[1];
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        std::cout << "cannot read " << path << "\n";
        return 1;
    }
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    std::vector<Transaction> transactions;
    const std::optional<Problem> problem = parse_statement(text, transactions);
    if (problem) {
        std::cout << describe_problem(*problem) << "\n";
        return 1;
    }
    return dispatch(words, transactions);
}

// Checks the command and its argument count, then runs it.
int main(int argc, char** argv) {
    const std::vector<std::string> words(argv + 1, argv + argc);
    if (words.size() == 0) {
        std::cout << "usage: ledger <command> <file> [argument]\n";
        return 1;
    }
    const std::size_t arity = command_arity(words[0]);
    if (arity == 0) {
        std::cout << "unknown command " << words[0] << "\n";
        return 1;
    }
    if (words.size() != arity) {
        std::cout << "usage: ledger <command> <file> [argument]\n";
        return 1;
    }
    return run_file(words);
}
