#include "azri/holes.hpp"

#include <cstdint>
#include <initializer_list>
#include <set>
#include <string>
#include <variant>
#include <vector>

#include "azri/skeleton.hpp"
#include "azri/source.hpp"

namespace azri {
namespace {

// The declared effects of the item that owns a hole, in canonical order. A test
// case may use io.stdout, io.stderr and io.fs (§5.3), never process or process.spawn.
std::vector<std::string> effect_names(const TypedProgram& typed, const ast::Item* owner) {
    EffectSet effects = 0;
    if (owner != nullptr && std::holds_alternative<ast::TestDecl>(owner->node)) {
        effects = static_cast<EffectSet>(static_cast<EffectSet>(Effect::io_stdout) |
                                         static_cast<EffectSet>(Effect::io_stderr) |
                                         static_cast<EffectSet>(Effect::io_fs));
    } else if (const auto found = typed.functions.find(owner); found != typed.functions.end()) {
        effects = found->second.effects;
    }
    std::vector<std::string> names;
    for (const Effect effect : {Effect::io_stdout, Effect::io_stderr, Effect::io_fs,
                                Effect::process, Effect::process_spawn}) {
        if ((effects & static_cast<EffectSet>(effect)) != 0) {
            names.push_back(effects_text(static_cast<EffectSet>(effect)));
        }
    }
    return names;
}

HoleFacts facts_of(const ResolvedProgram& resolved, const TypedProgram& typed,
                   const HoleSite& site) {
    HoleFacts facts;
    const Type* expected = typed.type_of(*site.expr);
    facts.expected = expected != nullptr ? type_text(*expected) : std::string("?");
    for (const std::uint32_t id : site.locals) {
        const Type* type = typed.local_type(id);
        facts.scope.emplace_back(resolved.locals[id].name,
                                 type != nullptr ? type_text(*type) : std::string("?"));
    }
    facts.effects = effect_names(typed, site.owner);
    return facts;
}

}  // namespace

void report_holes(const ResolvedProgram& resolved, const TypedProgram& typed, DiagnosticSink& sink,
                  const SourceFile* source) {
    // The structs and enums the file declares (`item` is null for a built-in such as
    // ExitCode), the same set `insert_skeleton` binds `Item` from.
    std::set<std::string> user_types;
    for (const auto& [name, binding] : resolved.types) {
        if (binding.item != nullptr &&
            (binding.kind == TypeKind::structure || binding.kind == TypeKind::enumeration)) {
            user_types.insert(name);
        }
    }
    for (const HoleSite& site : resolved.holes) {
        HoleFacts facts = facts_of(resolved, typed, site);
        // Only a hole that is the whole body of a `fn` can name templates, found by
        // the library matcher of `azri skeleton` (never a second implementation).
        if (source != nullptr && site.owner != nullptr) {
            if (const auto* fn = std::get_if<ast::FnDecl>(&site.owner->node)) {
                facts.templates = matching_templates(*source, *fn, user_types, embedded_templates());
            }
        }
        sink.report(hole_diagnostic(site.expr->span, facts));
    }
}

void refuse_holes(const ResolvedProgram& resolved, const TypedProgram& typed, DiagnosticSink& sink) {
    for (const HoleSite& site : resolved.holes) {
        const HoleFacts facts = facts_of(resolved, typed, site);
        sink.report(Diagnostic{"AZ-E0111", Severity::error,
                               "unfilled hole: expected " + facts.expected +
                                   "; `azri run` and `azri test` need a program without holes",
                               site.expr->span, {}, std::nullopt});
    }
}

}  // namespace azri
