# main: `main.py <script>` runs the exchange's command script (rules: commands.py).

import sys

from commands import run_script


def write(lines):
    sys.stdout.buffer.write("".join(line + "\n" for line in lines).encode("latin-1"))
    sys.stdout.buffer.flush()


def main(argv):
    if len(argv) != 2:
        write(["usage: main <script>"])
        return 2
    try:
        with open(argv[1], "rb") as handle:
            data = handle.read()
    except OSError:
        write([f"cannot read {argv[1]}"])
        return 1
    write(run_script(data.decode("latin-1")))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
