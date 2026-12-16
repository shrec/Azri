#include "azri/ir.hpp"

#include <cstddef>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace azri::ir {

namespace {

std::string at(const Function& function, std::size_t pc, std::string_view problem) {
    std::string out = "function '";
    out += function.name;
    out += "' instruction ";
    out += std::to_string(pc);
    out += ": ";
    out += problem;
    return out;
}

bool uses_local(Op op) {
    switch (op) {
        case Op::load_local:
        case Op::move_local:
        case Op::bind_local:
        case Op::store_local:
        case Op::addr_local:
            return true;
        default:
            return false;
    }
}

bool uses_jump(Op op) {
    switch (op) {
        case Op::jump:
        case Op::jump_if_false:
        case Op::and_then:
        case Op::or_else:
            return true;
        default:
            return false;
    }
}

std::optional<std::string> check_instruction(const Module& module, const Function& function,
                                             std::size_t pc) {
    const Instruction& in = function.code[pc];
    const std::size_t size = function.code.size();
    if (uses_local(in.op) && in.a >= function.locals.size()) {
        return at(function, pc, "local slot out of range");
    }
    if (uses_jump(in.op) && in.a >= size) {
        return at(function, pc, "jump target out of range");
    }
    if (in.op == Op::branch_tag) {
        if (in.targets.empty()) {
            return at(function, pc, "branch_tag without targets");
        }
        for (const std::uint32_t target : in.targets) {
            if (target >= size) {
                return at(function, pc, "branch target out of range");
            }
        }
    }
    if (in.op == Op::call && in.a >= module.functions.size()) {
        return at(function, pc, "called function out of range");
    }
    if (in.op == Op::make_variant && in.b > 1) {
        return at(function, pc, "a variant carries at most one payload");
    }
    if (in.op == Op::call_builtin && in.builtin == Builtin::enum_name &&
        in.a >= module.enums.size()) {
        return at(function, pc, "enum declaration out of range");
    }
    return std::nullopt;
}

std::optional<std::string> check_function(const Module& module, const Function& function) {
    if (function.param_count > function.locals.size()) {
        return "function '" + function.name + "': more parameters than locals";
    }
    if (function.code.empty()) {
        return "function '" + function.name + "': no code";
    }
    for (std::size_t pc = 0; pc < function.code.size(); ++pc) {
        if (auto problem = check_instruction(module, function, pc)) {
            return problem;
        }
    }
    return std::nullopt;
}

std::optional<std::string> check_runnable(const Module& module, std::uint32_t index,
                                          std::string_view what) {
    if (index >= module.functions.size()) {
        return std::string(what) + " function out of range";
    }
    if (module.functions[index].param_count != 0) {
        return std::string(what) + " function takes parameters";
    }
    return std::nullopt;
}

}  // namespace

Type make_type(TypeKind kind, std::vector<Type> args) {
    Type type;
    type.kind = kind;
    type.args = std::move(args);
    return type;
}

Type make_decl_type(TypeKind kind, std::uint32_t decl) {
    Type type;
    type.kind = kind;
    type.decl = decl;
    return type;
}

const std::string& file_path(const Module& module, std::uint32_t file) {
    return file == 0 ? module.path : module.files.at(file - 1).path;
}

const std::string& file_text(const Module& module, std::uint32_t file) {
    return file == 0 ? module.text : module.files.at(file - 1).text;
}

std::optional<std::string> verify(const Module& module) {
    for (const Function& function : module.functions) {
        if (function.file > module.files.size()) {
            return "function '" + function.name + "': source file " +
                   std::to_string(function.file) + " out of range";
        }
        if (auto problem = check_function(module, function)) {
            return problem;
        }
    }
    if (module.entry) {
        if (auto problem = check_runnable(module, *module.entry, "entry")) {
            return problem;
        }
    }
    for (const TestCase& test : module.tests) {
        if (auto problem = check_runnable(module, test.function, "test case")) {
            return problem;
        }
    }
    return std::nullopt;
}

Instruction make(Op op, Span span) {
    Instruction in;
    in.op = op;
    in.span = span;
    return in;
}

Instruction make_num(Op op, Num num, Span span) {
    Instruction in = make(op, span);
    in.num = num;
    return in;
}

Instruction make_operand(Op op, std::uint32_t a, Span span) {
    Instruction in = make(op, span);
    in.a = a;
    return in;
}

Instruction make_builtin(Builtin builtin, Span span) {
    Instruction in = make(Op::call_builtin, span);
    in.builtin = builtin;
    return in;
}

Instruction make_builtin(Builtin builtin, Num num, Span span) {
    Instruction in = make_builtin(builtin, span);
    in.num = num;
    return in;
}

Instruction make_variant(std::uint32_t tag, bool has_payload) {
    Instruction in = make_operand(Op::make_variant, tag);
    in.b = has_payload ? 1 : 0;
    return in;
}

Instruction make_branch(std::vector<std::uint32_t> targets) {
    Instruction in = make(Op::branch_tag);
    in.targets = std::move(targets);
    return in;
}

Instruction push_int(Num num, std::int64_t value) {
    Instruction in = make_num(Op::push_int, num);
    in.integer = value;
    return in;
}

Instruction push_uint(std::uint64_t value) {
    Instruction in = make_num(Op::push_int, Num::uint64);
    in.natural = value;
    return in;
}

Instruction push_wide(Num num, std::string decimal) {
    Instruction in = make_num(Op::push_int, num);
    in.text = std::move(decimal);
    return in;
}

Instruction push_float(double value) {
    Instruction in = make_num(Op::push_float, Num::float64);
    in.real = value;
    return in;
}

Instruction push_bool(bool value) {
    Instruction in = make(Op::push_bool);
    in.integer = value ? 1 : 0;
    return in;
}

Instruction push_string(std::string value) {
    Instruction in = make(Op::push_string);
    in.text = std::move(value);
    return in;
}

FunctionBuilder::FunctionBuilder(std::string name, Type result) {
    function_.name = std::move(name);
    function_.result = std::move(result);
}

std::uint32_t FunctionBuilder::param(std::string name, Type type) {
    if (function_.locals.size() != function_.param_count) {
        throw std::logic_error("ir::FunctionBuilder: parameter declared after a local");
    }
    ++function_.param_count;
    return local(std::move(name), std::move(type));
}

std::uint32_t FunctionBuilder::local(std::string name, Type type) {
    function_.locals.push_back(Local{std::move(name), std::move(type)});
    return static_cast<std::uint32_t>(function_.locals.size() - 1);
}

std::uint32_t FunctionBuilder::emit(Instruction instruction) {
    function_.code.push_back(std::move(instruction));
    return static_cast<std::uint32_t>(function_.code.size() - 1);
}

std::uint32_t FunctionBuilder::next() const {
    return static_cast<std::uint32_t>(function_.code.size());
}

void FunctionBuilder::patch(std::uint32_t index, std::uint32_t target) {
    if (index >= function_.code.size()) {
        throw std::logic_error("ir::FunctionBuilder: patch index out of range");
    }
    function_.code[index].a = target;
}

Function FunctionBuilder::finish() {
    return std::move(function_);
}

}  // namespace azri::ir
