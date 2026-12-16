#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/source.hpp"

// The name resolver of reference §5.1 (program structure and names). It maps
// every name use of the accepted syntax tree to its declaration, keeps the two
// namespaces apart, records the scope of every local, and reports the §5.1
// diagnostics. The type checker (P1-07) consumes ResolvedProgram and never
// walks names again.
//
// Namespaces (§1.3, §5.1). Types: the 16 built-in types, structs, enums and
// semantic types. Values: user functions, the 16 built-in functions, parameters,
// locals and binders. Built-in methods (`length`, `slice`, ...) and the
// type-qualified operations are in neither: they are looked up only after a
// `.`, so `let length: Int64 = text.length()` is legal. `entry main` is not a
// value. The variants of the built-in enums ExitCode and IoError are looked up
// as `ExitCode.Success`; `Some`, `None`, `Ok` and `Error` stay unqualified.
//
// Division of the §5.1 codes between stages.
// The resolver reports:
// - AZ-E0201 for an unresolved value name (a call callee included, and `main`
//   used as a value), an unresolved name in a bare name slot (a struct literal
//   type, the enum of a pattern), an unresolved variant of a known enum, an
//   unqualified variant that no enum declares, and a type-qualified operation
//   outside {from, checked_from, round_from, wrapping_from, from_bits, empty,
//   create}. The fix is the single candidate within edit distance 2 of the real
//   index (visible names, the enum's variants, the seven operations), else none;
// - AZ-E0322 (DIAG-1) instead of AZ-E0201 for a type-qualified operation of an
//   integer type that is one of the integer free functions (`Int64.wrapping_add(..)`),
//   with the fix that writes the free call (integer_free_function_arity below);
// - AZ-E0202 for a duplicate item, field, variant, parameter or case label, and
//   for a top-level item or variant that redeclares a built-in name;
// - AZ-E0203 for a local, parameter or binder that reuses a visible local, a
//   top-level function or a built-in function (a duplicate parameter is
//   AZ-E0202 only);
// - AZ-E0204 for a wrong-shaped identifier, once per spelling, with a fix that
//   renames every occurrence of that spelling in the file when the converted
//   name is valid, not reserved and appears nowhere else;
// - AZ-E0205 for an unqualified user variant, with the fix that qualifies it
//   when exactly one enum declares it.
// The resolver leaves to later stages, recording the mapping where it can:
// - AZ-E0106 is the parser's (it has the file path);
// - AZ-E0206 and AZ-E0701 are §5.7 (P1-07): `test_targets` has no entry for a
//   target that is not a declared function, and the checker counts entries;
// - AZ-E0107 and AZ-E0108 (argument labels) and AZ-E0109 (struct literal
//   fields) need the callee or struct declaration; `ResolvedProgram::field`
//   and `ResolvedProgram::values` give the checker both;
// - an unknown type name inside a TypeExpr is AZ-E0317 (§4.1 "unknown type"),
//   reported by P1-07 from `unresolved_types`; a bare name slot is AZ-E0201;
// - `.field` and `.method` names after a receiver need the receiver's type, so
//   their AZ-E0201 belongs to P1-07; a known method on a wrong type is
//   AZ-E0303 (§4.5), never AZ-E0201.
//
// The case label duplicate check of AZ-E0202 needs the label bytes, which only
// the SourceFile holds. The overload without a SourceFile (the plan signature)
// skips that one check; the driver must call the overload with the SourceFile.
//
// Keys of the maps below are node addresses of the `ast::File` that was
// resolved: a ResolvedProgram is valid only while that File is alive and not
// modified.
namespace azri {

inline constexpr std::uint32_t no_index = 0xFFFFFFFFu;

enum class TypeKind : std::uint8_t { builtin, structure, enumeration, semantic };

// A declaration in the type namespace. `item` is the declaring struct, enum or
// type item; null for a built-in type.
struct TypeBinding {
    TypeKind kind = TypeKind::builtin;
    std::string name;
    const ast::Item* item = nullptr;
};

// A variant of a user enum or of ExitCode, IoError, Option or Result. `decl` is
// null for a built-in; `index` is the position inside the enum.
struct VariantBinding {
    std::string enum_name;
    std::string name;
    const ast::Item* enum_item = nullptr;
    const ast::VariantDecl* decl = nullptr;
    std::uint32_t index = 0;
    bool has_payload = false;
};

enum class ValueKind : std::uint8_t { function, builtin_function, local };

// A declaration in the value namespace. `function` is the declaring item of a
// user function; `local` indexes ResolvedProgram::locals.
struct ValueBinding {
    ValueKind kind = ValueKind::builtin_function;
    std::string name;
    const ast::Item* function = nullptr;
    std::uint32_t local = no_index;
};

enum class LocalKind : std::uint8_t { parameter, let, for_variable, pattern_binder };

// A named local. `type` is the declared type expression; null for a binder.
// `scope` indexes ResolvedProgram::scopes.
struct Local {
    std::string name;
    LocalKind kind = LocalKind::let;
    Span span{};
    bool is_mut = false;
    const ast::TypeExpr* type = nullptr;
    std::uint32_t scope = 0;
};

// One lexical scope: a function (its parameters), a block, a `for` variable, a
// match arm (its binder) or a test case. `parent` is no_index for the outermost
// scope of a function or case. `owner` is the enclosing fn, entry or test item.
struct Scope {
    std::uint32_t parent = no_index;
    Span span{};
    const ast::Item* owner = nullptr;
    std::vector<std::uint32_t> locals;
};

// One `hole` (§5.2). `locals` are the locals visible at it (indices into
// ResolvedProgram::locals) in declaration order, the innermost binding of a name
// only; `owner` is the enclosing fn, entry or test item.
struct HoleSite {
    const ast::Expr* expr = nullptr;
    const ast::Item* owner = nullptr;
    std::vector<std::uint32_t> locals;
};

struct ResolvedProgram {
    std::string module_name;  // empty when the module line is missing

