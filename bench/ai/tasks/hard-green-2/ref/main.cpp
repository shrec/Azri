#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr std::int64_t min_value = std::numeric_limits<std::int64_t>::min();
constexpr std::int64_t max_value = std::numeric_limits<std::int64_t>::max();

struct Failure {
    std::string message;
};

[[noreturn]] void fail(const std::string& prefix, std::size_t column) {
    throw Failure{prefix + std::to_string(column)};
}

bool is_digit(char ch) {
    return ch >= '0' && ch <= '9';
}

bool multiply_overflows(std::int64_t left, std::int64_t right) {
    if (left == 0 || right == 0) {
        return false;
    }
    if (left > 0) {
        return right > 0 ? left > max_value / right : right < min_value / left;
    }
    return right > 0 ? left < min_value / right : left < max_value / right;
}

class Parser {
public:
    Parser(std::string text, bool evaluate) : text_(std::move(text)), evaluate_(evaluate) {}

    std::int64_t parse_all() {
        const std::int64_t value = parse_expression();
        if (peek() != '\0') {
            fail("unexpected token at column ", pos_ + 1);
        }
        return value;
    }

private:
    char peek() {
        while (pos_ < text_.size() && text_[pos_] == ' ') {
            ++pos_;
        }
        return pos_ < text_.size() ? text_[pos_] : '\0';
    }

    std::int64_t apply(char op, std::int64_t left, std::int64_t right, std::size_t column) {
        if (!evaluate_) {
            return 0;
        }
        if ((op == '/' || op == '%') && right == 0) {
            fail("division by zero at column ", column);
        }
        bool overflow = false;
        std::int64_t value = 0;
        if (op == '+') {
            overflow = (right > 0 && left > max_value - right) || (right < 0 && left < min_value - right);
            value = overflow ? 0 : left + right;
        } else if (op == '-') {
            overflow = (right < 0 && left > max_value + right) || (right > 0 && left < min_value + right);
            value = overflow ? 0 : left - right;
        } else if (op == '*') {
            overflow = multiply_overflows(left, right);
            value = overflow ? 0 : left * right;
        } else if (op == '/') {
            overflow = left == min_value && right == -1;
            value = overflow ? 0 : left / right;
        } else if (op == '%') {
            value = right == -1 ? 0 : left % right;
        } else {
            overflow = right == min_value;
            value = overflow ? 0 : -right;
        }
        if (overflow) {
            fail("overflow at column ", column);
        }
        return value;
    }

    std::int64_t parse_number() {
        const std::size_t start = pos_;
        std::int64_t value = 0;
        bool too_large = false;
        while (pos_ < text_.size() && is_digit(text_[pos_])) {
            const std::int64_t digit = text_[pos_] - '0';
            if (too_large || value > (max_value - digit) / 10) {
                too_large = true;
            } else {
                value = value * 10 + digit;
            }
            ++pos_;
        }
        if (too_large) {
            fail("overflow at column ", start + 1);
        }
        return value;
    }

    std::int64_t parse_unary() {
        const char token = peek();
        const std::size_t column = pos_ + 1;
        if (token == '-') {
            ++pos_;
            const std::int64_t operand = parse_unary();
            return apply('n', 0, operand, column);
        }
        if (token == '(') {
            ++pos_;
            const std::int64_t inner = parse_expression();
            if (peek() != ')') {
                fail("unexpected token at column ", pos_ + 1);
            }
            ++pos_;
            return inner;
        }
        if (is_digit(token)) {
            return parse_number();
        }
        fail("unexpected token at column ", column);
    }

    std::int64_t parse_term() {
        std::int64_t total = parse_unary();
        char op = peek();
        while (op == '*' || op == '/' || op == '%') {
            const std::size_t column = pos_ + 1;
            ++pos_;
            const std::int64_t right = parse_unary();
            total = apply(op, total, right, column);
            op = peek();
        }
        return total;
    }

    std::int64_t parse_expression() {
        std::int64_t total = parse_term();
        char op = peek();
        while (op == '+' || op == '-') {
            const std::size_t column = pos_ + 1;
            ++pos_;
            const std::int64_t right = parse_term();
            total = apply(op, total, right, column);
            op = peek();
        }
        return total;
    }

    std::string text_;
    bool evaluate_ = false;
    std::size_t pos_ = 0;
};

}  // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> args(argv + 1, argv + argc);
    if (args.size() != 1) {
        std::cout << "usage: calc <expression>\n";
        return 1;
    }
    try {
        Parser checker(args[0], false);
        checker.parse_all();
        Parser evaluator(args[0], true);
        const std::int64_t value = evaluator.parse_all();
        std::cout << value << "\n";
    } catch (const Failure& failure) {
        std::cout << "error: " << failure.message << "\n";
        return 1;
    }
    return 0;
}
