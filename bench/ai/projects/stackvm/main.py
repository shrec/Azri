import sys


class Instr:
    def __init__(self, name, arg, target, line):
        self.name = name
        self.arg = arg
        self.target = target
        self.line = line


class Label:
    def __init__(self, name, address):
        self.name = name
        self.address = address


class Program:
    def __init__(self, instrs, labels):
        self.instrs = instrs
        self.labels = labels


class Machine:
    def __init__(self, stack, calls, memory, pc, steps, halted):
        self.stack = stack
        self.calls = calls
        self.memory = memory
        self.pc = pc
        self.steps = steps
        self.halted = halted


class VmError(Exception):
    def __init__(self, message):
        super().__init__(message)
        self.message = message


def is_space(byte):
    return byte == 32


def is_letter(byte):
    upper = byte >= 65 and byte <= 90
    lower = byte >= 97 and byte <= 122
    return upper or lower or byte == 95


def is_name(text):
    if len(text) == 0:
        return False
    if not is_letter(ord(text[0])):
        return False
    valid = True
    index = 1
    while index < len(text):
        if not is_letter(ord(text[index])):
            valid = False
        index = index + 1
    return valid


def strip_comment(line):
    index = 0
    while index < len(line) and is_space(ord(line[index])):
        index = index + 1
    if index < len(line) and ord(line[index]) == 35:
        return ""
    return line


def split_words(text):
    words = []
    start = 0
    index = 0
    while index < len(text):
        if is_space(ord(text[index])):
            if index > start:
                words.append(text[start:index])
            start = index + 1
        index = index + 1
    if index > start:
        words.append(text[start:index])
    return words


def split_lines(text):
    lines = []
    start = 0
    index = 0
    while index < len(text):
        if ord(text[index]) == 10:
            lines.append(text[start:index])
            start = index + 1
        index = index + 1
    lines.append(text[start:index])
    return lines


def operand_kind(name):
    if name == "push" or name == "load" or name == "store":
        return 1
    if name == "jmp" or name == "jz" or name == "jnz" or name == "call":
        return 2
    stack = name == "pop" or name == "dup" or name == "swap" or name == "over"
    math = name == "add" or name == "sub" or name == "mul" or name == "div" or name == "mod" or name == "neg"
    logic = name == "eq" or name == "lt" or name == "gt" or name == "not"
    flow = name == "ret" or name == "print" or name == "halt"
    if stack or math or logic or flow:
        return 0
    return -1


def parse_number(text):
    digits = text
    if text.startswith("-"):
        digits = text[1:]
    if len(digits) == 0:
        return None
    for char in digits:
        if char < "0" or char > "9":
            return None
    value = int(text)
    if value < -9223372036854775808 or value > 9223372036854775807:
        return None
    return value


def find_label(labels, name):
    index = 0
    while index < len(labels):
        if labels[index].name == name:
            return labels[index].address
        index = index + 1
    return None


def parse_label(word, line, labels, address):
    name = word[0:len(word) - 1]
    if not is_name(name):
        raise VmError("line " + str(line) + ": invalid label " + name)
    if find_label(labels, name) is not None:
        raise VmError("line " + str(line) + ": duplicate label " + name)
    labels.append(Label(name, address))


def parse_instruction(words, line):
    name = words[0]
    kind = operand_kind(name)
    if kind < 0:
        raise VmError("line " + str(line) + ": unknown instruction " + name)
    expected = 2
    if kind == 0:
        expected = 1
    if len(words) != expected:
        raise VmError("line " + str(line) + ": wrong operand count for " + name)
    if kind == 0:
        return Instr(name, 0, "", line)
    if kind == 2:
        return Instr(name, 0, words[1], line)
    parsed = parse_number(words[1])
    if parsed is None:
        raise VmError("line " + str(line) + ": bad number " + words[1])
    return Instr(name, parsed, "", line)


def resolve_targets(instrs, labels):
    index = 0
    while index < len(instrs):
        if operand_kind(instrs[index].name) == 2:
            found = find_label(labels, instrs[index].target)
            if found is None:
                raise VmError("line " + str(instrs[index].line) + ": unknown label " + instrs[index].target)
            instrs[index].arg = found
        index = index + 1