    // The type namespace (built-ins and user types) and the user functions.
    std::map<std::string, TypeBinding, std::less<>> types;
    std::map<std::string, ValueBinding, std::less<>> functions;

    std::vector<Local> locals;
    std::vector<Scope> scopes;

    // Uses. `values`: NameExpr and CallExpr (the callee). `expr_variants`:
    // VariantExpr. `struct_literals`: StructLiteralExpr. `type_uses`: every
    // TypeExpr whose name resolved. `unresolved_types`: the rest, for AZ-E0317;
    // `unresolved_type_fixes`: the fix of one of them, in a module of a program
    // only (M1, see resolve_module).
    std::unordered_map<const ast::Expr*, ValueBinding> values;
    std::unordered_map<const ast::Expr*, VariantBinding> expr_variants;
    std::unordered_map<const ast::Pattern*, VariantBinding> pattern_variants;
    std::unordered_map<const ast::Expr*, TypeBinding> struct_literals;
    std::unordered_map<const ast::TypeExpr*, TypeBinding> type_uses;
    std::vector<const ast::TypeExpr*> unresolved_types;
    std::unordered_map<const ast::TypeExpr*, Fix> unresolved_type_fixes;

    // A test item to the function it names; absent when it names no function.
    std::unordered_map<const ast::Item*, const ast::Item*> test_targets;

    // Every `hole` in source order (§5.2).
    std::vector<HoleSite> holes;

    // Declaring node (Param, LetStmt, ForStmt, Binder) to its Local.
    std::unordered_map<const void*, std::uint32_t> declared_locals;

    const ValueBinding* value(const ast::Expr& expr) const;
    const VariantBinding* variant(const ast::Expr& expr) const;
    const VariantBinding* variant(const ast::Pattern& pattern) const;
    const TypeBinding* type(const ast::TypeExpr& use) const;
    const TypeBinding* struct_literal(const ast::Expr& expr) const;
    const ast::Item* test_target(const ast::Item& test_item) const;

