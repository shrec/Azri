#include "azri/driver.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "azri/format.hpp"
#include "azri/holes.hpp"
#include "azri/ownership.hpp"
#include "azri/program.hpp"
#include "azri/resolve.hpp"
#include "azri/typecheck.hpp"

namespace azri {

namespace {

// The last stage (reference §1.8, §8.1): the file bytes must equal the
// formatter output. The one fix replaces the whole file.
void check_layout(const SourceFile& source, const ast::File& file, DiagnosticSink& sink) {
    const std::string formatted = format_file(source, file);
    if (formatted == source.text()) {
        return;
    }
    const Span whole{0, static_cast<std::uint32_t>(source.text().size())};
    sink.report(Diagnostic{"AZ-E0007",
                           Severity::error,
                           "layout differs from the canonical formatter output",
                           whole,
                           {},
                           Fix{"replace the file with the formatter output",
                               {TextEdit{whole, formatted}}}});
}

void append(ProgramModule& module, const DiagnosticSink& sink) {
    const std::vector<Diagnostic>& found = sink.all();
    module.diagnostics.insert(module.diagnostics.end(), found.begin(), found.end());
}

// The module that declares each item of the program.
using Owners = std::unordered_map<const ast::Item*, std::size_t>;

Owners owners_of(const Program& program) {
    Owners owners;
    for (std::size_t index = 0; index < program.modules.size(); ++index) {
        for (const ast::Item& item : program.modules[index].file->items) {
            owners[&item] = index;
        }
    }
    return owners;
}

ModuleContext context_of(const Program& program, std::size_t index) {
    ModuleContext context;
    context.is_root = index == 0;
    const ProgramModule& module = program.modules[index];
    for (std::size_t slot = 0; slot < module.uses.size(); ++slot) {
        if (module.uses[slot] == no_module) {
            continue;
        }
        const ProgramModule& used = program.modules[module.uses[slot]];
        context.imports.push_back(
            ModuleImport{&module.file->uses[slot], used.file.get(), used.source});
    }
    return context;
}

// A user type as module `self` writes it: `Journal` in its own module and
// `Ledger.Journal` in every other one (M1), so types compare by name as within
// one file.
void respell(Type& type, const Program& program, const Owners& owners, std::size_t self) {
    const bool user = type.tag == TypeTag::structure || type.tag == TypeTag::enumeration ||
                      type.tag == TypeTag::semantic;
    if (user && type.item != nullptr) {
        const auto owner = owners.find(type.item);
        const ast::Identifier* name = detail::declared_name(*type.item);
        if (owner != owners.end() && name != nullptr) {
            type.name = owner->second == self
                            ? name->name
                            : program.modules[owner->second].name + "." + name->name;
        }
    }
    for (Type& argument : type.args) {
        respell(argument, program, owners, self);
    }
}

// What module `self` takes from the modules checked before it: the signatures
// and member types of their items, and where each item of another module is.
// `rank[i]` is the position of module i in `program.order`: a module after
// `self` gives nothing, also when it holds the types of an earlier check (a
// module reused by check_loaded_program).
ModuleTypes imports_of(const Program& program, const Owners& owners, std::size_t self,
                       const std::vector<std::size_t>& rank) {
    ModuleTypes imports;
    imports.is_root = self == 0;
    for (const auto& [item, owner] : owners) {
        if (owner == self) {
            continue;
        }
        const ProgramModule& module = program.modules[owner];
        imports.locations[item] = item_location(*module.source, *item);
        if (!module.typed || rank[owner] > rank[self]) {
            continue;
        }
        if (const auto found = module.typed->functions.find(item);
            found != module.typed->functions.end()) {
            FunctionInfo info = found->second;
            for (ParamSig& param : info.params) {
                respell(param.type, program, owners, self);
            }
            respell(info.result, program, owners, self);
            imports.functions.emplace(item, std::move(info));
        }
        if (const auto found = module.typed->members.find(item);
            found != module.typed->members.end()) {
            std::vector<std::optional<Type>> members = found->second;
            for (std::optional<Type>& member : members) {
                if (member) {
                    respell(*member, program, owners, self);
                }
            }
            imports.members.emplace(item, std::move(members));
        }
    }
    return imports;
}

// The modules check_loaded_program reuses (null: none). A reused module already
// holds the file, resolution, types and diagnostics of a complete earlier check,
// so no stage runs on it again.
using Reused = const std::vector<bool>*;

bool is_reused(Reused reused, std::size_t index) {
    return reused != nullptr && (*reused)[index];
}

// `modules` false: one file on its own (check_source), whose `use` lines are
// never followed; true: a module of a program (check_program). `context` marks
// the modules of the module graph cache whose verdict is cached: they are
// resolved and typed for their dependents but get no later stage (`stats` counts
// them apart from the modules checked in full).
void resolve_stage(Program& program, bool modules, Reused reused, Reused context,
                   CheckStats* stats) {
    for (const std::size_t index : program.order) {
        if (is_reused(reused, index)) {
            continue;
        }
        if (stats != nullptr) {
            ++(is_reused(context, index) ? stats->context : stats->checked);
        }
        ProgramModule& module = program.modules[index];
        DiagnosticSink sink;
        if (modules) {
            const ModuleContext module_context = context_of(program, index);
            module.resolved = std::make_unique<ResolvedProgram>(
                resolve_module(*module.source, *module.file, module_context, sink));
        } else {
            module.resolved =
                std::make_unique<ResolvedProgram>(resolve(*module.source, *module.file, sink));
        }
        append(module, sink);
    }
}

void type_stage(Program& program, CheckMode mode, const CheckOptions& options, bool modules,
                Reused reused) {
    const Owners owners = modules ? owners_of(program) : Owners{};
    std::vector<std::size_t> rank(program.modules.size(), program.modules.size());
    for (std::size_t position = 0; position < program.order.size(); ++position) {
        rank[program.order[position]] = position;
    }
    for (const std::size_t index : program.order) {
        if (is_reused(reused, index)) {
            continue;
        }
        ProgramModule& module = program.modules[index];
        DiagnosticSink sink;
        if (modules) {
            const ModuleTypes imports = imports_of(program, owners, index, rank);
            module.typed = std::make_unique<TypedProgram>(check_module_types(
                *module.source, *module.file, *module.resolved, imports, sink, options));
        } else {
            module.typed = std::make_unique<TypedProgram>(
                check_types(*module.source, *module.file, *module.resolved, sink, options));
        }
        if (mode == CheckMode::run && index == 0) {
            report_missing_entry(*module.file, *module.typed, sink);
        }
        append(module, sink);
    }
}

// Ownership, layout and holes: each over every module not reused, dependencies
// first, and only while no module has an error.
void late_stages(Program& program, CheckMode mode, Reused reused) {
    for (const std::size_t index : program.order) {
        if (is_reused(reused, index)) {
            continue;
        }
        ProgramModule& module = program.modules[index];
        DiagnosticSink sink;
        check_ownership(*module.source, *module.file, *module.resolved, *module.typed, sink);
        append(module, sink);
    }
    // Layout never causes a false error elsewhere, and running it first would
    // hide real errors, so it runs last.
    if (program.has_errors()) {
        return;
    }
    for (const std::size_t index : program.order) {
        if (is_reused(reused, index)) {
            continue;
        }
        ProgramModule& module = program.modules[index];
        DiagnosticSink sink;
        check_layout(*module.source, *module.file, sink);
        append(module, sink);
    }
    // Holes are tasks for `check` (AZ-H0001) and errors for `run` and `test`
    // (AZ-E0111); like layout they are reported for an otherwise clean program.
    if (program.has_errors()) {
        return;
    }
    for (const std::size_t index : program.order) {
        if (is_reused(reused, index)) {
            continue;
        }
        ProgramModule& module = program.modules[index];
        DiagnosticSink sink;
        if (mode == CheckMode::check) {
            report_holes(*module.resolved, *module.typed, sink, module.source);
        } else {
            refuse_holes(*module.resolved, *module.typed, sink);
        }
        append(module, sink);
    }
}

// Stage 1 (lex and parse, and loading) already ran. Every later stage runs over
// every module, dependencies first, and only when no module had an error. A
// `context` module gets the resolve and type stages only (see resolve_stage).
void run_stages(Program& program, CheckMode mode, const CheckOptions& options, bool modules,
                Reused reused = nullptr, Reused context = nullptr, CheckStats* stats = nullptr) {
    if (program.has_errors()) {
        return;
    }
    resolve_stage(program, modules, reused, context, stats);
    if (program.has_errors()) {
        return;
    }
    type_stage(program, mode, options, modules, reused);
    if (program.has_errors()) {
        return;
    }
    std::vector<bool> later(program.modules.size(), false);
    for (std::size_t index = 0; index < later.size(); ++index) {
        later[index] = is_reused(reused, index) || is_reused(context, index);
    }
    late_stages(program, mode, &later);
}

CheckResult check_one_file(const SourceFile& source, CheckMode mode, const CheckOptions& options) {
    Program program = single_file_program(source);
    run_stages(program, mode, options, false);
    ProgramModule& module = program.modules.front();
    CheckResult result;
    result.diagnostics = std::move(module.diagnostics);
    if (!result.has_errors()) {
        result.file = std::move(module.file);
        result.resolved = std::move(module.resolved);
        result.typed = std::move(module.typed);
    }
    return result;
}

}  // namespace

bool CheckResult::has_errors() const {
    return std::any_of(diagnostics.begin(), diagnostics.end(), [](const Diagnostic& diagnostic) {
        return diagnostic.severity == Severity::error;
    });
}

CheckResult check_source(const SourceFile& source, const CheckOptions& options) {
    return check_one_file(source, CheckMode::check, options);
}

CheckResult check_source_for_run(const SourceFile& source, const CheckOptions& options) {
    return check_one_file(source, CheckMode::run, options);
}

CheckResult check_source_for_test(const SourceFile& source, const CheckOptions& options) {
    return check_one_file(source, CheckMode::test, options);
}

Program check_program(const SourceFile& root, CheckMode mode, const CheckOptions& options) {
    Program program = load_program(root);
    run_stages(program, mode, options, true);
    return program;
}

void check_loaded_program(Program& program, CheckMode mode, const std::vector<bool>& reused,
                          const CheckOptions& options) {
    run_stages(program, mode, options, true, reused.size() == program.modules.size() ? &reused
                                                                                       : nullptr);
}

void check_program_cached(Program& program, CheckMode mode, const std::vector<bool>& context,
                          CheckStats& stats, const CheckOptions& options) {
    run_stages(program, mode, options, true, nullptr,
               context.size() == program.modules.size() ? &context : nullptr, &stats);
}

}  // namespace azri
