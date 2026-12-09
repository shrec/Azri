def to_int64(text):
    digits = text[1:] if text.startswith("-") else text
    if digits == "" or not all("0" <= c <= "9" for c in digits):
        return None
    value = int(text)
    if value < -(2 ** 63) or value > 2 ** 63 - 1:
        return None
    return value


def sum_words(words, start):
    total = 0
    for word in words[start:]:
        value = to_int64(word)
        if value is None:
            return None
        total = total + value
    return total


def sum_lines(text):
    total = 0
    for line in text.split("\n"):
        if line != "":
            value = to_int64(line)
            if value is None:
                return None
            total = total + value
    return total
