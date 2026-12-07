#include <charconv>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

struct Instr {
    std::string name;
    std::int64_t arg = 0;
    std::string target;
    std::int64_t line = 0;
};

struct Label {
    std::string name;
    std::int64_t address = 0;
};

struct Program {
    std::vector<Instr> instrs;
    std::vector<Label> labels;
};

struct Machine {
    std::vector<std::int64_t> stack;
    std::vector<std::int64_t> calls;
    std::vector<std::int64_t> memory;
    std::int64_t pc = 0;
    std::int64_t steps = 0;
    bool halted = false;
};

struct VmError {
    std::string message;
};

constexpr std::int64_t int64_min = std::numeric_limits<std::int64_t>::min();

bool is_space(std::int64_t byte) {
    return byte == 32;
}

bool is_letter(std::int64_t byte) {
    const bool upper = byte >= 65 && byte <= 90;
    const bool lower = byte >= 97 && byte <= 122;
    return upper || lower || byte == 95;
}

bool is_name(const std::string& text) {
    if (text.empty()) {
        return false;
    }
    if (!is_letter(static_cast<unsigned char>(text[0]))) {
        return false;
    }
    bool valid = true;
    std::size_t index = 1;
    while (index < text.size()) {
        if (!is_letter(static_cast<unsigned char>(text[index]))) {
            valid = false;
        }
        index = index + 1;
    }
    return valid;
}

std::string strip_comment(const std::string& line) {
    std::size_t index = 0;
    while (index < line.size() && is_space(static_cast<unsigned char>(line[index]))) {
        index = index + 1;
    }
    if (index < line.size() && line[index] == '#') {
        return "";
    }
    return line;
}

std::vector<std::string> split_words(const std::string& text) {
    std::vector<std::string> words;
    std::size_t start = 0;
    std::size_t index = 0;
    while (index < text.size()) {
        if (is_space(static_cast<unsigned char>(text[index]))) {
            if (index > start) {
                words.push_back(text.substr(start, index - start));
            }
            start = index + 1;
        }
        index = index + 1;
    }
    if (index > start) {
        words.push_back(text.substr(start, index - start));
    }
    return words;
}

std::vector<std::string> split_lines(const std::string& text) {
    std::vector<std::string> lines;
    std::size_t start = 0;
    std::size_t index = 0;
    while (index < text.size()) {
        if (text[index] == '\n') {
            lines.push_back(text.substr(start, index - start));
            start = index + 1;
        }
        index = index + 1;
    }
    lines.push_back(text.substr(start, index - start));
    return lines;
}

std::int64_t operand_kind(const std::string& name) {
    if (name == "push" || name == "load" || name == "store") {
        return 1;
    }
    if (name == "jmp" || name == "jz" || name == "jnz" || name == "call") {
        return 2;
    }
    const bool stack = name == "pop" || name == "dup" || name == "swap" || name == "over";
    const bool math = name == "add" || name == "sub" || name == "mul" || name == "div" || name == "mod" || name == "neg";
    const bool logic = name == "eq" || name == "lt" || name == "gt" || name == "not";
    const bool flow = name == "ret" || name == "print" || name == "halt";
    if (stack || math || logic || flow) {
        return 0;
    }
    return -1;
}

std::optional<std::int64_t> parse_number(const std::string& text) {
    const std::size_t first = !text.empty() && text[0] == '-' ? 1 : 0;
    if (first == text.size()) {
        return std::nullopt;
    }
    for (std::size_t index = first; index < text.size(); ++index) {
        if (text[index] < '0' || text[index] > '9') {
            return std::nullopt;
        }
    }
    std::int64_t value = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc()) {
        return std::nullopt;
    }
    return value;
}

std::optional<std::int64_t> find_label(const std::vector<Label>& labels, const std::string& name) {
    std::size_t index = 0;
    while (index < labels.size()) {
        if (labels[index].name == name) {
            return labels[index].address;
        }
        index = index + 1;
    }
    return std::nullopt;
}

void parse_label(const std::string& word, std::int64_t line, std::vector<Label>& labels, std::int64_t address) {
    const std::string name = word.substr(0, word.size() - 1);
    if (!is_name(name)) {
        throw VmError{"line " + std::to_string(line) + ": invalid label " + name};
    }
    if (find_label(labels, name).has_value()) {
        throw VmError{"line " + std::to_string(line) + ": duplicate label " + name};
    }
    labels.push_back(Label{name, address});
}