def assemble(text):
    lines = split_lines(text)
    instrs = []
    labels = []
    number = 0
    for line in lines:
        number = number + 1
        content = strip_comment(line)
        words = split_words(content)
        if len(words) > 0:
            first = words[0]
            colon = ord(first[len(first) - 1]) == 58
            if len(words) == 1 and colon:
                parse_label(first, number, labels, len(instrs))
            else:
                instr = parse_instruction(words, number)
                instrs.append(instr)
    resolve_targets(instrs, labels)
    return Program(instrs, labels)


def format_instr(instr):
    if operand_kind(instr.name) == 0:
        return instr.name
    return instr.name + " " + str(instr.arg)


def source_text(instr):
    kind = operand_kind(instr.name)
    if kind == 0:
        return instr.name
    if kind == 2:
        return instr.name + " " + instr.target
    return instr.name + " " + str(instr.arg)


def new_machine():
    memory = []
    while len(memory) < 8:
        memory.append(0)
    return Machine([], [], memory, 0, 0, False)


def pop_value(machine):
    if len(machine.stack) == 0:
        raise VmError("stack underflow")
    return machine.stack.pop()


def push_value(machine, value):
    machine.stack.append(value)


def step_stack(machine, instr):
    if instr.name == "push":
        if len(machine.stack) >= 16:
            raise VmError("stack overflow")
        push_value(machine, instr.arg)
        return True
    if instr.name == "pop":
        pop_value(machine)
        return True
    if instr.name == "dup":
        if len(machine.stack) >= 16:
            raise VmError("stack overflow")
        value = pop_value(machine)
        push_value(machine, value)
        push_value(machine, value)
        return True
    if instr.name == "swap":
        top = pop_value(machine)
        below = pop_value(machine)
        push_value(machine, top)
        push_value(machine, below)
        return True
    if instr.name == "over":
        if len(machine.stack) >= 16:
            raise VmError("stack overflow")
        upper = pop_value(machine)
        lower = pop_value(machine)
        push_value(machine, lower)
        push_value(machine, upper)
        push_value(machine, lower)
        return True
    return False


def step_memory(machine, instr):
    is_load = instr.name == "load"
    if not is_load and instr.name != "store":
        return False
    if instr.arg < 0 or instr.arg >= 8:
        raise VmError("bad address " + str(instr.arg))
    if is_load:
        if len(machine.stack) >= 16:
            raise VmError("stack overflow")
        loaded = machine.memory[instr.arg]
        push_value(machine, loaded)
        return True
    stored = pop_value(machine)
    machine.memory[instr.arg] = stored
    return True


def binary_result(name, left, right):
    outcome = 0
    if name == "add":
        outcome = left + right
    elif name == "sub":
        outcome = left - right
    elif name == "mul":
        outcome = left * right
    elif name == "div" or name == "mod":
        if right == 0:
            raise VmError("division by zero")
        if left == -9223372036854775808 and right == -1:
            raise VmError("overflow")
        quotient = abs(left) // abs(right)
        if (left < 0) != (right < 0):
            quotient = -quotient
        if name == "div":
            outcome = quotient
        else:
            outcome = left - right * quotient
    else:
        flag = 0
        if name == "eq" and left == right:
            flag = 1
        if name == "lt" and left < right:
            flag = 1
        if name == "gt" and left > right:
            flag = 1
        outcome = flag
    if outcome < -9223372036854775808 or outcome > 9223372036854775807:
        raise VmError("overflow")
    return outcome


def step_arith(machine, instr):
    binary = instr.name in ("add", "sub", "mul", "div", "mod", "eq", "lt", "gt")
    if binary:
        right = pop_value(machine)
        left = pop_value(machine)
        value = binary_result(instr.name, left, right)
        push_value(machine, value)
        return True
    if instr.name == "neg":
        operand = pop_value(machine)
        if operand == -9223372036854775808:
            raise VmError("overflow")
        push_value(machine, -operand)
        return True
    if instr.name == "not":
        operand = pop_value(machine)
        if operand == 0:
            push_value(machine, 1)
        else:
            push_value(machine, 0)
        return True
    return False


