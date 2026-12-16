#include "azri/typecheck.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#include "azri/typecheck_internal.hpp"

// Items, effects (reference §5.3), contracts (§5.4), entry, tests and policy
// limits (§5.7). The bodies are typed first; the effect and reachability
// passes then run over the recorded call sites.

namespace azri {
namespace {

constexpr std::array<Effect, 5> canonical_effects{Effect::io_stdout, Effect::io_stderr,
                                                  Effect::io_fs, Effect::process,
                                                  Effect::process_spawn};

constexpr std::size_t max_lines = 800;
constexpr std::size_t max_statements = 80;

const ast::Clauses* clauses_of(const ast::Item& item) {
    if (const auto* fn = std::get_if<ast::FnDecl>(&item.node)) {
        return &fn->clauses;
    }
    if (const auto* entry = std::get_if<ast::EntryDecl>(&item.node)) {
        return &entry->clauses;
    }
    return nullptr;
}

Span list_span(const ast::EffectsClause& clause) {
    return Span{clause.effects.front().span.start, clause.effects.back().span.end};
}

}  // namespace

TypedProgram check_types(const ast::File& file, const ResolvedProgram& program,
                         DiagnosticSink& sink) {
    typecheck_detail::Checker checker(file, program, nullptr, sink);
    return checker.run();
}

TypedProgram check_types(const SourceFile& source, const ast::File& file,
                         const ResolvedProgram& program, DiagnosticSink& sink) {
    typecheck_detail::Checker checker(file, program, &source, sink);
    return checker.run();
}

TypedProgram check_module_types(const SourceFile& source, const ast::File& file,
                                const ResolvedProgram& program, const ModuleTypes& imports,
                                DiagnosticSink& sink) {
    typecheck_detail::Checker checker(file, program, &source, sink, &imports);
    return checker.run();
}

void report_missing_entry(const ast::File& file, const TypedProgram& typed, DiagnosticSink& sink) {
    if (typed.entry != nullptr) {
        return;
    }
    sink.report(Diagnostic{"AZ-E0701", Severity::error,
                           "no `entry main` for `run`, or more than one entry: the file has none",
                           file.module_span, {}, std::nullopt});
}

// STD-3: `ProcessResult` is a built-in struct with no declaring item, so its fields are
// registered here rather than in TypedProgram::members.
std::vector<ParamSig> process_result_fields() {
    using typecheck_detail::make_type;
    using typecheck_detail::option_of;
    std::vector<ParamSig> fields;
    fields.push_back(ParamSig{"exit_code", option_of(make_type(TypeTag::int64))});
    fields.push_back(ParamSig{"signal", option_of(make_type(TypeTag::int64))});
    fields.push_back(ParamSig{"stdout", make_type(TypeTag::bytes)});
    fields.push_back(ParamSig{"stderr", make_type(TypeTag::bytes)});
    return fields;
}

namespace typecheck_detail {

Checker::Checker(const ast::File& file, const ResolvedProgram& program, const SourceFile* source,
                 DiagnosticSink& sink, const ModuleTypes* imports)
    : file_(file),
      program_(program),
      source_(source),
      sink_(sink),
      error_(error_type()),
      imports_(imports) {}

// The items of the used modules (M1) are known before this module's own.
TypedProgram Checker::run() {
    out_.local_types.assign(program_.locals.size(), error_);
    if (imports_ != nullptr) {
        out_.functions.insert(imports_->functions.begin(), imports_->functions.end());
        out_.members.insert(imports_->members.begin(), imports_->members.end());
    }
    declare_types();
    for (const ast::Item& item : file_.items) {
        if (const auto* fn = std::get_if<ast::FnDecl>(&item.node)) {
            declare_function(item, fn->params, fn->return_type, fn->clauses);
        } else if (const auto* entry = std::get_if<ast::EntryDecl>(&item.node)) {
            declare_function(item, {}, entry->return_type, entry->clauses);
        }
    }
    for (const ast::Item& item : file_.items) {
        if (const auto* fn = std::get_if<ast::FnDecl>(&item.node)) {
            check_callable(item, fn->params, fn->clauses, fn->body, fn->name);
        } else if (const auto* entry = std::get_if<ast::EntryDecl>(&item.node)) {
            check_callable(item, {}, entry->clauses, entry->body, entry->name);
        } else if (const auto* test = std::get_if<ast::TestDecl>(&item.node)) {
            check_test(item, *test);
        }
    }
    compute_effects();
    for (const ast::Item& item : file_.items) {
        if (const auto* fn = std::get_if<ast::FnDecl>(&item.node)) {
            check_effects(item, fn->clauses, fn->body, fn->header_span);
        } else if (const auto* entry = std::get_if<ast::EntryDecl>(&item.node)) {
            check_effects(item, entry->clauses, entry->body, entry->header_span);
        }
    }
    check_test_effects();
    check_contract_calls();
    check_entries();
    check_file_length();
    check_reachability();
    return std::move(out_);
}

// ---------------------------------------------------------------------------
// Declarations: member types of user types, function signatures.

void Checker::declare_types() {
    const auto optional_type = [this](const ast::TypeExpr& type_expr) -> std::optional<Type> {
        Type type = resolve_type(type_expr);
        if (is_error(type)) {
            return std::nullopt;
        }
        return type;
    };
    for (const ast::Item& item : file_.items) {
        std::vector<std::optional<Type>> members;
        if (const auto* structure = std::get_if<ast::StructDecl>(&item.node)) {
            for (const ast::FieldDecl& field : structure->fields) {
                members.push_back(optional_type(field.type));
            }
        } else if (const auto* enumeration = std::get_if<ast::EnumDecl>(&item.node)) {
            for (const ast::VariantDecl& variant : enumeration->variants) {
                members.push_back(variant.payload ? optional_type(*variant.payload) : std::nullopt);
            }
        } else if (const auto* semantic = std::get_if<ast::TypeDecl>(&item.node)) {
            members.push_back(optional_type(semantic->base));
        } else {
            continue;
        }
        out_.members[&item] = std::move(members);
    }
}

void Checker::declare_function(const ast::Item& item, const std::vector<ast::Param>& params,
                               const ast::TypeExpr& return_type, const ast::Clauses& clauses) {
    FunctionInfo info;
    for (const ast::Param& param : params) {
        info.params.push_back(ParamSig{param.name.name, resolve_type(param.type)});
    }
    info.result = resolve_type(return_type);
    info.effects = declared_effects(clauses);
    out_.functions[&item] = std::move(info);
}

// ---------------------------------------------------------------------------
// Bodies.

void Checker::check_callable(const ast::Item& item, const std::vector<ast::Param>& params,
                             const ast::Clauses& clauses, const ast::Block& body,
                             const ast::Identifier& name) {
    const FunctionInfo info = out_.functions[&item];
    item_ = &item;
    test_case_ = nullptr;
    return_type_ = info.result;
    for (std::size_t i = 0; i < params.size() && i < info.params.size(); ++i) {
        set_local(&params[i], info.params[i].type);
    }
    if (clauses.effects) {
        check_effect_clause(*clauses.effects);
    }
    context_ = CallContext::contract;
    for (const ast::ContractClause& clause : clauses.requires_clauses) {
        condition(clause.condition);
    }
    in_ensures_ = true;
    for (const ast::ContractClause& clause : clauses.ensures_clauses) {
        condition(clause.condition);
    }
    in_ensures_ = false;
    context_ = CallContext::body;
    block(body);
    if (!is_error(info.result) && info.result.tag != TypeTag::unit && !list_returns(body.stmts)) {
        report("AZ-E0312", "non-`Unit` function can finish without `return`: `" + name.name + "`",
               name.span);
    }
    check_statement_limit(body.stmts, name.span, "`" + name.name + "`");
    item_ = nullptr;
    return_type_.reset();
}

// §5.7: the target is a declared function (AZ-E0206); at least one case, and
// an `expect` in every case (AZ-E0703).
void Checker::check_test(const ast::Item& item, const ast::TestDecl& decl) {
    item_ = &item;
    return_type_.reset();
    context_ = CallContext::test_case;
    if (program_.test_target(item) == nullptr) {
        report("AZ-E0206", "test target is not a declared function: `" + decl.target.name + "`",
               decl.target.span);
    }
    if (decl.cases.empty()) {
        report("AZ-E0703", "test block without a case: `" + decl.target.name + "`",
               decl.target.span);
    }
    for (const ast::TestCase& test_case : decl.cases) {
        test_case_ = &test_case;
        stmt_list(test_case.body);
        const std::string label = source_ != nullptr ? " " + text_of(test_case.label) : "";
        if (!contains_expect(test_case.body)) {
            report("AZ-E0703", "case without `expect`:" + label, test_case.label);
        }
        check_statement_limit(test_case.body, test_case.label, "case" + label);
    }
    test_case_ = nullptr;
    context_ = CallContext::body;
    item_ = nullptr;
}

void Checker::check_statement_limit(const std::vector<ast::StmtPtr>& stmts, Span span,
                                    const std::string& what) {
    const std::size_t count = count_stmts(stmts);
    if (count > max_statements) {
        report("AZ-E0705",
               "function or case body with more than 80 statements: " + what + " has " +
                   std::to_string(count),
               span);
    }
}

// ---------------------------------------------------------------------------
// §5.7 entry and file limits.

void Checker::check_entries() {
    const ast::Item* first = nullptr;
    for (const ast::Item& item : file_.items) {
        const auto* entry = std::get_if<ast::EntryDecl>(&item.node);
        if (entry == nullptr) {
            continue;
        }
        if (first == nullptr) {
            first = &item;
            out_.entry = &item;
            continue;
        }
        const auto* first_entry = std::get_if<ast::EntryDecl>(&first->node);
        report("AZ-E0701", "no `entry main` for `run`, or more than one entry: a second entry",
               entry->header_span, std::nullopt,
               {Note{"first entry here", first_entry->header_span}});
    }
}

void Checker::check_file_length() {
    if (source_ == nullptr) {
        return;
    }
    const std::string_view text = source_->text();
    std::size_t lines = 0;
    std::size_t excess_start = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\n') {
            ++lines;
            if (lines == max_lines) {
                excess_start = i + 1;
            }
        }
    }
    if (!text.empty() && text.back() != '\n') {
        ++lines;
    }
    if (lines > max_lines) {
        report("AZ-E0704", "file longer than 800 lines: " + std::to_string(lines) + " lines",
               Span{static_cast<std::uint32_t>(excess_start),
                    static_cast<std::uint32_t>(text.size())});
    }
}