Instr parse_instruction(const std::vector<std::string>& words, std::int64_t line) {
    const std::string name = words[0];
    const std::int64_t kind = operand_kind(name);
    if (kind < 0) {
        throw VmError{"line " + std::to_string(line) + ": unknown instruction " + name};
    }
    std::size_t expected = 2;
    if (kind == 0) {
        expected = 1;
    }
    if (words.size() != expected) {
        throw VmError{"line " + std::to_string(line) + ": wrong operand count for " + name};
    }
    if (kind == 0) {
        return Instr{name, 0, "", line};
    }
    if (kind == 2) {
        return Instr{name, 0, words[1], line};
    }
    const std::optional<std::int64_t> parsed = parse_number(words[1]);
    if (!parsed) {
        throw VmError{"line " + std::to_string(line) + ": bad number " + words[1]};
    }
    return Instr{name, *parsed, "", line};
}

void resolve_targets(std::vector<Instr>& instrs, const std::vector<Label>& labels) {
    std::size_t index = 0;
    while (index < instrs.size()) {
        if (operand_kind(instrs[index].name) == 2) {
            const std::optional<std::int64_t> found = find_label(labels, instrs[index].target);
            if (!found) {
                throw VmError{"line " + std::to_string(instrs[index].line) + ": unknown label " + instrs[index].target};
            }
            instrs[index].arg = *found;
        }
        index = index + 1;
    }
}

Program assemble(const std::string& text) {
    const std::vector<std::string> lines = split_lines(text);
    std::vector<Instr> instrs;
    std::vector<Label> labels;
    std::int64_t number = 0;
    for (const std::string& line : lines) {
        number = number + 1;
        const std::string content = strip_comment(line);
        const std::vector<std::string> words = split_words(content);
        if (!words.empty()) {
            const std::string& first = words[0];
            const bool colon = first[first.size() - 1] == ':';
            if (words.size() == 1 && colon) {
                parse_label(first, number, labels, static_cast<std::int64_t>(instrs.size()));
            } else {
                const Instr instr = parse_instruction(words, number);
                instrs.push_back(instr);
            }
        }
    }
    resolve_targets(instrs, labels);
    return Program{instrs, labels};
}

std::string format_instr(const Instr& instr) {
    if (operand_kind(instr.name) == 0) {
        return instr.name;
    }
    return instr.name + " " + std::to_string(instr.arg);
}

std::string source_text(const Instr& instr) {
    const std::int64_t kind = operand_kind(instr.name);
    if (kind == 0) {
        return instr.name;
    }
    if (kind == 2) {
        return instr.name + " " + instr.target;
    }
    return instr.name + " " + std::to_string(instr.arg);
}

Machine new_machine() {
    Machine machine;
    while (machine.memory.size() < 8) {
        machine.memory.push_back(0);
    }
    return machine;
}

std::int64_t pop_value(Machine& machine) {
    if (machine.stack.empty()) {
        throw VmError{"stack underflow"};
    }
    const std::int64_t value = machine.stack.back();
    machine.stack.pop_back();
    return value;
}

void push_value(Machine& machine, std::int64_t value) {
    machine.stack.push_back(value);
}

bool step_stack(Machine& machine, const Instr& instr) {
    if (instr.name == "push") {
        if (machine.stack.size() >= 16) {
            throw VmError{"stack overflow"};
        }
        push_value(machine, instr.arg);
        return true;
    }
    if (instr.name == "pop") {
        pop_value(machine);
        return true;
    }
    if (instr.name == "dup") {
        if (machine.stack.size() >= 16) {
            throw VmError{"stack overflow"};
        }
        const std::int64_t value = pop_value(machine);
        push_value(machine, value);
        push_value(machine, value);
        return true;
    }
    if (instr.name == "swap") {
        const std::int64_t top = pop_value(machine);
        const std::int64_t below = pop_value(machine);
        push_value(machine, top);
        push_value(machine, below);
        return true;
    }
    if (instr.name == "over") {
        if (machine.stack.size() >= 16) {
            throw VmError{"stack overflow"};
        }
        const std::int64_t upper = pop_value(machine);
        const std::int64_t lower = pop_value(machine);
        push_value(machine, lower);
        push_value(machine, upper);
        push_value(machine, lower);
        return true;
    }
    return false;
}

