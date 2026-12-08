import sys

MIN_VALUE = -9223372036854775808
MAX_VALUE = 9223372036854775807


class Failure(Exception):
    pass


class Parser:
    def __init__(self, text, evaluate):
        self.text = text
        self.pos = 0
        self.evaluate = evaluate

    def peek(self):
        while self.pos < len(self.text) and self.text[self.pos] == " ":
            self.pos += 1
        if self.pos < len(self.text):
            return self.text[self.pos]
        return ""

    def fail(self, prefix, column):
        raise Failure(prefix + str(column))

    def apply(self, op, left, right, column):
        if not self.evaluate:
            return 0
        if op in ("/", "%") and right == 0:
            self.fail("division by zero at column ", column)
        if op == "+":
            value = left + right
        elif op == "-":
            value = left - right
        elif op == "*":
            value = left * right
        elif op == "neg":
            value = -right
        else:
            quotient = abs(left) // abs(right)
            if (left < 0) != (right < 0):
                quotient = -quotient
            value = quotient if op == "/" else left - quotient * right
        if value < MIN_VALUE or value > MAX_VALUE:
            self.fail("overflow at column ", column)
        return value

    def parse_number(self):
        start = self.pos
        while self.pos < len(self.text) and "0" <= self.text[self.pos] <= "9":
            self.pos += 1
        value = int(self.text[start:self.pos])
        if value > MAX_VALUE:
            self.fail("overflow at column ", start + 1)
        return value

    def parse_unary(self):
        token = self.peek()
        column = self.pos + 1
        if token == "-":
            self.pos += 1
            operand = self.parse_unary()
            return self.apply("neg", 0, operand, column)
        if token == "(":
            self.pos += 1
            inner = self.parse_expression()
            if self.peek() != ")":
                self.fail("unexpected token at column ", self.pos + 1)
            self.pos += 1
            return inner
        if token != "" and "0" <= token <= "9":
            return self.parse_number()
        self.fail("unexpected token at column ", column)

    def parse_term(self):
        total = self.parse_unary()
        while self.peek() in ("*", "/", "%"):
            column = self.pos + 1
            op = self.text[self.pos]
            self.pos += 1
            right = self.parse_unary()
            total = self.apply(op, total, right, column)
        return total

    def parse_expression(self):
        total = self.parse_term()
        while self.peek() in ("+", "-"):
            column = self.pos + 1
            op = self.text[self.pos]
            self.pos += 1
            right = self.parse_term()
            total = self.apply(op, total, right, column)
        return total


def evaluate_text(text, evaluate):
    parser = Parser(text, evaluate)
    value = parser.parse_expression()
    if parser.peek() != "":
        parser.fail("unexpected token at column ", parser.pos + 1)
    return value


def main():
    args = sys.argv[1:]
    if len(args) != 1:
        print("usage: calc <expression>")
        return 1
    try:
        evaluate_text(args[0], False)
        value = evaluate_text(args[0], True)
    except Failure as failure:
        print("error: " + str(failure))
        return 1
    print(value)
    return 0


if __name__ == "__main__":
    sys.exit(main())