// ---------------------------------------------------------------------------
// Effects (§5.3) and contracts (§5.4).

EffectSet Checker::declared_effects(const ast::Clauses& clauses) {
    EffectSet out = 0;
    if (!clauses.effects) {
        return out;
    }
    for (const ast::EffectRef& ref : clauses.effects->effects) {
        if (const std::optional<Effect> effect = parse_effect(ref.name)) {
            out = static_cast<EffectSet>(out | static_cast<EffectSet>(*effect));
        }
    }
    return out;
}

EffectSet Checker::site_effects(const CallSite& site) const {
    if (site.callee == nullptr) {
        return site.builtin_effects;
    }
    const auto found = out_.functions.find(site.callee);
    return found == out_.functions.end() ? EffectSet{0} : found->second.effects;
}

// AZ-E0503: unknown names, duplicates, `none` combined, non-canonical order.
// Every fix writes the valid effects once, in canonical order.
void Checker::check_effect_clause(const ast::EffectsClause& clause) {
    if (clause.effects.empty()) {
        return;
    }
    std::vector<std::pair<Span, std::string>> problems;
    EffectSet seen = 0;
    bool canonical = true;
    for (const ast::EffectRef& ref : clause.effects) {
        if (ref.name == "none") {
            if (clause.effects.size() > 1) {
                problems.emplace_back(ref.span, "`none` combined with another effect");
            }
            continue;
        }
        const std::optional<Effect> effect = parse_effect(ref.name);
        if (!effect) {
            problems.emplace_back(ref.span, "unknown effect `" + ref.name + "`");
            continue;
        }
        const auto flag = static_cast<EffectSet>(*effect);
        if ((seen & flag) != 0) {
            problems.emplace_back(ref.span, "duplicate effect `" + ref.name + "`");
            continue;
        }
        canonical = canonical && seen < flag;
        seen = static_cast<EffectSet>(seen | flag);
    }
    const std::string written = effects_text(seen);
    const Fix fix{"write `" + written + "`", {TextEdit{list_span(clause), written}}};
    for (const auto& [span, message] : problems) {
        report("AZ-E0503", message, span, fix);
    }
    if (!canonical) {
        report("AZ-E0503", "non-canonical effect order: write `" + written + "`",
               list_span(clause), fix);
    }
}