bool step_memory(Machine& machine, const Instr& instr) {
    const bool is_load = instr.name == "load";
    if (!is_load && instr.name != "store") {
        return false;
    }
    if (instr.arg < 0 || instr.arg >= 8) {
        throw VmError{"bad address " + std::to_string(instr.arg)};
    }
    if (is_load) {
        if (machine.stack.size() >= 16) {
            throw VmError{"stack overflow"};
        }
        const std::int64_t loaded = machine.memory[static_cast<std::size_t>(instr.arg)];
        push_value(machine, loaded);
        return true;
    }
    const std::int64_t stored = pop_value(machine);
    machine.memory[static_cast<std::size_t>(instr.arg)] = stored;
    return true;
}

std::int64_t binary_result(const std::string& name, std::int64_t left, std::int64_t right) {
    std::int64_t outcome = 0;
    bool overflow = false;
    if (name == "add") {
        overflow = __builtin_add_overflow(left, right, &outcome);
    } else if (name == "sub") {
        overflow = __builtin_sub_overflow(left, right, &outcome);
    } else if (name == "mul") {
        overflow = __builtin_mul_overflow(left, right, &outcome);
    } else if (name == "div" || name == "mod") {
        if (right == 0) {
            throw VmError{"division by zero"};
        }
        if (left == int64_min && right == -1) {
            throw VmError{"overflow"};
        }
        if (name == "div") {
            outcome = left / right;
        } else {
            outcome = left % right;
        }
    } else {
        std::int64_t flag = 0;
        if (name == "eq" && left == right) {
            flag = 1;
        }
        if (name == "lt" && left < right) {
            flag = 1;
        }
        if (name == "gt" && left > right) {
            flag = 1;
        }
        outcome = flag;
    }
    if (overflow) {
        throw VmError{"overflow"};
    }
    return outcome;
}

bool step_arith(Machine& machine, const Instr& instr) {
    const bool binary = instr.name == "add" || instr.name == "sub" || instr.name == "mul" || instr.name == "div" ||
                        instr.name == "mod" || instr.name == "eq" || instr.name == "lt" || instr.name == "gt";
    if (binary) {
        const std::int64_t right = pop_value(machine);
        const std::int64_t left = pop_value(machine);
        const std::int64_t value = binary_result(instr.name, left, right);
        push_value(machine, value);
        return true;
    }
    if (instr.name == "neg") {
        const std::int64_t operand = pop_value(machine);
        if (operand == int64_min) {
            throw VmError{"overflow"};
        }
        push_value(machine, -operand);
        return true;
    }
    if (instr.name == "not") {
        const std::int64_t operand = pop_value(machine);
        if (operand == 0) {
            push_value(machine, 1);
        } else {
            push_value(machine, 0);
        }
        return true;
    }
    return false;
}

bool step_flow(Machine& machine, const Instr& instr) {
    if (instr.name == "jmp") {
        machine.pc = instr.arg;
        return true;
    }
    if (instr.name == "jz" || instr.name == "jnz") {
        const std::int64_t value = pop_value(machine);
        if (instr.name == "jz" && value == 0) {
            machine.pc = instr.arg;
        }
        if (instr.name == "jnz" && value != 0) {
            machine.pc = instr.arg;
        }
        return true;
    }
    if (instr.name == "call") {
        if (machine.calls.size() >= 64) {
            throw VmError{"call stack overflow"};
        }
        const std::int64_t back = machine.pc;
        machine.calls.push_back(back);
        machine.pc = instr.arg;
        return true;
    }
    if (instr.name == "ret") {
        if (machine.calls.empty()) {
            throw VmError{"return without call"};
        }
        machine.pc = machine.calls.back();
        machine.calls.pop_back();
        return true;
    }
    if (instr.name == "print") {
        const std::int64_t value = pop_value(machine);
        std::cout << value << "\n";
        return true;
    }
    if (instr.name == "halt") {
        machine.halted = true;
        return true;
    }
    return false;
}