def step_flow(machine, instr):
    if instr.name == "jmp":
        machine.pc = instr.arg
        return True
    if instr.name == "jz" or instr.name == "jnz":
        value = pop_value(machine)
        if instr.name == "jz" and value == 0:
            machine.pc = instr.arg
        if instr.name == "jnz" and value != 0:
            machine.pc = instr.arg
        return True
    if instr.name == "call":
        if len(machine.calls) >= 64:
            raise VmError("call stack overflow")
        back = machine.pc
        machine.calls.append(back)
        machine.pc = instr.arg
        return True
    if instr.name == "ret":
        if len(machine.calls) == 0:
            raise VmError("return without call")
        machine.pc = machine.calls.pop()
        return True
    if instr.name == "print":
        value = pop_value(machine)
        print(str(value))
        return True
    if instr.name == "halt":
        machine.halted = True
        return True
    return False


def execute(machine, instr):
    stack_done = step_stack(machine, instr)
    if stack_done:
        return
    memory_done = step_memory(machine, instr)
    if memory_done:
        return
    arith_done = step_arith(machine, instr)
    if arith_done:
        return
    flow_done = step_flow(machine, instr)
    if flow_done:
        return
    raise VmError("unknown instruction " + instr.name)


def run_program(program):
    machine = new_machine()
    count = len(program.instrs)
    while not machine.halted and machine.pc < count:
        line = program.instrs[machine.pc].line
        if machine.steps == 10000:
            raise VmError("line " + str(line) + ": step limit exceeded")
        machine.steps = machine.steps + 1
        current = program.instrs[machine.pc]
        machine.pc = machine.pc + 1
        try:
            execute(machine, current)
        except VmError as error:
            raise VmError("line " + str(line) + ": " + error.message)


def load_program(path):
    try:
        with open(path, "rb") as handle:
            text = handle.read().decode("utf-8")
    except (OSError, UnicodeDecodeError):
        raise VmError("cannot read " + path)
    return assemble(text)


def command_run(path):
    try:
        program = load_program(path)
        run_program(program)
    except VmError as error:
        print("error: " + error.message)
        return False
    return True


def command_check(path):
    try:
        program = load_program(path)
    except VmError as error:
        print("error: " + error.message)
        return False
    instructions = str(len(program.instrs))
    labels = str(len(program.labels))
    print("ok: instructions " + instructions + ", labels " + labels)
    return True


def command_dump(path):
    try:
        program = load_program(path)
    except VmError as error:
        print("error: " + error.message)
        return False
    index = 0
    while index < len(program.instrs):
        print(str(index) + ": " + format_instr(program.instrs[index]))
        index = index + 1
    return True


def command_labels(path):
    try:
        program = load_program(path)
    except VmError as error:
        print("error: " + error.message)
        return False
    for label in program.labels:
        print(label.name + " " + str(label.address))
    return True


def print_labels_at(labels, address):
    for label in labels:
        if label.address == address:
            print(label.name + ":")


def command_fmt(path):
    try:
        program = load_program(path)
    except VmError as error:
        print("error: " + error.message)
        return False
    index = 0
    while index < len(program.instrs):
        print_labels_at(program.labels, index)
        print("    " + source_text(program.instrs[index]))
        index = index + 1
    print_labels_at(program.labels, len(program.instrs))
    return True


def main():
    words = sys.argv[1:]
    if len(words) == 0:
        print("usage: stackvm run|check|dump|labels|fmt <file>")
        return 1
    command = words[0]
    known = command == "run" or command == "check" or command == "dump" or command == "labels" or command == "fmt"
    if not known:
        print("unknown command " + command)
        return 1
    if len(words) != 2:
        print("usage: stackvm run|check|dump|labels|fmt <file>")
        return 1
    path = words[1]
    ok = False
    if command == "run":
        ok = command_run(path)
    elif command == "check":
        ok = command_check(path)
    elif command == "dump":
        ok = command_dump(path)
    elif command == "labels":
        ok = command_labels(path)
    else:
        ok = command_fmt(path)
    if ok:
        return 0
    return 1


sys.exit(main())
