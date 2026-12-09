#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "azri/resolve.hpp"

// Modules of a program (M1, Docs/specs/2026-12-08-azri-modules-m1.md §3, §4):
// the `pub` items of the used modules under their qualified names, visibility
// (AZ-E0208, AZ-E0211), the `use` lines (AZ-E0202, AZ-E0210) and the entry rule
// (AZ-E0212). None of it runs for a file checked on its own (resolve()).

namespace azri {

namespace {

std::optional<TypeKind> type_kind(const ast::Item& item) {
    if (std::holds_alternative<ast::StructDecl>(item.node)) {
        return TypeKind::structure;
    }
    if (std::holds_alternative<ast::EnumDecl>(item.node)) {
        return TypeKind::enumeration;
    }
    if (std::holds_alternative<ast::TypeDecl>(item.node)) {
        return TypeKind::semantic;
    }
    return std::nullopt;
}

}  // namespace

std::string item_location(const SourceFile& source, const ast::Item& item) {
    const ast::Identifier* name = detail::declared_name(item);
    const std::uint32_t offset = name != nullptr ? name->span.start : item.span.start;
    return source.path() + ":" + std::to_string(source.location(offset).line);
}

ResolvedProgram resolve_module(const SourceFile& source, const ast::File& file,
                               const ModuleContext& context, DiagnosticSink& sink) {
    detail::Resolver resolver(file, &source, sink, &context);
    return resolver.run();
}

namespace detail {

const ast::Identifier* declared_name(const ast::Item& item) {
    if (const auto* fn = std::get_if<ast::FnDecl>(&item.node)) {
        return &fn->name;
    }
    if (const auto* decl = std::get_if<ast::StructDecl>(&item.node)) {
        return &decl->name;
    }
    if (const auto* decl = std::get_if<ast::EnumDecl>(&item.node)) {
        return &decl->name;
    }
    if (const auto* decl = std::get_if<ast::TypeDecl>(&item.node)) {
        return &decl->name;
    }
    return nullptr;
}

// The `pub` items of every used module, as `M.name`. A second `use` of one
// module declares nothing new (it is AZ-E0202).
void Resolver::declare_imports() {
    for (const ModuleImport& import : context_->imports) {
        const std::string& module = import.use->module.name;
        for (const ast::Item& item : import.file->items) {
            const ast::Identifier* name = declared_name(item);
            if (!item.is_pub || name == nullptr) {
                continue;
            }
            const std::string qualified = module + "." + name->name;
            if (const std::optional<TypeKind> kind = type_kind(item)) {
                result_.types.emplace(qualified, TypeBinding{*kind, qualified, &item});
            } else {
                result_.functions.emplace(
                    qualified, ValueBinding{ValueKind::function, qualified, &item, no_index});
            }
        }
    }
}

// AZ-E0202 for the `use` lines and the types named like a used module; in a
// module other than the root, AZ-E0212 and the `pub` signatures (AZ-E0211).
void Resolver::check_module_rules() {
    std::map<std::string, Span, std::less<>> used;
    for (const ast::UseDecl& use : file_.uses) {
        const auto [entry, inserted] = used.emplace(use.module.name, use.module.span);
        if (!inserted) {
            report_duplicate(use.module.name, use.module.span, entry->second, "`use` of module");
        }
    }
    for (const ast::Item& item : file_.items) {
        const ast::Identifier* name = declared_name(item);
        if (name != nullptr && type_kind(item).has_value()) {
            if (const auto module = used.find(name->name); module != used.end()) {
                error("AZ-E0202",
                      "type `" + name->name + "` is named like the used module `" + name->name + "`",
                      name->span, std::nullopt, {Note{"module used here", module->second}});
            }
        }
        if (context_->is_root) {
            continue;
        }
        if (const auto* entry = std::get_if<ast::EntryDecl>(&item.node)) {
            error("AZ-E0212", "`entry main` in a module other than the root of the program",
                  entry->header_span);
        } else if (item.is_pub) {
            check_pub_signature(item);
        }
    }
}

void Resolver::check_pub_signature(const ast::Item& item) {
    if (const auto* fn = std::get_if<ast::FnDecl>(&item.node)) {
        for (const ast::Param& param : fn->params) {
            check_pub_type(param.type, item);
        }
        check_pub_type(fn->return_type, item);
    } else if (const auto* structure = std::get_if<ast::StructDecl>(&item.node)) {
        for (const ast::FieldDecl& field : structure->fields) {
            check_pub_type(field.type, item);
        }
    } else if (const auto* enumeration = std::get_if<ast::EnumDecl>(&item.node)) {
        for (const ast::VariantDecl& variant : enumeration->variants) {
            if (variant.payload) {
                check_pub_type(*variant.payload, item);
            }
        }
    } else if (const auto* semantic = std::get_if<ast::TypeDecl>(&item.node)) {
        check_pub_type(semantic->base, item);
    }
}

// AZ-E0211: a type of this module without `pub` named where another module can
// see it. The message gives the private type's `file:line` (D10).
void Resolver::check_pub_type(const ast::TypeExpr& type, const ast::Item& owner) {
    const auto found = result_.types.find(type.name.name);
    if (found != result_.types.end() && found->second.item != nullptr &&
        !found->second.item->is_pub) {
        const ast::Item& target = *found->second.item;
        const ast::Identifier* owner_name = declared_name(owner);
        const ast::Identifier* target_name = declared_name(target);
        std::string message = "`pub` item `" +
                              (owner_name != nullptr ? owner_name->name : std::string()) +
                              "` names the private type `" + type.name.name + "`";
        if (source_ != nullptr) {
            message += ", declared at " + item_location(*source_, target);
        }
        error("AZ-E0211", std::move(message), type.name.span, std::nullopt,
              {Note{"private type declared here",
                    target_name != nullptr ? target_name->span : target.span}});
    }
    for (const ast::TypeExpr& argument : type.args) {
        check_pub_type(argument, owner);
    }
}

// AZ-E0210: a `use` line whose module no qualified name of the file names. The
// fix deletes the line; the only `use` line also takes the blank line after it,
// so the file keeps its layout (L2).
void Resolver::report_unused_uses() {
    std::set<std::string, std::less<>> reported;
    for (const ast::UseDecl& use : file_.uses) {
        const std::string& module = use.module.name;
        if (named_modules_.count(module) != 0 || !reported.insert(module).second) {
            continue;
        }
        std::optional<Fix> fix;
        if (source_ != nullptr) {
            const std::string_view text = source_->text();
            std::uint32_t end = use.span.end;
            if (end < text.size() && text[end] == '\n') {
                ++end;
            }
            if (file_.uses.size() == 1 && end < text.size() && text[end] == '\n') {
                ++end;
            }
            fix = Fix{"delete the line", {TextEdit{Span{use.span.start, end}, ""}}};
        }
        error("AZ-E0210",
              "unused `use " + module + "`: no name of this file is qualified with `" + module +
                  ".`",
              use.span, std::move(fix));
    }
}

const ModuleImport* Resolver::find_import(std::string_view module) const {
    if (context_ == nullptr) {
        return nullptr;
    }
    for (const ModuleImport& import : context_->imports) {
        if (import.use->module.name == module) {
            return &import;
        }
    }
    return nullptr;
}

// AZ-E0208: `M.x` where the used module `M` declares `x` without `pub`. The
// message gives the definition's `file:line` (D10). False when `M` declares no
// such item.
bool Resolver::report_private(const ast::Identifier& name, bool as_type) {
    const std::string_view spelled = name.name;
    const std::size_t dot = spelled.find('.');
    if (dot == std::string_view::npos) {
        return false;
    }
    const ModuleImport* import = find_import(spelled.substr(0, dot));
    if (import == nullptr) {
        return false;
    }
    const std::string_view member = spelled.substr(dot + 1);
    for (const ast::Item& item : import->file->items) {
        const ast::Identifier* declared = declared_name(item);
        if (declared == nullptr || declared->name != member || item.is_pub ||
            type_kind(item).has_value() != as_type) {
            continue;
        }
        error("AZ-E0208",
              "`" + name.name + "` is not `pub`: module `" + import->use->module.name +
                  "` keeps `" + declared->name + "` private; it is declared at " +
                  item_location(*import->source, item),
              name.span);
        return true;
    }
    return false;
}

// `M.x` that resolves to nothing: AZ-E0208 when `x` is private to `M`, else
// AZ-E0201 with the single `pub` item of `M` within edit distance 2.
void Resolver::report_qualified(const ast::Identifier& name, bool as_type) {
    if (report_private(name, as_type)) {
        return;
    }
    error("AZ-E0201", "unresolved name `" + name.name + "`", name.span,
          qualified_fix(name, as_type));
}

// The fix of `M.x` that names nothing of `M`: the single `pub` item of `M` (a
// type when `as_type`, else a function) within edit distance 2.
std::optional<Fix> Resolver::qualified_fix(const ast::Identifier& name, bool as_type) const {
    const std::string prefix = name.name.substr(0, name.name.find('.') + 1);
    Candidates names;
    if (as_type) {
        for (const auto& entry : result_.types) {
            if (entry.first.starts_with(prefix)) {
                add_plain(names, entry.first);
            }
        }
    } else {
        for (const auto& entry : result_.functions) {
            if (entry.first.starts_with(prefix)) {
                add_plain(names, entry.first);
            }
        }
    }
    if (const auto candidate = single_candidate(name.name, names)) {
        return replace_fix(name.span, name.name, *candidate);
    }
    return std::nullopt;
}

// The fix of an unqualified name that exactly one used module declares `pub`:
// write `M.` before it.
std::optional<Fix> Resolver::qualify_fix(const ast::Identifier& name, bool as_type) const {
    if (context_ == nullptr) {
        return std::nullopt;
    }
    std::set<std::string, std::less<>> modules;
    for (const ModuleImport& import : context_->imports) {
        for (const ast::Item& item : import.file->items) {
            const ast::Identifier* declared = declared_name(item);
            if (item.is_pub && declared != nullptr && declared->name == name.name &&
                type_kind(item).has_value() == as_type) {
                modules.insert(import.use->module.name);
            }
        }
    }
    if (modules.size() != 1) {
        return std::nullopt;
    }
    const std::string& module = *modules.begin();
    return Fix{"qualify as `" + module + "." + name.name + "`",
               {TextEdit{Span{name.span.start, name.span.start}, module + "."}}};
}

}  // namespace detail

}  // namespace azri