void execute(Machine& machine, const Instr& instr) {
    const bool stack_done = step_stack(machine, instr);
    if (stack_done) {
        return;
    }
    const bool memory_done = step_memory(machine, instr);
    if (memory_done) {
        return;
    }
    const bool arith_done = step_arith(machine, instr);
    if (arith_done) {
        return;
    }
    const bool flow_done = step_flow(machine, instr);
    if (flow_done) {
        return;
    }
    throw VmError{"unknown instruction " + instr.name};
}

void run_program(const Program& program) {
    Machine machine = new_machine();
    const std::int64_t count = static_cast<std::int64_t>(program.instrs.size());
    while (!machine.halted && machine.pc < count) {
        const std::int64_t line = program.instrs[static_cast<std::size_t>(machine.pc)].line;
        if (machine.steps == 10000) {
            throw VmError{"line " + std::to_string(line) + ": step limit exceeded"};
        }
        machine.steps = machine.steps + 1;
        const Instr& current = program.instrs[static_cast<std::size_t>(machine.pc)];
        machine.pc = machine.pc + 1;
        try {
            execute(machine, current);
        } catch (const VmError& error) {
            throw VmError{"line " + std::to_string(line) + ": " + error.message};
        }
    }
}

Program load_program(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        throw VmError{"cannot read " + path};
    }
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return assemble(text);
}

bool command_run(const std::string& path) {
    try {
        const Program program = load_program(path);
        run_program(program);
    } catch (const VmError& error) {
        std::cout << "error: " << error.message << "\n";
        return false;
    }
    return true;
}

bool command_check(const std::string& path) {
    Program program;
    try {
        program = load_program(path);
    } catch (const VmError& error) {
        std::cout << "error: " << error.message << "\n";
        return false;
    }
    const std::string instructions = std::to_string(program.instrs.size());
    const std::string labels = std::to_string(program.labels.size());
    std::cout << "ok: instructions " << instructions << ", labels " << labels << "\n";
    return true;
}

bool command_dump(const std::string& path) {
    Program program;
    try {
        program = load_program(path);
    } catch (const VmError& error) {
        std::cout << "error: " << error.message << "\n";
        return false;
    }
    std::size_t index = 0;
    while (index < program.instrs.size()) {
        std::cout << index << ": " << format_instr(program.instrs[index]) << "\n";
        index = index + 1;
    }
    return true;
}

bool command_labels(const std::string& path) {
    Program program;
    try {
        program = load_program(path);
    } catch (const VmError& error) {
        std::cout << "error: " << error.message << "\n";
        return false;
    }
    for (const Label& label : program.labels) {
        std::cout << label.name << " " << label.address << "\n";
    }
    return true;
}

void print_labels_at(const std::vector<Label>& labels, std::int64_t address) {
    for (const Label& label : labels) {
        if (label.address == address) {
            std::cout << label.name << ":\n";
        }
    }
}

bool command_fmt(const std::string& path) {
    Program program;
    try {
        program = load_program(path);
    } catch (const VmError& error) {
        std::cout << "error: " << error.message << "\n";
        return false;
    }
    std::size_t index = 0;
    while (index < program.instrs.size()) {
        print_labels_at(program.labels, static_cast<std::int64_t>(index));
        std::cout << "    " << source_text(program.instrs[index]) << "\n";
        index = index + 1;
    }
    print_labels_at(program.labels, static_cast<std::int64_t>(program.instrs.size()));
    return true;
}

int main(int argc, char** argv) {
    const std::vector<std::string> words(argv + 1, argv + argc);
    if (words.empty()) {
        std::cout << "usage: stackvm run|check|dump|labels|fmt <file>\n";
        return 1;
    }
    const std::string command = words[0];
    const bool known = command == "run" || command == "check" || command == "dump" || command == "labels" || command == "fmt";
    if (!known) {
        std::cout << "unknown command " << command << "\n";
        return 1;
    }
    if (words.size() != 2) {
        std::cout << "usage: stackvm run|check|dump|labels|fmt <file>\n";
        return 1;
    }
    const std::string path = words[1];
    bool ok = false;
    if (command == "run") {
        ok = command_run(path);
    } else if (command == "check") {
        ok = command_check(path);
    } else if (command == "dump") {
        ok = command_dump(path);
    } else if (command == "labels") {
        ok = command_labels(path);
    } else {
        ok = command_fmt(path);
    }
    if (ok) {
        return 0;
    }
    return 1;
}