    const Local* local(const ast::Param& node) const;
    const Local* local(const ast::LetStmt& node) const;
    const Local* local(const ast::ForStmt& node) const;
    const Local* local(const ast::Binder& node) const;

    // A field of a struct type, by name; null when absent or not a struct.
    const ast::FieldDecl* field(const TypeBinding& binding, std::string_view name) const;
};

bool is_builtin_function(std::string_view name);
std::span<const std::string_view> builtin_function_names();

// Resolves `file` per reference §5.1; see the stage split above. Without a
// SourceFile the duplicate case label check is skipped.
ResolvedProgram resolve(const ast::File& file, DiagnosticSink& sink);
ResolvedProgram resolve(const SourceFile& source, const ast::File& file, DiagnosticSink& sink);

// Modules (M1, Docs/specs/2026-12-08-azri-modules-m1.md). One `use` line of a
// module of a program and the module it names, already parsed.
struct ModuleImport {
    const ast::UseDecl* use = nullptr;
    const ast::File* file = nullptr;
    const SourceFile* source = nullptr;
};

// What the resolver of one module of a program is told: the used modules, and
// whether the module is the root (the file the command names).
struct ModuleContext {
    std::vector<ModuleImport> imports;
    bool is_root = true;
};

// Resolves one module of a program. The `pub` items of each used module `M`
// resolve as `M.name` (types, functions; variants as `M.Enum.Variant`); a
// qualified name is the parser's (it knows the `use` lines). On top of resolve()
// it reports:
// - AZ-E0202 for a second `use` of one module and for a top-level type named
//   like a used module;
// - AZ-E0208 for `M.x` where `M` declares `x` without `pub`; the message gives
//   the definition's `file:line` (D10);
// - AZ-E0210 for a `use` whose module no name of the file qualifies; the fix
//   deletes the line (with the blank line after the last `use` line);
// - AZ-E0211 for a type named in a `pub` signature (parameters, result), a `pub`
//   struct field, a `pub` enum payload or a `pub` semantic base that is a
//   private type of the module; only in a module other than the root;
// - AZ-E0212 for `entry main` in a module other than the root.
// An unqualified value or bare type name that only used modules declare stays
// AZ-E0201; its fix qualifies it when exactly one used module declares it `pub`.
// In a type position the code stays AZ-E0317 (the checker's) with the same fixes,
// recorded in `unresolved_type_fixes`: `M.` before an unqualified `T` that
// exactly one used module declares `pub`, and for `M.T` that `M` does not
// declare, the single `pub` type of `M` within edit distance 2.
// With no imports and `is_root` set it reports exactly what resolve() reports.
ResolvedProgram resolve_module(const SourceFile& source, const ast::File& file,
                               const ModuleContext& context, DiagnosticSink& sink);

// `path:line` of the declared name of `item` in `source` (D10).
std::string item_location(const SourceFile& source, const ast::Item& item);

// Shared by resolve.cpp, resolve_scope.cpp and resolve_module.cpp; not part of
// the interface.
namespace detail {

// (key compared by edit distance, replacement text) pairs.
using Candidates = std::vector<std::pair<std::string, std::string>>;

struct NameUse {
    std::vector<Span> spans;
    bool as_type = false;
    bool as_value = false;
};

void add_plain(Candidates& candidates, const std::string& name);
std::optional<std::string> single_candidate(std::string_view name, const Candidates& candidates);
Fix replace_fix(Span span, std::string_view from, std::string_view to);
bool is_reserved_type_name(std::string_view name);
std::optional<VariantBinding> builtin_variant(std::string_view enum_name, std::string_view name);
std::optional<VariantBinding> builtin_constructor(std::string_view name);
std::vector<std::string> builtin_variant_names(std::string_view enum_name);
// The declared name of a fn, struct, enum or type item; null for entry and test.
const ast::Identifier* declared_name(const ast::Item& item);

// DIAG-1 (AZ-E0322): the integer free functions of §4.6 (`checked_add`, `checked_sub`,
// `checked_mul`, `checked_div`, `checked_rem`, `checked_neg`, `wrapping_add`,
// `wrapping_sub`, `wrapping_mul`, `wrapping_neg`) written as a method of an integer
// receiver (the type checker) or as a type-qualified operation of an integer type (the
// resolver). The resolver and the checker share these three helpers.
// The operand count of `name` (1 for the `_neg` ones, else 2); nullopt for any other name.
std::optional<std::size_t> integer_free_function_arity(std::string_view name);
// "`wrapping_sub` is a free function: write `wrapping_sub(a: ..., b: ...)`" (`(a: ...)`
// for the `_neg` ones).
std::string free_function_message(std::string_view name);
// The fix that replaces the call at `call` with `name(a: o1, b: o2)`, the operand texts
// in order; nullopt when their count is not the arity of `name` or one of them is empty.
std::optional<Fix> free_function_fix(std::string_view name, Span call,
                                     const std::vector<std::string>& operands);

class Resolver {
public:
    Resolver(const ast::File& file, const SourceFile* source, DiagnosticSink& sink,
             const ModuleContext* context = nullptr);
    ResolvedProgram run();

private:
    // resolve.cpp: declarations, items, naming shapes.
    void declare_top_level();
    void declare_type(const ast::Item& item, const ast::Identifier& name, TypeKind kind);
    void declare_function(const ast::Item& item, const ast::FnDecl& fn);
    void report_duplicate(std::string_view name, Span span, Span first, std::string_view what);
    void report_builtin_redeclared(std::string_view name, Span span, std::string_view what);
    void walk_item(const ast::Item& item);
    void item_node(const ast::FnDecl& fn, const ast::Item& item);
    void item_node(const ast::EntryDecl& entry, const ast::Item& item);
    void item_node(const ast::StructDecl& decl, const ast::Item& item);
    void item_node(const ast::EnumDecl& decl, const ast::Item& item);
    void item_node(const ast::TypeDecl& decl, const ast::Item& item);
    void item_node(const ast::TestDecl& decl, const ast::Item& item);
    void check_case_label(const ast::TestCase& test_case,
                          std::map<std::string, Span, std::less<>>& labels);
    void resolve_type(const ast::TypeExpr& type);
    void note_name(const ast::Identifier& name, bool as_type);
    void report_names();
    void report_bad_name(const std::string& spelling, const NameUse& use);
    std::optional<std::string> rename_target(const std::string& spelling, const NameUse& use) const;
    void error(std::string code, std::string message, Span span,
               std::optional<Fix> fix = std::nullopt, std::vector<Note> notes = {});

