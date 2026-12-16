#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "azri/typecheck.hpp"

// Shared by the typecheck*.cpp files; not part of the interface.
namespace azri::typecheck_detail {

// ---------------------------------------------------------------------------
// typecheck_types.cpp: type values, literal text, fixes.

Type make_type(TypeTag tag, std::vector<Type> args = {});
Type error_type();
bool is_error(const Type& type);
std::optional<TypeTag> builtin_tag(std::string_view name);
std::size_t builtin_arity(TypeTag tag);

// An INT literal's spelling read as a non-negative value (§1.4), up to 256 bits.
struct IntText {
    bool valid = false;  // false when malformed or 2^256 or more
    bool decimal = true;
    std::array<std::uint64_t, 4> magnitude{};  // least significant limb first
};
IntText parse_int_text(std::string_view text);
// §1.4: two's complement for Int32, Int64 and Int256; 0..2^64-1 for UInt64 and
// 0..2^256-1 for UInt256, never negative.
bool int_fits(const Type& type, const std::array<std::uint64_t, 4>& magnitude, bool negative);

// A fix of pure insertions, given in increasing offset order.
Fix insertion_fix(std::string title, std::vector<std::pair<std::uint32_t, std::string>> inserts);

// ---------------------------------------------------------------------------
// typecheck_builtins.cpp and typecheck_tables.cpp: the §4.6 tables.

// A built-in function. The integer generics (checked_* and wrapping_*) type their
// parameters from the first argument; every other one has `param_types`, one per
// parameter (a whole type: `run_process` takes a `List<String>`, STD-3), and returns
// `result`.
struct BuiltinFunction {
    BuiltinOp op = BuiltinOp::none;
    std::vector<std::string> params;
    std::vector<Type> param_types;
    Type result;
    EffectSet effects = 0;
    bool integer_generic = false;  // checked_* and wrapping_*: (a: I, b: I)
};
std::optional<BuiltinFunction> builtin_function(std::string_view name);
bool is_builtin_method_name(std::string_view name);
std::optional<Effect> parse_effect(std::string_view name);
// The method `name` on exactly `receiver` (no dereference); `ok_or` and
// `map_error` leave their generic error type as the error type.
std::optional<Signature> method_on(const TypedProgram& typed, const Type& receiver,
                                   std::string_view name);
// The Float64 methods of §4.6 (STD-1): math, tests and formatting; in typecheck_tables.cpp.
std::optional<Signature> float_method(const Type& receiver, std::string_view name);
std::vector<std::string> method_names(const TypedProgram& typed, const Type& receiver);
ParamSig param(std::string name, Type type);
Type option_of(Type inner);
Type result_of(Type ok, Type error);
// "`a`, `b`": the names a call or struct literal expects, for messages.
std::string name_list(const std::vector<ParamSig>& params);

// ---------------------------------------------------------------------------
// Call sites, kept for the effect (§5.3, §5.4) and reachability (§5.7) passes
// that run after every body is typed.

enum class CallContext : std::uint8_t { body, contract, test_case };

struct CallSite {
    const ast::Item* caller = nullptr;
    const ast::TestCase* test_case = nullptr;
    const ast::Expr* expr = nullptr;
    const ast::Item* callee = nullptr;  // the user function; null for a built-in
    EffectSet builtin_effects = 0;
    std::string name;
    Span span{};
    CallContext context = CallContext::body;
    bool converter = false;  // a `map_error` converter reference, not a call
};

// A call of a function of another module (M1) while its arguments are checked:
// a diagnostic at the call or at one of its arguments names the definition's
// `path:line` beside the use site (D10).
struct ForeignCall {
    std::string name;      // as written: `Ledger.post`
    std::string location;  // `path:line` of the definition
    std::vector<Span> spans;  // the call and each argument (label included or not)
};

class Checker {
public:
    Checker(const ast::File& file, const ResolvedProgram& program, const SourceFile* source,
            DiagnosticSink& sink, const ModuleTypes* imports = nullptr);
    TypedProgram run();

private:
    // typecheck.cpp: items, effects, contracts, entry, tests and limits.
    void declare_types();
    void declare_function(const ast::Item& item, const std::vector<ast::Param>& params,
                          const ast::TypeExpr& return_type, const ast::Clauses& clauses);
    void check_callable(const ast::Item& item, const std::vector<ast::Param>& params,
                        const ast::Clauses& clauses, const ast::Block& body,
                        const ast::Identifier& name);
    void check_test(const ast::Item& item, const ast::TestDecl& decl);
    void check_entries();
    void check_file_length();
    void check_statement_limit(const std::vector<ast::StmtPtr>& stmts, Span span,
                               const std::string& what);
    void compute_effects();
    void check_effect_clause(const ast::EffectsClause& clause);
    void check_effects(const ast::Item& item, const ast::Clauses& clauses, const ast::Block& body,
                       Span header);
    void check_test_effects();
    void check_contract_calls();
    void check_reachability();
    std::optional<Fix> delete_item_fix(const ast::Item& item) const;
    static EffectSet declared_effects(const ast::Clauses& clauses);
    EffectSet site_effects(const CallSite& site) const;