// A missing clause's set is computed from the body: the union over its calls,
// iterated to a fixed point for calls between such functions.
void Checker::compute_effects() {
    bool changed = true;
    while (changed) {
        changed = false;
        for (const ast::Item& item : file_.items) {
            const ast::Clauses* clauses = clauses_of(item);
            const auto info = out_.functions.find(&item);
            if (clauses == nullptr || clauses->effects || info == out_.functions.end()) {
                continue;
            }
            EffectSet computed = info->second.effects;
            for (const CallSite& site : sites_) {
                if (site.caller == &item && site.context == CallContext::body && !site.converter) {
                    computed = static_cast<EffectSet>(computed | site_effects(site));
                }
            }
            if (computed != info->second.effects) {
                info->second.effects = computed;
                changed = true;
            }
        }
    }
    for (const CallSite& site : sites_) {
        if (site.callee == nullptr || site.converter) {
            continue;
        }
        if (const auto call = out_.calls.find(site.expr); call != out_.calls.end()) {
            call->second.effects = site_effects(site);
        }
    }
}

// AZ-E0102 (fix: the computed set), AZ-E0501 (once per effect, at its first
// use; fix: add it in canonical order) and AZ-E0502 (fix: remove it).
void Checker::check_effects(const ast::Item& item, const ast::Clauses& clauses,
                            const ast::Block& body, Span header) {
    const auto info = out_.functions.find(&item);
    if (info == out_.functions.end()) {
        return;
    }
    if (!clauses.effects) {
        const std::string computed = effects_text(info->second.effects);
        report("AZ-E0102", "missing `effects:` clause", header,
               insertion_fix("insert `effects: " + computed + "`",
                             {{body.span.start, "effects: " + computed + "\n"}}));
        return;
    }
    const ast::EffectsClause& clause = *clauses.effects;
    if (clause.effects.empty()) {
        return;
    }
    const Span list = list_span(clause);
    const EffectSet declared = declared_effects(clauses);
    EffectSet used = 0;
    for (const Effect effect : canonical_effects) {
        const auto flag = static_cast<EffectSet>(effect);
        const CallSite* first = nullptr;
        for (const CallSite& site : sites_) {
            if (site.caller == &item && site.context == CallContext::body && !site.converter &&
                (site_effects(site) & flag) != 0) {
                first = &site;
                break;
            }
        }
        if (first == nullptr) {
            continue;
        }
        used = static_cast<EffectSet>(used | flag);
        if ((declared & flag) == 0) {
            const std::string name = effects_text(flag);
            report("AZ-E0501", "undeclared effect " + name + " (" + first->name + ")", first->span,
                   Fix{"declare " + name,
                       {TextEdit{list, effects_text(static_cast<EffectSet>(declared | flag))}}},
                   {Note{"effects declared here", list}});
        }
    }
    // §5.3: a hole may still use any declared effect, so none counts as unused
    // while the function has one (a hole itself adds no effect).
    const bool has_hole = std::any_of(program_.holes.begin(), program_.holes.end(),
                                      [&item](const HoleSite& site) { return site.owner == &item; });
    for (const Effect effect : canonical_effects) {
        const auto flag = static_cast<EffectSet>(effect);
        if ((declared & flag) == 0 || (used & flag) != 0 || has_hole) {
            continue;
        }
        const std::string name = effects_text(flag);
        Span at = list;
        for (const ast::EffectRef& ref : clause.effects) {
            if (ref.name == name) {
                at = ref.span;
                break;
            }
        }
        const auto rest = static_cast<EffectSet>(declared & ~flag);
        report("AZ-E0502", "effect declared but not used: " + name, at,
               Fix{rest == 0 ? std::string("write `none`") : "remove " + name,
                   {TextEdit{list, effects_text(rest)}}});
    }
}