    // resolve_scope.cpp: scopes, statements, expressions, patterns.
    void walk_callable(const ast::Item& item, const std::vector<ast::Param>& params,
                       const ast::TypeExpr& return_type, const ast::Clauses& clauses,
                       const ast::Block& body);
    void walk_params(const std::vector<ast::Param>& params);
    void walk_clauses(const ast::Clauses& clauses);
    void walk_test_case(const ast::Item& item, const ast::TestCase& test_case);
    std::uint32_t open_scope(Span span);
    void close_scope();
    void declare_local(const ast::Identifier& name, LocalKind kind, bool is_mut,
                       const ast::TypeExpr* type, const void* node);
    void check_shadowing(const ast::Identifier& name);
    std::optional<ValueBinding> lookup_value(std::string_view name) const;
    Candidates visible_value_names() const;
    void walk_block(const ast::Block& block);
    void walk_stmt(const ast::Stmt& stmt);
    void walk_stmt_ptr(const ast::StmtPtr& stmt);
    void walk_expr(const ast::Expr& expr);
    void walk_ptr(const ast::ExprPtr& expr);
    void walk_args(const std::vector<ast::Arg>& args);
    void walk_arm(const ast::MatchArm& arm);
    void walk_pattern(const ast::Pattern& pattern);
    void resolve_value(const ast::Expr& expr, const ast::Identifier& name);
    void report_unresolved_type_name(const ast::Identifier& name);
    void check_static_op(const ast::Identifier& method);
    std::optional<VariantBinding> find_qualified(const TypeBinding& type,
                                                 const ast::Identifier& variant);
    std::optional<VariantBinding> find_unqualified(const ast::Identifier& variant);