    // typecheck_types.cpp: type expressions, literals, assignability.
    Type resolve_type(const ast::TypeExpr& expr);
    Type resolve_type_node(const ast::TypeExpr& expr);
    Type binding_type(const TypeBinding& binding) const;
    Type named_type(std::string_view name) const;
    std::string text_of(Span span) const;
    Type int_literal(const ast::Expr& literal, const ast::Expr& whole, bool negative,
                     const Type* hint);
    Type float_literal(const ast::Expr& literal);
    void mismatch(const ast::Expr& expr, const Type& found, const Type& expected);
    Type check_value(const ast::ExprPtr& expr, const Type& expected);
    void report(std::string code, std::string message, Span span,
                std::optional<Fix> fix = std::nullopt, std::vector<Note> notes = {},
                Severity severity = Severity::error);

    // typecheck_expr.cpp: expressions other than calls.
    Type expr(const ast::Expr& expr, const Type* hint);
    Type expr_ptr(const ast::ExprPtr& expr, const Type* hint);
    bool needs_context(const ast::Expr& expr) const;
    void condition(const ast::ExprPtr& expr);
    Type node(const ast::IntLiteral& node, const ast::Expr& expr, const Type* hint);
    Type node(const ast::FloatLiteral& node, const ast::Expr& expr, const Type* hint);
    Type node(const ast::StringLiteral& node, const ast::Expr& expr, const Type* hint);
    Type node(const ast::BoolLiteral& node, const ast::Expr& expr, const Type* hint);
    Type node(const ast::UnitLiteral& node, const ast::Expr& expr, const Type* hint);
    Type node(const ast::NameExpr& node, const ast::Expr& expr, const Type* hint);
    Type node(const ast::ResultExpr& node, const ast::Expr& expr, const Type* hint);
    Type node(const ast::CallExpr& node, const ast::Expr& expr, const Type* hint);
    Type node(const ast::VariantExpr& node, const ast::Expr& expr, const Type* hint);
    Type node(const ast::StaticCallExpr& node, const ast::Expr& expr, const Type* hint);
    Type node(const ast::StructLiteralExpr& node, const ast::Expr& expr, const Type* hint);
    Type node(const ast::ParenExpr& node, const ast::Expr& expr, const Type* hint);
    Type node(const ast::FieldExpr& node, const ast::Expr& expr, const Type* hint);
    Type node(const ast::MethodCallExpr& node, const ast::Expr& expr, const Type* hint);
    Type node(const ast::IndexExpr& node, const ast::Expr& expr, const Type* hint);
    Type node(const ast::UnaryExpr& node, const ast::Expr& expr, const Type* hint);
    Type node(const ast::BinaryExpr& node, const ast::Expr& expr, const Type* hint);
    Type node(const ast::PlaceOpExpr& node, const ast::Expr& expr, const Type* hint);
    Type node(const ast::TryExpr& node, const ast::Expr& expr, const Type* hint);
    Type node(const ast::HoleExpr& node, const ast::Expr& expr, const Type* hint);
    Type constructor(const ast::VariantExpr& node, const VariantBinding& binding,
                     const ast::Expr& expr, const Type* hint);
    Type arithmetic(const ast::BinaryExpr& node, const ast::Expr& expr, const Type& lhs,
                    const Type& rhs);
    Type comparison(const ast::BinaryExpr& node, const ast::Expr& expr, const Type& lhs,
                    const Type& rhs);
    bool operand_fits(const Type& type, ast::BinaryOp op) const;
    std::optional<Fix> negated_literal_fix(const ast::UnaryExpr& node) const;
    void converter_out_of_place(const ast::Expr& expr, const std::string& what);
    // STD-2: AZ-E0303 at a `b[i]` of a `Bytes` used as a place (assigned, `ref`, `mut`).
    void byte_place(const ast::Expr& index);