// §5.3: a test case may use io.stdout, io.stderr and io.fs, never process or
// process.spawn (STD-3).
void Checker::check_test_effects() {
    constexpr auto allowed = static_cast<EffectSet>(
        static_cast<EffectSet>(Effect::io_stdout) | static_cast<EffectSet>(Effect::io_stderr) |
        static_cast<EffectSet>(Effect::io_fs));
    std::map<const ast::TestCase*, EffectSet> reported;
    for (const CallSite& site : sites_) {
        if (site.context != CallContext::test_case || site.converter) {
            continue;
        }
        EffectSet& done = reported[site.test_case];
        const auto bad = static_cast<EffectSet>(site_effects(site) & ~allowed & ~done);
        for (const Effect effect : canonical_effects) {
            const auto flag = static_cast<EffectSet>(effect);
            if ((bad & flag) != 0) {
                report("AZ-E0501",
                       "undeclared effect " + effects_text(flag) + " (" + site.name + ")",
                       site.span);
            }
        }
        done = static_cast<EffectSet>(done | bad);
    }
}

// §5.4: contracts call only functions and built-ins with effects `none`.
void Checker::check_contract_calls() {
    for (const CallSite& site : sites_) {
        if (site.context != CallContext::contract || site.converter) {
            continue;
        }
        const EffectSet effects = site_effects(site);
        if (effects != 0) {
            report("AZ-E0504",
                   "contract calls a function that has effects: `" + site.name + "` has " +
                       effects_text(effects),
                   site.span);
        }
    }
}