    void stmt_node(const ast::LetStmt& node, const ast::Stmt& stmt);
    void stmt_node(const ast::AssignStmt& node, const ast::Stmt& stmt);
    void stmt_node(const ast::IfStmt& node, const ast::Stmt& stmt);
    void stmt_node(const ast::WhileStmt& node, const ast::Stmt& stmt);
    void stmt_node(const ast::ForStmt& node, const ast::Stmt& stmt);
    void stmt_node(const ast::MatchStmt& node, const ast::Stmt& stmt);
    void stmt_node(const ast::ReturnStmt& node, const ast::Stmt& stmt);
    void stmt_node(const ast::ExpectStmt& node, const ast::Stmt& stmt);
    void stmt_node(const ast::ExprStmt& node, const ast::Stmt& stmt);

    void expr_node(const ast::IntLiteral& node, const ast::Expr& expr);
    void expr_node(const ast::FloatLiteral& node, const ast::Expr& expr);
    void expr_node(const ast::StringLiteral& node, const ast::Expr& expr);
    void expr_node(const ast::BoolLiteral& node, const ast::Expr& expr);
    void expr_node(const ast::UnitLiteral& node, const ast::Expr& expr);
    void expr_node(const ast::ResultExpr& node, const ast::Expr& expr);
    void expr_node(const ast::NameExpr& node, const ast::Expr& expr);
    void expr_node(const ast::CallExpr& node, const ast::Expr& expr);
    void expr_node(const ast::VariantExpr& node, const ast::Expr& expr);
    void expr_node(const ast::StaticCallExpr& node, const ast::Expr& expr);
    void expr_node(const ast::StructLiteralExpr& node, const ast::Expr& expr);
    void expr_node(const ast::ParenExpr& node, const ast::Expr& expr);
    void expr_node(const ast::FieldExpr& node, const ast::Expr& expr);
    void expr_node(const ast::MethodCallExpr& node, const ast::Expr& expr);
    void expr_node(const ast::IndexExpr& node, const ast::Expr& expr);
    void expr_node(const ast::UnaryExpr& node, const ast::Expr& expr);
    void expr_node(const ast::BinaryExpr& node, const ast::Expr& expr);
    void expr_node(const ast::PlaceOpExpr& node, const ast::Expr& expr);
    void expr_node(const ast::TryExpr& node, const ast::Expr& expr);
    void expr_node(const ast::HoleExpr& node, const ast::Expr& expr);

    // resolve_module.cpp: modules of a program (M1).
    void declare_imports();
    void check_module_rules();
    void check_pub_signature(const ast::Item& item);
    void check_pub_type(const ast::TypeExpr& type, const ast::Item& owner);
    void report_unused_uses();
    const ModuleImport* find_import(std::string_view module) const;
    bool report_private(const ast::Identifier& name, bool as_type);
    void report_qualified(const ast::Identifier& name, bool as_type);
    std::optional<Fix> qualified_fix(const ast::Identifier& name, bool as_type) const;
    std::optional<Fix> qualify_fix(const ast::Identifier& name, bool as_type) const;

    const ast::File& file_;
    const SourceFile* source_;
    DiagnosticSink& sink_;
    ResolvedProgram result_;
    std::map<std::string, NameUse> names_;
    const ast::Item* owner_ = nullptr;
    std::uint32_t current_ = no_index;
    const ModuleContext* context_ = nullptr;  // null for a file checked on its own
    std::set<std::string, std::less<>> named_modules_;  // modules a qualified name names
};

}  // namespace detail

}  // namespace azri
