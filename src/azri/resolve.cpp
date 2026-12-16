#include "azri/resolve.hpp"

#include <algorithm>
#include <array>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

// Declarations, items and naming shapes of the resolver (reference §5.1); the
// bodies of functions and tests are in resolve_scope.cpp.

namespace azri {
namespace {

constexpr std::array<std::string_view, 21> builtin_type_names{
    "Int32", "Int64", "UInt64", "Int256", "UInt256", "Float64",  "Bool",    "String",
    "Unit",  "Option", "Result", "List",  "Own",     "Shared",   "Ref",     "Mut",
    "ExitCode", "IoError", "Dictionary", "Bytes", "ProcessResult"};

constexpr std::array<std::string_view, 3> reserved_type_names{"Weak", "Raw", "Mutex"};

constexpr std::array<std::string_view, 4> constructor_names{"Some", "None", "Ok", "Error"};

constexpr std::array<std::string_view, 38> builtin_functions{
    "checked_add",   "checked_sub",    "checked_mul",     "checked_div",
    "checked_rem",   "checked_neg",    "wrapping_add",    "wrapping_sub",
    "wrapping_mul",  "wrapping_neg",   "print",           "print_error",
    "read_text_file", "write_text_file", "args",          "panic",
    "is_ascii_digit", "is_ascii_letter", "is_ascii_space", "exit",
    "read_stdin",    "from_code_point", "env_var",        "now_unix_millis",
    "monotonic_nanos", "file_exists",  "remove_file",     "rename_file",
    "append_text_file", "create_dir",  "list_dir",        "read_file_bytes",
    "write_file_bytes", "append_file_bytes", "read_stdin_bytes", "write_stdout",
    "write_stderr",  "run_process"};

// The 24 keywords of §1.3 besides `hole` (a reserved word here). The contextual
// words `entry`, `test`, `case`, `expect` and `semantic` are valid names (§1.3).
constexpr std::array<std::string_view, 24> keywords{
    "module", "fn",     "struct", "enum",     "type",    "let",     "mut",   "ref",
    "move",   "if",     "else",   "while",    "for",     "in",      "match", "return",
    "try",    "requires", "ensures", "effects", "true",  "false",   "pub",   "use"};

constexpr std::array<std::string_view, 15> reserved_words{
    "break", "continue", "loop",  "hole",   "unsafe", "interface", "impl",   "async", "await",
    "as",    "import",   "self",  "const",  "static", "where"};

struct BuiltinVariantRow {
    std::string_view enum_name;
    std::string_view name;
    bool payload;
};

constexpr std::array<BuiltinVariantRow, 10> builtin_variant_rows{{
    {"ExitCode", "Success", false},
    {"ExitCode", "Failure", false},
    {"IoError", "NotFound", false},
    {"IoError", "PermissionDenied", false},
    {"IoError", "InvalidUtf8", false},
    {"IoError", "Other", false},
    {"Option", "Some", true},
    {"Option", "None", false},
    {"Result", "Ok", true},
    {"Result", "Error", true},
}};

template <typename Array>
bool contains(const Array& array, std::string_view name) {
    return std::find(array.begin(), array.end(), name) != array.end();
}

template <typename Map, typename Key>
const typename Map::mapped_type* find_in(const Map& map, const Key& key) {
    const auto found = map.find(key);
    return found == map.end() ? nullptr : &found->second;
}

const Local* local_at(const ResolvedProgram& program, const void* node) {
    const auto found = program.declared_locals.find(node);
    return found == program.declared_locals.end() ? nullptr : &program.locals[found->second];
}

// `result` is no keyword, yet no rename fix may produce it: only locals and
// fields may carry that name (§1.3).
bool is_keyword_or_reserved(std::string_view word) {
    return contains(keywords, word) || contains(reserved_words, word) || word == "result";
}

bool is_lower(char c) { return c >= 'a' && c <= 'z'; }
bool is_upper(char c) { return c >= 'A' && c <= 'Z'; }
bool is_digit(char c) { return c >= '0' && c <= '9'; }

// §1.2: TypeName = [A-Z][A-Za-z0-9]*.
bool is_type_shape(std::string_view text) {
    if (text.empty() || !is_upper(text[0])) {
        return false;
    }
    return std::all_of(text.begin(), text.end(),
                       [](char c) { return is_lower(c) || is_upper(c) || is_digit(c); });
}

// §1.2: ValueName = [a-z][a-z0-9_]*.
bool is_value_shape(std::string_view text) {
    if (text.empty() || !is_lower(text[0])) {
        return false;
    }
    return std::all_of(text.begin(), text.end(),
                       [](char c) { return is_lower(c) || is_digit(c) || c == '_'; });
}

// `myValue` and `My_Value` become `my_value`; leading underscores are dropped.
std::string to_value_shape(std::string_view text) {
    std::string out;
    for (const char c : text) {
        if (is_upper(c)) {
            if (!out.empty() && out.back() != '_') {
                out.push_back('_');
            }
            out.push_back(static_cast<char>(c - 'A' + 'a'));
        } else if (c == '_') {
            if (!out.empty()) {
                out.push_back('_');
            }
        } else {
            out.push_back(c);
        }
    }
    return out;
}

// `my_type` and `My_Type` become `MyType`.
std::string to_type_shape(std::string_view text) {
    std::string out;
    bool upper_next = true;
    for (const char c : text) {
        if (c == '_') {
            upper_next = true;
            continue;
        }
        out.push_back(upper_next && is_lower(c) ? static_cast<char>(c - 'a' + 'A') : c);
        upper_next = false;
    }
    return out;
}

std::size_t edit_distance(std::string_view a, std::string_view b) {
    std::vector<std::size_t> row(b.size() + 1);
    for (std::size_t j = 0; j <= b.size(); ++j) {
        row[j] = j;
    }
    for (std::size_t i = 1; i <= a.size(); ++i) {
        std::size_t diagonal = row[0];
        row[0] = i;
        for (std::size_t j = 1; j <= b.size(); ++j) {
            const std::size_t above = row[j];
            const std::size_t cost = a[i - 1] == b[j - 1] ? 0 : 1;
            row[j] = std::min({row[j] + 1, row[j - 1] + 1, diagonal + cost});
            diagonal = above;
        }
    }
    return row[b.size()];
}

Span item_name_span(const ast::Item& item) {
    if (const auto* fn = std::get_if<ast::FnDecl>(&item.node)) {
        return fn->name.span;
    }
    if (const auto* decl = std::get_if<ast::StructDecl>(&item.node)) {
        return decl->name.span;
    }
    if (const auto* decl = std::get_if<ast::EnumDecl>(&item.node)) {
        return decl->name.span;
    }
    if (const auto* decl = std::get_if<ast::TypeDecl>(&item.node)) {
        return decl->name.span;
    }
    return item.span;
}

}  // namespace

// ---------------------------------------------------------------------------
// Built-in names.

bool is_builtin_function(std::string_view name) { return contains(builtin_functions, name); }

std::span<const std::string_view> builtin_function_names() {
    return std::span<const std::string_view>(builtin_functions);
}

namespace detail {

bool is_reserved_type_name(std::string_view name) {
    return contains(builtin_type_names, name) || contains(reserved_type_names, name) ||
           contains(constructor_names, name);
}

std::optional<VariantBinding> builtin_variant(std::string_view enum_name, std::string_view name) {
    std::uint32_t index = 0;
    for (const BuiltinVariantRow& row : builtin_variant_rows) {
        if (row.enum_name != enum_name) {
            continue;
        }
        if (row.name == name) {
            return VariantBinding{std::string(row.enum_name), std::string(row.name), nullptr,
                                  nullptr, index, row.payload};
        }
        ++index;
    }
    return std::nullopt;
}

std::optional<VariantBinding> builtin_constructor(std::string_view name) {
    if (std::optional<VariantBinding> option = builtin_variant("Option", name)) {
        return option;
    }
    return builtin_variant("Result", name);
}

std::vector<std::string> builtin_variant_names(std::string_view enum_name) {
    std::vector<std::string> names;
    for (const BuiltinVariantRow& row : builtin_variant_rows) {
        if (row.enum_name == enum_name) {
            names.emplace_back(row.name);
        }
    }
    return names;
}

void add_plain(Candidates& candidates, const std::string& name) {
    candidates.emplace_back(name, name);
}

// The one replacement whose key is within edit distance 2 (and not equal);
// none when there is no such key or when the matches disagree (§5.1).
std::optional<std::string> single_candidate(std::string_view name, const Candidates& candidates) {
    std::set<std::string> matches;
    for (const auto& [key, replacement] : candidates) {
        const std::size_t distance = edit_distance(name, key);
        if (distance > 0 && distance <= 2) {
            matches.insert(replacement);
        }
    }
    if (matches.size() != 1) {
        return std::nullopt;
    }
    return *matches.begin();
}

Fix replace_fix(Span span, std::string_view from, std::string_view to) {
    return Fix{"replace `" + std::string(from) + "` with `" + std::string(to) + "`",
               {TextEdit{span, std::string(to)}}};
}

}  // namespace detail

// ---------------------------------------------------------------------------
// ResolvedProgram lookups.

const ValueBinding* ResolvedProgram::value(const ast::Expr& expr) const {
    return find_in(values, &expr);
}

const VariantBinding* ResolvedProgram::variant(const ast::Expr& expr) const {
    return find_in(expr_variants, &expr);
}

const VariantBinding* ResolvedProgram::variant(const ast::Pattern& pattern) const {
    return find_in(pattern_variants, &pattern);
}

const TypeBinding* ResolvedProgram::type(const ast::TypeExpr& use) const {
    return find_in(type_uses, &use);
}

const TypeBinding* ResolvedProgram::struct_literal(const ast::Expr& expr) const {
    return find_in(struct_literals, &expr);
}

const ast::Item* ResolvedProgram::test_target(const ast::Item& test_item) const {
    const auto found = test_targets.find(&test_item);
    return found == test_targets.end() ? nullptr : found->second;
}

const Local* ResolvedProgram::local(const ast::Param& node) const {
    return local_at(*this, &node);
}

const Local* ResolvedProgram::local(const ast::LetStmt& node) const {
    return local_at(*this, &node);
}

const Local* ResolvedProgram::local(const ast::ForStmt& node) const {
    return local_at(*this, &node);
}

const Local* ResolvedProgram::local(const ast::Binder& node) const {
    return local_at(*this, &node);
}

const ast::FieldDecl* ResolvedProgram::field(const TypeBinding& binding,
                                             std::string_view name) const {
    if (binding.kind != TypeKind::structure || binding.item == nullptr) {
        return nullptr;
    }
    const auto* decl = std::get_if<ast::StructDecl>(&binding.item->node);
    if (decl == nullptr) {
        return nullptr;
    }
    for (const ast::FieldDecl& candidate : decl->fields) {
        if (candidate.name.name == name) {
            return &candidate;
        }
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// Public entry points.

ResolvedProgram resolve(const ast::File& file, DiagnosticSink& sink) {
    detail::Resolver resolver(file, nullptr, sink);
    return resolver.run();
}

ResolvedProgram resolve(const SourceFile& source, const ast::File& file, DiagnosticSink& sink) {
    detail::Resolver resolver(file, &source, sink);
    return resolver.run();
}

namespace detail {

Resolver::Resolver(const ast::File& file, const SourceFile* source, DiagnosticSink& sink,
                   const ModuleContext* context)
    : file_(file), source_(source), sink_(sink), context_(context) {}

// A module of a program (context_ set) first sees the `pub` items of the
// modules it uses, and its `use` lines are checked after every name is seen.
ResolvedProgram Resolver::run() {
    for (const std::string_view name : builtin_type_names) {
        result_.types.emplace(std::string(name),
                              TypeBinding{TypeKind::builtin, std::string(name), nullptr});
    }
    if (file_.module_name) {
        result_.module_name = file_.module_name->name;
    }
    if (context_ != nullptr) {
        declare_imports();
    }
    declare_top_level();
    if (context_ != nullptr) {
        check_module_rules();
    }
    for (const ast::Item& item : file_.items) {
        walk_item(item);
    }
    report_names();
    if (context_ != nullptr) {
        report_unused_uses();
    }
    return std::move(result_);
}

void Resolver::error(std::string code, std::string message, Span span, std::optional<Fix> fix,
                     std::vector<Note> notes) {
    sink_.report(Diagnostic{std::move(code), Severity::error, std::move(message), span,
                            std::move(notes), std::move(fix)});
}

void Resolver::report_duplicate(std::string_view name, Span span, Span first,
                                std::string_view what) {
    error("AZ-E0202", "duplicate " + std::string(what) + " `" + std::string(name) + "`", span,
          std::nullopt, {Note{"first declared here", first}});
}

void Resolver::report_builtin_redeclared(std::string_view name, Span span,
                                         std::string_view what) {
    error("AZ-E0202",
          "`" + std::string(name) + "` is a " + std::string(what) + " and cannot be declared again",
          span);
}

// ---------------------------------------------------------------------------
// Top-level declarations (§5.1: items are visible in any order).

void Resolver::declare_top_level() {
    for (const ast::Item& item : file_.items) {
        if (const auto* fn = std::get_if<ast::FnDecl>(&item.node)) {
            declare_function(item, *fn);
        } else if (const auto* structure = std::get_if<ast::StructDecl>(&item.node)) {
            declare_type(item, structure->name, TypeKind::structure);
        } else if (const auto* enumeration = std::get_if<ast::EnumDecl>(&item.node)) {
            declare_type(item, enumeration->name, TypeKind::enumeration);
        } else if (const auto* semantic = std::get_if<ast::TypeDecl>(&item.node)) {
            declare_type(item, semantic->name, TypeKind::semantic);
        }
    }
}

void Resolver::declare_type(const ast::Item& item, const ast::Identifier& name, TypeKind kind) {
    if (is_reserved_type_name(name.name)) {
        report_builtin_redeclared(name.name, name.span, "built-in type or constructor name");
        return;
    }
    const auto found = result_.types.find(name.name);
    if (found != result_.types.end()) {
        const Span first = found->second.item != nullptr ? item_name_span(*found->second.item)
                                                          : name.span;
        report_duplicate(name.name, name.span, first, "declaration");
        return;
    }
    result_.types.emplace(name.name, TypeBinding{kind, name.name, &item});
}

void Resolver::declare_function(const ast::Item& item, const ast::FnDecl& fn) {
    if (is_builtin_function(fn.name.name)) {
        report_builtin_redeclared(fn.name.name, fn.name.span, "built-in function");
        return;
    }
    const auto found = result_.functions.find(fn.name.name);
    if (found != result_.functions.end()) {
        report_duplicate(fn.name.name, fn.name.span, item_name_span(*found->second.function),
                         "declaration");
        return;
    }
    result_.functions.emplace(fn.name.name,
                              ValueBinding{ValueKind::function, fn.name.name, &item, no_index});
}

// ---------------------------------------------------------------------------
// Items.

void Resolver::walk_item(const ast::Item& item) {
    std::visit([this, &item](const auto& node) { item_node(node, item); }, item.node);
}

void Resolver::item_node(const ast::FnDecl& fn, const ast::Item& item) {
    note_name(fn.name, false);
    walk_callable(item, fn.params, fn.return_type, fn.clauses, fn.body);
}

void Resolver::item_node(const ast::EntryDecl& entry, const ast::Item& item) {
    walk_callable(item, {}, entry.return_type, entry.clauses, entry.body);
}

void Resolver::item_node(const ast::StructDecl& decl, const ast::Item&) {
    note_name(decl.name, true);
    std::map<std::string, Span, std::less<>> seen;
    for (const ast::FieldDecl& field : decl.fields) {
        note_name(field.name, false);
        resolve_type(field.type);
        const auto [entry, inserted] = seen.emplace(field.name.name, field.name.span);
        if (!inserted) {
            report_duplicate(field.name.name, field.name.span, entry->second, "field");
        }
    }
}

void Resolver::item_node(const ast::EnumDecl& decl, const ast::Item&) {
    note_name(decl.name, true);
    std::map<std::string, Span, std::less<>> seen;
    for (const ast::VariantDecl& variant : decl.variants) {
        note_name(variant.name, true);
        if (is_reserved_type_name(variant.name.name)) {
            report_builtin_redeclared(variant.name.name, variant.name.span,
                                      "built-in type or constructor name");
        } else {
            const auto [entry, inserted] = seen.emplace(variant.name.name, variant.name.span);
            if (!inserted) {
                report_duplicate(variant.name.name, variant.name.span, entry->second, "variant");
            }
        }
        if (variant.payload) {
            resolve_type(*variant.payload);
        }
    }
}

void Resolver::item_node(const ast::TypeDecl& decl, const ast::Item&) {
    note_name(decl.name, true);
    resolve_type(decl.base);
}

void Resolver::item_node(const ast::TestDecl& decl, const ast::Item& item) {
    note_name(decl.target, false);
    const auto target = result_.functions.find(decl.target.name);
    if (target != result_.functions.end()) {
        result_.test_targets[&item] = target->second.function;
    }
    std::map<std::string, Span, std::less<>> labels;
    for (const ast::TestCase& test_case : decl.cases) {
        check_case_label(test_case, labels);
        walk_test_case(item, test_case);
    }
}

void Resolver::check_case_label(const ast::TestCase& test_case,
                                std::map<std::string, Span, std::less<>>& labels) {
    if (source_ == nullptr) {
        return;
    }
    const std::string label(source_->slice(test_case.label));
    const auto [entry, inserted] = labels.emplace(label, test_case.label);
    if (!inserted) {
        report_duplicate(label, test_case.label, entry->second, "case label");
    }
}

// A type expression: its name resolves in the type namespace, its arguments
// recursively. An unknown name is AZ-E0317 (P1-07), listed in unresolved_types;
// `M.T` naming a private type of a used module is AZ-E0208 here (M1). In a
// module of a program the AZ-E0317 fixes are the value path's (§5.1):
// qualify_fix for `T`, qualified_fix for `M.T`.
void Resolver::resolve_type(const ast::TypeExpr& type) {
    note_name(type.name, true);
    const auto found = result_.types.find(type.name.name);
    if (found != result_.types.end()) {
        result_.type_uses[&type] = found->second;
    } else {
        const bool qualified = type.name.name.find('.') != std::string::npos;
        const bool reported = qualified && report_private(type.name, true);
        if (context_ != nullptr && !reported) {
            std::optional<Fix> fix =
                qualified ? qualified_fix(type.name, true) : qualify_fix(type.name, true);
            if (fix) {
                result_.unresolved_type_fixes.emplace(&type, std::move(*fix));
            }
        }
        result_.unresolved_types.push_back(&type);
    }
    for (const ast::TypeExpr& argument : type.args) {
        resolve_type(argument);
    }
}

// ---------------------------------------------------------------------------
// Naming shapes (§1.2, AZ-E0204).

// A qualified name `M.x` (M1) names module `M`, which keeps its `use` line
// (AZ-E0210); the shape of `x` is its own module's matter.
void Resolver::note_name(const ast::Identifier& name, bool as_type) {
    if (const std::size_t dot = name.name.find('.'); dot != std::string::npos) {
        named_modules_.insert(name.name.substr(0, dot));
        return;
    }
    NameUse& use = names_[name.name];
    use.spans.push_back(name.span);
    if (as_type) {
        use.as_type = true;
    } else {
        use.as_value = true;
    }
}

void Resolver::report_names() {
    for (const auto& [spelling, use] : names_) {
        // `struct result` and the like already got AZ-E0006 from the parser (§1.3).
        if (use.as_type && !use.as_value && spelling == "result") {
            continue;
        }
        const bool wrong = (use.as_type && !is_type_shape(spelling)) ||
                           (use.as_value && !is_value_shape(spelling));
        if (wrong) {
            report_bad_name(spelling, use);
        }
    }
}

// The converted spelling, when every occurrence can be renamed to it safely:
// one slot kind, a valid shape, not a keyword, reserved word or built-in name,
// and not used anywhere else in the file.
std::optional<std::string> Resolver::rename_target(const std::string& spelling,
                                                   const NameUse& use) const {
    if (use.as_type == use.as_value) {
        return std::nullopt;
    }
    std::string converted = use.as_type ? to_type_shape(spelling) : to_value_shape(spelling);
    const bool shaped = use.as_type ? is_type_shape(converted) : is_value_shape(converted);
    if (!shaped || converted == spelling || is_keyword_or_reserved(converted) ||
        names_.count(converted) != 0) {
        return std::nullopt;
    }
    const bool builtin = use.as_type ? is_reserved_type_name(converted)
                                     : is_builtin_function(converted);
    if (builtin) {
        return std::nullopt;
    }
    return converted;
}

void Resolver::report_bad_name(const std::string& spelling, const NameUse& use) {
    std::vector<Span> spans = use.spans;
    std::sort(spans.begin(), spans.end(),
              [](const Span& a, const Span& b) { return a.start < b.start; });
    spans.erase(std::unique(spans.begin(), spans.end(),
                            [](const Span& a, const Span& b) { return a.start == b.start; }),
                spans.end());
    const std::string shape = use.as_type ? "TypeName ([A-Z][A-Za-z0-9]*)"
                                          : "ValueName ([a-z][a-z0-9_]*)";
    std::optional<Fix> fix;
    if (const std::optional<std::string> target = rename_target(spelling, use)) {
        Fix rename{"rename `" + spelling + "` to `" + *target + "`", {}};
        for (const Span span : spans) {
            rename.edits.push_back(TextEdit{span, *target});
        }
        fix = std::move(rename);
    }
    error("AZ-E0204", "identifier `" + spelling + "` does not match the naming shape of a " + shape,
          spans.front(), std::move(fix));
}

}  // namespace detail

}  // namespace azri
