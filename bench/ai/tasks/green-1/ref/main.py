import sys


def parse_count(text):
    if len(text) < 1 or len(text) > 9:
        return None
    for ch in text:
        if ch < "0" or ch > "9":
            return None
    return int(text)


def split_words(text):
    words = []
    current = ""
    for ch in text:
        if "a" <= ch <= "z" or "A" <= ch <= "Z":
            current += ch.lower()
        elif current:
            words.append(current)
            current = ""
    if current:
        words.append(current)
    return words


def main():
    args = sys.argv[1:]
    if len(args) != 2:
        print("usage: wordfreq <file> <n>")
        return 1
    limit = parse_count(args[1])
    if limit is None:
        print("invalid count")
        return 1
    try:
        with open(args[0], "rb") as handle:
            text = handle.read().decode("utf-8")
    except (OSError, UnicodeDecodeError):
        print("cannot read file")
        return 1
    counts = {}
    for word in split_words(text):
        counts[word] = counts.get(word, 0) + 1
    ranked = sorted(counts.items(), key=lambda item: (-item[1], item[0]))
    for word, count in ranked[:limit]:
        print(word + " " + str(count))
    return 0


if __name__ == "__main__":
    sys.exit(main())
