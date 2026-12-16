#include "azri/lower.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "azri/lower_internal.hpp"

// The module: declarations in source order, one function per fn and entry
// item, then one per test case; the type mapping, string literals, and the
// slot and code bookkeeping of FunctionLowerer.
namespace azri {

namespace lower_detail {

void internal_error(std::string_view problem) {
    throw std::logic_error("azri lower: " + std::string(problem));
}

namespace {

template <typename Map, typename Key>
const typename Map::mapped_type& lookup(const Map& map, const Key& key, std::string_view what) {
    const auto found = map.find(key);
    if (found == map.end()) {
        internal_error(what);
    }
    return found->second;
}

template <typename Vector>
std::uint32_t count(const Vector& vector) {
    return static_cast<std::uint32_t>(vector.size());
}

std::uint32_t append_builtin_enum(ir::Module& module, std::string name,
                                  std::vector<std::string> variants) {
    ir::EnumDecl decl;
    decl.name = std::move(name);
    decl.payloads.assign(variants.size(), std::nullopt);
    decl.variants = std::move(variants);
    module.enums.push_back(std::move(decl));
    return count(module.enums) - 1;
}

// STD-3: the Module::structs index of the built-in struct ProcessResult, appended with
// its fields (process_result_fields, typecheck.cpp) on first use, like the built-in
// enums. No user struct takes its name, a built-in type name (AZ-E0202), so the name
// finds the one appended. It adds nothing to a module that never names it.
std::uint32_t process_result_struct(const Context& cx) {
    constexpr std::string_view name = "ProcessResult";
    for (std::size_t index = 0; index < cx.module.structs.size(); ++index) {
        if (cx.module.structs[index].name == name) {
            return static_cast<std::uint32_t>(index);
        }
    }
    ir::StructDecl decl;
    decl.name = std::string(name);
    for (const ParamSig& field : process_result_fields()) {
        decl.fields.push_back(ir::Local{field.name, cx.ir_type(field.type)});
    }
    cx.module.structs.push_back(std::move(decl));
    return count(cx.module.structs) - 1;
}

const Type& member(const std::vector<std::optional<Type>>& members, std::size_t index) {
    if (index >= members.size() || !members[index]) {
        internal_error("a declaration member without a checked type");
    }
    return *members[index];
}

const std::vector<std::optional<Type>>& members_of(const Context& cx, const ast::Item& item) {
    return lookup(cx.typed.members, &item, "a declaration without checked members");
}

Type unit_type() {
    Type type;
    type.tag = TypeTag::unit;
    type.name = "Unit";
    return type;
}

// Assigns every declaration and function its index, in source order.
void number_items(Context& cx, const ast::File& file) {
    for (const ast::Item& item : file.items) {
        if (std::holds_alternative<ast::FnDecl>(item.node) ||
            std::holds_alternative<ast::EntryDecl>(item.node)) {
            cx.functions.emplace(&item, count(cx.functions));
        } else if (const auto* decl = std::get_if<ast::StructDecl>(&item.node)) {
            cx.structs.emplace(&item, count(cx.module.structs));
            cx.module.structs.push_back(ir::StructDecl{decl->name.name, {}});
        } else if (const auto* decl = std::get_if<ast::EnumDecl>(&item.node)) {
            cx.enums.emplace(&item, count(cx.module.enums));
            cx.module.enums.push_back(ir::EnumDecl{decl->name.name, {}, {}});
        } else if (const auto* decl = std::get_if<ast::TypeDecl>(&item.node)) {
            cx.semantics.emplace(&item, count(cx.module.semantics));
            cx.module.semantics.push_back(ir::SemanticDecl{decl->name.name, {}});
        }
    }
}

// Field, payload and base types; every user type already has its index. A field's
// type is lowered before Module::structs is indexed: lowering a ProcessResult appends
// to it (STD-3), so no reference into it is held across ir_type.
void fill_declarations(Context& cx, const ast::File& file) {
    for (const ast::Item& item : file.items) {
        if (const auto* decl = std::get_if<ast::StructDecl>(&item.node)) {
            const auto& members = members_of(cx, item);
            const std::uint32_t index = cx.structs.at(&item);
            for (std::size_t i = 0; i < decl->fields.size(); ++i) {
                ir::Type field = cx.ir_type(member(members, i));
                cx.module.structs[index].fields.push_back(
                    ir::Local{decl->fields[i].name.name, std::move(field)});
            }
        } else if (const auto* decl = std::get_if<ast::EnumDecl>(&item.node)) {
            const auto& members = members_of(cx, item);
            ir::EnumDecl& out = cx.module.enums[cx.enums.at(&item)];
            for (std::size_t i = 0; i < decl->variants.size(); ++i) {
                out.variants.push_back(decl->variants[i].name.name);
                std::optional<ir::Type> payload;
                if (decl->variants[i].payload) {
                    payload = cx.ir_type(member(members, i));
                }
                out.payloads.push_back(std::move(payload));
            }
        } else if (std::holds_alternative<ast::TypeDecl>(item.node)) {
            cx.module.semantics[cx.semantics.at(&item)].base = cx.ir_type(member(members_of(cx, item), 0));
        }
    }
}

ir::Function lower_callable(Context& cx, const ast::Item& item, const std::string& name,
                            std::span<const ast::Param> params, const ast::Clauses& clauses,
                            const ast::Block& body) {
    // A pointer, not a reference: GCC 14's -Wdangling-reference misfires on a
    // reference bound to lookup()'s result when an argument is a temporary.
    const FunctionInfo* info =
        &lookup(cx.typed.functions, &item, "a function without checked types");
    FunctionLowerer lowerer(cx, cx.prefix + name, info->result);
    for (const ast::Param& param : params) {
        lowerer.param(param);
    }
    lowerer.contracts(clauses);
    lowerer.statements(body.stmts);
    lowerer.finish_body();
    return lowerer.finish();
}

void push_function(Context& cx, const ast::Item& item, ir::Function function) {
    if (cx.function_index(&item) != count(cx.module.functions)) {
        internal_error("functions lowered out of order");
    }
    cx.module.functions.push_back(std::move(function));
}

void lower_functions(Context& cx, const ast::File& file) {
    for (const ast::Item& item : file.items) {
        if (const auto* fn = std::get_if<ast::FnDecl>(&item.node)) {
            push_function(cx, item,
                          lower_callable(cx, item, fn->name.name, fn->params, fn->clauses, fn->body));
        } else if (const auto* entry = std::get_if<ast::EntryDecl>(&item.node)) {
            if (&item == cx.typed.entry) {
                cx.module.entry = count(cx.module.functions);
            }
            push_function(cx, item,
                          lower_callable(cx, item, entry->name.name, {}, entry->clauses, entry->body));
        }
    }
}

// One function per case, named after the block and the label as written.
void lower_tests(Context& cx, const ast::File& file) {
    for (const ast::Item& item : file.items) {
        const auto* test = std::get_if<ast::TestDecl>(&item.node);
        if (test == nullptr) {
            continue;
        }
        for (const ast::TestCase& test_case : test->cases) {
            const std::string_view label = cx.source.slice(test_case.label);
            FunctionLowerer lowerer(cx, "test " + test->target.name + " " + std::string(label),
                                    unit_type());
            lowerer.statements(test_case.body);
            lowerer.finish_body();
            const std::uint32_t index = count(cx.module.functions);
            cx.module.functions.push_back(lowerer.finish());
            cx.module.tests.push_back(
                ir::TestCase{test->target.name, decode_string_literal(label), index});
        }
    }
}

int hex_value(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

void append_utf8(std::string& out, std::uint32_t code) {
    if (code < 0x80U) {
        out.push_back(static_cast<char>(code));
        return;
    }
    if (code < 0x800U) {
        out.push_back(static_cast<char>(0xC0U | (code >> 6U)));
    } else if (code < 0x10000U) {
        out.push_back(static_cast<char>(0xE0U | (code >> 12U)));
        out.push_back(static_cast<char>(0x80U | ((code >> 6U) & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xF0U | (code >> 18U)));
        out.push_back(static_cast<char>(0x80U | ((code >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((code >> 6U) & 0x3FU)));
    }
    out.push_back(static_cast<char>(0x80U | (code & 0x3FU)));
}

// `\u{...}` whose `u` is at `at`; returns the index of the closing brace.
std::size_t unicode_escape(std::string_view body, std::size_t at, std::string& out) {
    std::size_t index = at + 1;
    if (index >= body.size() || body[index] != '{') {
        internal_error("a malformed \\u escape in a checked string literal");
    }
    std::uint32_t code = 0;
    for (++index; index < body.size() && body[index] != '}'; ++index) {
        const int digit = hex_value(body[index]);
        if (digit < 0) {
            internal_error("a malformed \\u escape in a checked string literal");
        }
        code = code * 16U + static_cast<std::uint32_t>(digit);
    }
    if (index >= body.size()) {
        internal_error("an unclosed \\u escape in a checked string literal");
    }
    append_utf8(out, code);
    return index;
}

}  // namespace

// Every declaration and function of every module is numbered before any is
// lowered, so a call or a type that names an item of another module finds its
// index. `files[i]` is the tree of `contexts[i]`, in dependency order.
void lower_all(std::vector<Context>& contexts, const std::vector<const ast::File*>& files) {
    if (contexts.size() != files.size()) {
        internal_error("a module without its tree");
    }
    for (std::size_t i = 0; i < contexts.size(); ++i) {
        number_items(contexts[i], *files[i]);
    }
    for (std::size_t i = 0; i < contexts.size(); ++i) {
        fill_declarations(contexts[i], *files[i]);
    }
    for (std::size_t i = 0; i < contexts.size(); ++i) {
        lower_functions(contexts[i], *files[i]);
    }
    for (std::size_t i = 0; i < contexts.size(); ++i) {
        lower_tests(contexts[i], *files[i]);
    }
}

Context::Context(const SourceFile& source_file, const ResolvedProgram& resolved_program,
                 const TypedProgram& typed_program, ir::Module& target, Links& links,
                 std::uint32_t file_index, std::string name_prefix)
    : source(source_file),
      resolved(resolved_program),
      typed(typed_program),
      module(target),
      file(file_index),
      prefix(std::move(name_prefix)),
      functions(links.functions),
      structs(links.structs),
      enums(links.enums),
      semantics(links.semantics),
      exit_code_enum(links.exit_code_enum),
      io_error_enum(links.io_error_enum) {}

ir::Type Context::ir_type(const Type& type) const {
    std::vector<ir::Type> args;
    args.reserve(type.args.size());
    for (const Type& arg : type.args) {
        args.push_back(ir_type(arg));
    }
    using K = ir::TypeKind;
    switch (type.tag) {
        case TypeTag::int32: return ir::make_type(K::int32);
        case TypeTag::int64: return ir::make_type(K::int64);
        case TypeTag::uint64: return ir::make_type(K::uint64);
        case TypeTag::int256: return ir::make_type(K::int256);
        case TypeTag::uint256: return ir::make_type(K::uint256);
        case TypeTag::float64: return ir::make_type(K::float64);
        case TypeTag::boolean: return ir::make_type(K::boolean);
        case TypeTag::string: return ir::make_type(K::string);
        case TypeTag::bytes: return ir::make_type(K::string);  // STD-2: a String cell, any bytes
        case TypeTag::unit: return ir::make_type(K::unit);
        case TypeTag::exit_code: return ir::make_type(K::exit_code);
        case TypeTag::io_error: return ir::make_type(K::io_error);
        case TypeTag::option: return ir::make_type(K::option, std::move(args));
        case TypeTag::result: return ir::make_type(K::result, std::move(args));
        case TypeTag::vector: return ir::make_type(K::vector, std::move(args));
        case TypeTag::dictionary: return ir::make_type(K::dictionary, std::move(args));
        case TypeTag::own: return ir::make_type(K::own, std::move(args));
        case TypeTag::shared: return ir::make_type(K::shared, std::move(args));
        case TypeTag::ref: return ir::make_type(K::ref, std::move(args));
        case TypeTag::mut: return ir::make_type(K::mut, std::move(args));
        case TypeTag::structure:
            return ir::make_decl_type(K::user_struct, lookup(structs, type.item, "an unknown struct type"));
        case TypeTag::process_result:  // STD-3: the built-in struct, appended on first use
            return ir::make_decl_type(K::user_struct, process_result_struct(*this));
        case TypeTag::enumeration:
            return ir::make_decl_type(K::user_enum, lookup(enums, type.item, "an unknown enum type"));
        case TypeTag::semantic:
            return ir::make_decl_type(K::semantic, lookup(semantics, type.item, "an unknown semantic type"));
        case TypeTag::error:
            break;
    }
    internal_error("a type that did not check");
}

const Type& Context::type_of(const ast::Expr& expr) const {
    const Type* type = typed.type_of(expr);
    if (type == nullptr || type->tag == TypeTag::error) {
        internal_error("an expression without a checked type");
    }
    return *type;
}

const Signature& Context::call_of(const ast::Expr& expr) const {
    const Signature* signature = typed.call(expr);
    if (signature == nullptr) {
        internal_error("a call without a checked signature");
    }
    return *signature;
}

std::uint32_t Context::function_index(const ast::Item* item) const {
    return lookup(functions, item, "a call of an item that is not a function");
}

std::uint32_t Context::enum_decl(const Type& type) {
    if (type.tag == TypeTag::enumeration) {
        return lookup(enums, type.item, "an unknown enum type");
    }
    if (type.tag == TypeTag::exit_code) {
        if (!exit_code_enum) {
            exit_code_enum = append_builtin_enum(module, "ExitCode", {"Success", "Failure"});
        }
        return *exit_code_enum;
    }
    if (type.tag == TypeTag::io_error) {
        if (!io_error_enum) {
            io_error_enum = append_builtin_enum(
                module, "IoError", {"NotFound", "PermissionDenied", "InvalidUtf8", "Other"});
        }
        return *io_error_enum;
    }
    internal_error("name() on a type that is not an enum");
}

std::uint32_t variant_tag(const VariantBinding& binding) {
    if (binding.enum_item == nullptr && binding.enum_name == "Option") {
        return binding.name == "Some" ? ir::kSomeTag : ir::kNoneTag;
    }
    return binding.index;
}

ir::Num num_of(const Type& type) {
    switch (type.tag) {
        case TypeTag::int32:
            return ir::Num::int32;
        case TypeTag::int64:
            return ir::Num::int64;
        case TypeTag::uint64:
            return ir::Num::uint64;
        case TypeTag::int256:
            return ir::Num::int256;
        case TypeTag::uint256:
            return ir::Num::uint256;
        case TypeTag::float64:
            return ir::Num::float64;
        default:
            break;
    }
    internal_error("a numeric operation on a type that is not a number");
}

bool is_reference(const Type& type) {
    return type.tag == TypeTag::ref || type.tag == TypeTag::mut;
}

FunctionLowerer::FunctionLowerer(Context& context, std::string name, Type result)
    : cx_(context), result_(std::move(result)) {
    fn_.name = std::move(name);
    fn_.result = cx_.ir_type(result_);
    fn_.file = cx_.file;
}

void FunctionLowerer::param(const ast::Param& param) {
    if (fn_.locals.size() != fn_.param_count) {
        internal_error("a parameter declared after a local");
    }
    declare(local_index(cx_.resolved.local(param)));
    ++fn_.param_count;
}

ir::Function FunctionLowerer::finish() {
    return std::move(fn_);
}

std::uint32_t FunctionLowerer::local_index(const Local* local) const {
    if (local == nullptr) {
        internal_error("a declaration without a resolved local");
    }
    return static_cast<std::uint32_t>(local - cx_.resolved.locals.data());
}

std::uint32_t FunctionLowerer::declare(std::uint32_t local) {
    if (const auto found = slots_.find(local); found != slots_.end()) {
        return found->second;
    }
    const Type* type = cx_.typed.local_type(local);
    if (type == nullptr || local >= cx_.resolved.locals.size()) {
        internal_error("a local without a checked type");
    }
    const std::uint32_t slot = count(fn_.locals);
    fn_.locals.push_back(ir::Local{cx_.resolved.locals[local].name, cx_.ir_type(*type)});
    slots_.emplace(local, slot);
    return slot;
}

std::uint32_t FunctionLowerer::slot(std::uint32_t local) const {
    return lookup(slots_, local, "a use of a local outside its function");
}

std::uint32_t FunctionLowerer::local_slot(const ast::Expr& name) const {
    const ValueBinding* binding = cx_.resolved.value(name);
    if (binding == nullptr || binding->kind != ValueKind::local) {
        internal_error("a value use that is not a local");
    }
    return slot(binding->local);
}

std::uint32_t FunctionLowerer::hidden(std::string name, ir::Type type) {
    fn_.locals.push_back(ir::Local{std::move(name), std::move(type)});
    return count(fn_.locals) - 1;
}

std::uint32_t FunctionLowerer::result_slot() {
    if (!result_slot_) {
        result_slot_ = hidden("result", cx_.ir_type(result_));
    }
    return *result_slot_;
}

std::uint32_t FunctionLowerer::emit(ir::Instruction instruction) {
    fn_.code.push_back(std::move(instruction));
    return count(fn_.code) - 1;
}

std::uint32_t FunctionLowerer::next() const {
    return count(fn_.code);
}

void FunctionLowerer::patch(std::uint32_t at, std::uint32_t target) {
    if (at >= fn_.code.size()) {
        internal_error("a jump patched out of range");
    }
    fn_.code[at].a = target;
}

void FunctionLowerer::set_targets(std::uint32_t at, std::vector<std::uint32_t> targets) {
    if (at >= fn_.code.size()) {
        internal_error("a branch patched out of range");
    }
    fn_.code[at].targets = std::move(targets);
}

}  // namespace lower_detail

std::string decode_string_literal(std::string_view literal) {
    if (literal.size() < 2 || literal.front() != '"' || literal.back() != '"') {
        lower_detail::internal_error("a string literal without its quotes");
    }
    const std::string_view body = literal.substr(1, literal.size() - 2);
    std::string out;
    for (std::size_t i = 0; i < body.size(); ++i) {
        if (body[i] != '\\') {
            out.push_back(body[i]);
            continue;
        }
        if (++i >= body.size()) {
            lower_detail::internal_error("an escape at the end of a string literal");
        }
        switch (body[i]) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case 'n': out.push_back('\n'); break;
            case 't': out.push_back('\t'); break;
            case 'r': out.push_back('\r'); break;
            case '0': out.push_back('\0'); break;
            case 'u': i = lower_detail::unicode_escape(body, i, out); break;
            default: lower_detail::internal_error("an invalid escape in a checked string literal");
        }
    }
    return out;
}

ir::Module lower(const SourceFile& source, const ast::File& file, const ResolvedProgram& resolved,
                 const TypedProgram& typed) {
    ir::Module module;
    module.path = source.path();
    module.text = std::string(source.text());
    lower_detail::Links links;
    std::vector<lower_detail::Context> contexts;
    contexts.emplace_back(source, resolved, typed, module, links, 0, std::string());
    lower_detail::lower_all(contexts, {&file});
    return module;
}

ir::Module lower_program(const Program& program) {
    if (program.modules.empty() || program.order.size() != program.modules.size()) {
        lower_detail::internal_error("a program without its dependency order");
    }
    const ProgramModule& root = program.modules.front();
    ir::Module module;
    module.path = root.source->path();
    module.text = std::string(root.source->text());
    lower_detail::Links links;
    std::vector<lower_detail::Context> contexts;
    std::vector<const ast::File*> files;
    contexts.reserve(program.order.size());
    for (const std::size_t index : program.order) {
        const ProgramModule& part = program.modules[index];
        if (!part.file || !part.resolved || !part.typed) {
            lower_detail::internal_error("a module of the program that did not check");
        }
        std::uint32_t file = 0;
        std::string prefix;
        if (index != 0) {
            module.files.push_back(
                ir::SourceText{part.source->path(), std::string(part.source->text())});
            file = static_cast<std::uint32_t>(module.files.size());
            prefix = part.name + ".";
        }
        contexts.emplace_back(*part.source, *part.resolved, *part.typed, module, links, file,
                              std::move(prefix));
        files.push_back(part.file.get());
    }
    lower_detail::lower_all(contexts, files);
    return module;
}

}  // namespace azri