    // typecheck_builtins.cpp: calls, arguments, struct literals.
    Type user_call(const ast::CallExpr& node, const ast::Expr& expr, const ast::Item& function);
    Type builtin_call(const ast::CallExpr& node, const ast::Expr& expr, std::string_view name);
    Type generic_integer_call(const ast::CallExpr& node, const ast::Expr& expr,
                              const BuiltinFunction& builtin);
    Type method_call(const ast::MethodCallExpr& node, const ast::Expr& expr);
    void unknown_method(const ast::MethodCallExpr& node, const Type& receiver);
    Type ok_or_call(const ast::MethodCallExpr& node, const ast::Expr& expr, Signature signature);
    Type map_error_call(const ast::MethodCallExpr& node, const ast::Expr& expr,
                        Signature signature);
    std::optional<Converter> converter(const ast::Expr& argument, const Type& error);
    Type static_call(const ast::StaticCallExpr& node, const ast::Expr& expr);
    std::optional<Signature> static_signature(const ast::StaticCallExpr& node, const Type& type);
    // typecheck_args.cpp: the argument lists, which every call kind writes by name.
    bool check_args(const std::vector<ast::Arg>& args, const std::vector<ParamSig>& params,
                    const ast::Expr& call, const std::string& callee);
    bool check_arg_shape(const std::vector<ast::Arg>& args, const std::vector<ParamSig>& params,
                         const ast::Expr& call, const std::string& callee);
    void check_arg_values(const std::vector<ast::Arg>& args, const std::vector<ParamSig>& params,
                          bool shape_ok, std::size_t skip);
    std::optional<Fix> reorder_fix(const std::vector<Span>& spans,
                                   const std::vector<std::string>& names,
                                   const std::vector<ParamSig>& params) const;
    std::vector<ParamSig> struct_params(const Type& structure) const;
    void record_site(const ast::Expr& expr, const ast::Item* callee, EffectSet effects,
                     const std::string& name, bool converter);

    // typecheck_stmt.cpp: statements, match, try, return paths.
    void block(const ast::Block& block);
    void stmt_list(const std::vector<ast::StmtPtr>& stmts);
    void stmt(const ast::Stmt& stmt);
    void stmt_node(const ast::LetStmt& node, const ast::Stmt& stmt);
    void stmt_node(const ast::AssignStmt& node, const ast::Stmt& stmt);
    void stmt_node(const ast::IfStmt& node, const ast::Stmt& stmt);
    void stmt_node(const ast::WhileStmt& node, const ast::Stmt& stmt);
    void stmt_node(const ast::ForStmt& node, const ast::Stmt& stmt);
    void stmt_node(const ast::MatchStmt& node, const ast::Stmt& stmt);
    void stmt_node(const ast::ReturnStmt& node, const ast::Stmt& stmt);
    void stmt_node(const ast::ExpectStmt& node, const ast::Stmt& stmt);
    void stmt_node(const ast::ExprStmt& node, const ast::Stmt& stmt);
    void match_arm(const ast::MatchArm& arm, const Type& scrutinee, bool by_ref,
                   std::vector<Span>& seen, const ast::MatchArm* previous);
    void set_local(const void* node, const Type& type);
    bool returns(const ast::Stmt& stmt) const;
    bool list_returns(const std::vector<ast::StmtPtr>& stmts) const;

    const ast::File& file_;
    const ResolvedProgram& program_;
    const SourceFile* source_;
    DiagnosticSink& sink_;
    TypedProgram out_;
    Type error_;
    std::unordered_map<const ast::TypeExpr*, bool> resolved_;

    // The callable being checked.
    const ast::Item* item_ = nullptr;
    const ast::TestCase* test_case_ = nullptr;
    std::optional<Type> return_type_;  // none inside a test case
    CallContext context_ = CallContext::body;
    bool in_ensures_ = false;
    std::vector<CallSite> sites_;

    // Modules (M1): what the modules checked before this one give it; null for
    // a file checked on its own.
    const ModuleTypes* imports_ = nullptr;
    std::optional<ForeignCall> foreign_call_;
};

// The variants a match over `type` must cover: (display name, payload type).
std::vector<std::pair<std::string, std::optional<Type>>> match_variants(const TypedProgram& typed,
                                                                        const Type& type);

// The §2 `stmt` occurrences of a list, nested ones included (AZ-E0705).
std::size_t count_stmts(const std::vector<ast::StmtPtr>& stmts);
bool contains_expect(const std::vector<ast::StmtPtr>& stmts);

}  // namespace azri::typecheck_detail