// ---------------------------------------------------------------------------
// AZ-W0001: functions reachable neither from `entry` nor from a test.

void Checker::check_reachability() {
    std::unordered_set<const ast::Item*> reachable;
    std::vector<const ast::Item*> work;
    const auto reach = [&](const ast::Item* callee) {
        if (callee != nullptr && reachable.insert(callee).second) {
            work.push_back(callee);
        }
    };
    for (const CallSite& site : sites_) {
        if (site.caller != nullptr && (std::holds_alternative<ast::EntryDecl>(site.caller->node) ||
                                       std::holds_alternative<ast::TestDecl>(site.caller->node))) {
            reach(site.callee);
        }
    }
    // A used module (M1): its `pub` functions are reached from the modules that use it.
    if (imports_ != nullptr && !imports_->is_root) {
        for (const ast::Item& item : file_.items) {
            if (item.is_pub && std::holds_alternative<ast::FnDecl>(item.node)) {
                reach(&item);
            }
        }
    }
    while (!work.empty()) {
        const ast::Item* item = work.back();
        work.pop_back();
        for (const CallSite& site : sites_) {
            if (site.caller == item) {
                reach(site.callee);
            }
        }
    }
    for (const ast::Item& item : file_.items) {
        const auto* fn = std::get_if<ast::FnDecl>(&item.node);
        if (fn == nullptr || reachable.count(&item) != 0) {
            continue;
        }
        report("AZ-W0001", "function unreachable from `entry` and tests: `" + fn->name.name + "`",
               fn->name.span, delete_item_fix(item), {}, Severity::warning);
    }
}

// Deleting the item is offered only when nothing else refers to it, so the fix
// leaves no unresolved name behind.
std::optional<Fix> Checker::delete_item_fix(const ast::Item& item) const {
    for (const CallSite& site : sites_) {
        if (site.callee == &item && site.caller != &item) {
            return std::nullopt;
        }
    }
    for (const auto& [test, target] : program_.test_targets) {
        if (target == &item) {
            return std::nullopt;
        }
    }
    const std::vector<ast::Item>& items = file_.items;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (&items[i] != &item) {
            continue;
        }
        if (i + 1 < items.size()) {
            return Fix{"delete the item", {TextEdit{Span{item.span.start, items[i + 1].span.start}, ""}}};
        }
        const std::uint32_t before = i > 0 ? items[i - 1].span.end : file_.module_span.end;
        return Fix{"delete the item", {TextEdit{Span{before, item.span.end}, ""}}};
    }
    return std::nullopt;
}

}  // namespace typecheck_detail
}  // namespace azri
