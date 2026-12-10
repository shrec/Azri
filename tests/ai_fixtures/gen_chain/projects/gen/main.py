import sys


def run(lines):
    total = 0
    for line in lines:
        words = line.split()
        if not words:
            continue
        command = words[0]
        if command == "add":
            total += int(words[1])
            print("ok")
        elif command == "show":
            print("total " + str(total))
        elif command == "echo":
            print(words[1].upper())
        elif command == "audit":
            print("audit pass")
        else:
            print("unknown " + command)
    return 0


def main():
    if len(sys.argv) != 2:
        print("usage: main <script>")
        return 2
    try:
        with open(sys.argv[1], "r") as handle:
            text = handle.read()
    except OSError:
        print("cannot read " + sys.argv[1])
        return 1
    return run(text.split("\n"))


sys.exit(main())
