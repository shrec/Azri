#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "azri/ast.hpp"
#include "azri/ir.hpp"
#include "azri/resolve.hpp"
#include "azri/source.hpp"
#include "azri/typecheck.hpp"

// Shared by lower.cpp (module, declarations, types), lower_stmt.cpp
// (statements, contracts, returns), lower_expr.cpp (values and places) and
// lower_call.cpp (calls, built-ins, `try`, `map_error`). Not part of the
// interface; see lower.hpp for the contract.
namespace azri::lower_detail {

// An input that breaks lower's preconditions: throws std::logic_error.
[[noreturn]] void internal_error(std::string_view problem);

// The index of every declaration inside the ir::Module under construction,
// shared by the Context of every module linked into it (modules M1-3): an item
// of another module, which a call or a type names, has its index here.
struct Links {
    std::unordered_map<const ast::Item*, std::uint32_t> functions;  // fn and entry items
    std::unordered_map<const ast::Item*, std::uint32_t> structs;
    std::unordered_map<const ast::Item*, std::uint32_t> enums;
    std::unordered_map<const ast::Item*, std::uint32_t> semantics;
    std::optional<std::uint32_t> exit_code_enum;  // appended on the first ExitCode name()
    std::optional<std::uint32_t> io_error_enum;   // appended on the first IoError name()
};

// Module-wide tables: the checked module and the shared Links. `file` is the
// ir::Function::file of its functions; `prefix` starts their names (empty for
// the root, `Ledger.` for the module Ledger of a program).
struct Context {
    Context(const SourceFile& source_file, const ResolvedProgram& resolved_program,
            const TypedProgram& typed_program, ir::Module& target, Links& links,
            std::uint32_t file_index, std::string name_prefix);

    const SourceFile& source;
    const ResolvedProgram& resolved;
    const TypedProgram& typed;
    ir::Module& module;
    std::uint32_t file;
    std::string prefix;
    std::unordered_map<const ast::Item*, std::uint32_t>& functions;
    std::unordered_map<const ast::Item*, std::uint32_t>& structs;
    std::unordered_map<const ast::Item*, std::uint32_t>& enums;
    std::unordered_map<const ast::Item*, std::uint32_t>& semantics;
    std::optional<std::uint32_t>& exit_code_enum;
    std::optional<std::uint32_t>& io_error_enum;

    ir::Type ir_type(const Type& type) const;
    const Type& type_of(const ast::Expr& expr) const;
    const Signature& call_of(const ast::Expr& expr) const;
    std::uint32_t function_index(const ast::Item* item) const;
    // The Module::enums index that `name()` on `type` reads its variant names from.
    std::uint32_t enum_decl(const Type& type);
};

// Lowers every module into the one ir::Module of `contexts` (lower.cpp):
// `files[i]` is the tree of `contexts[i]`, dependencies first.
void lower_all(std::vector<Context>& contexts, const std::vector<const ast::File*>& files);

// The runtime tag of a variant: the IR fixes Option's tags (None 0, Some 1),
// every other enum uses the declaration index.
std::uint32_t variant_tag(const VariantBinding& binding);

ir::Num num_of(const Type& type);

// `Ref<T>` or `Mut<T>`: the value is the address of the referent.
bool is_reference(const Type& type);

// Lowers one fn, entry or test case into one ir::Function.
class FunctionLowerer {
public:
    FunctionLowerer(Context& context, std::string name, Type result);

    // Parameters first, in declaration order.
    void param(const ast::Param& param);
    // Emits the `requires` checks; the `ensures` checks run at every return.
    void contracts(const ast::Clauses& clauses);
    void statements(const std::vector<ast::StmtPtr>& stmts);
    // The end of the body: a Unit function returns `()`.
    void finish_body();
    ir::Function finish();

private:
    // lower_stmt.cpp
    void stmt(const ast::Stmt& stmt);
    void block(const ast::Block& block);
    void stmt_node(const ast::LetStmt& node, const ast::Stmt& stmt);
    void stmt_node(const ast::AssignStmt& node, const ast::Stmt& stmt);
    void stmt_node(const ast::IfStmt& node, const ast::Stmt& stmt);
    void stmt_node(const ast::WhileStmt& node, const ast::Stmt& stmt);
    void stmt_node(const ast::ForStmt& node, const ast::Stmt& stmt);
    void stmt_node(const ast::MatchStmt& node, const ast::Stmt& stmt);
    void stmt_node(const ast::ReturnStmt& node, const ast::Stmt& stmt);
    void stmt_node(const ast::ExpectStmt& node, const ast::Stmt& stmt);
    void stmt_node(const ast::ExprStmt& node, const ast::Stmt& stmt);
    void arm(const ast::MatchArm& arm);
    bool moves_implicitly(const ast::Expr& value) const;
    // `d[key] = v` on a dictionary; false for any other assignment.
    bool assign_entry(const ast::AssignStmt& node);
    // A `for` over a dictionary, with its address on the stack.
    void for_keys(const ast::ForStmt& node, const Type& dictionary);
    // [x] -> returns x: binds `result`, runs the ensures checks, returns.
    void emit_return();

    // lower_expr.cpp
    void value(const ast::Expr& expr);
    // [] -> [address of the place]
    void address(const ast::Expr& place);
    // Pushes the base of a field, index or method: its address when it is a
    // place, dereferenced once when `derefs`; else its value, spilled to a
    // hidden slot when an address is needed. Returns whether an address is on
    // the stack.
    bool base(const ast::Expr& expr, bool derefs, bool need_address);
    void spill(const ast::Expr& expr);
    void constant(const ast::Expr& expr);
    void expr_node(const ast::IntLiteral& node, const ast::Expr& expr);
    void expr_node(const ast::FloatLiteral& node, const ast::Expr& expr);
    void expr_node(const ast::StringLiteral& node, const ast::Expr& expr);
    void expr_node(const ast::BoolLiteral& node, const ast::Expr& expr);
    void expr_node(const ast::UnitLiteral& node, const ast::Expr& expr);
    void expr_node(const ast::NameExpr& node, const ast::Expr& expr);
    void expr_node(const ast::ResultExpr& node, const ast::Expr& expr);
    void expr_node(const ast::HoleExpr& node, const ast::Expr& expr);
    void expr_node(const ast::VariantExpr& node, const ast::Expr& expr);
    void expr_node(const ast::StructLiteralExpr& node, const ast::Expr& expr);
    void expr_node(const ast::ParenExpr& node, const ast::Expr& expr);
    void expr_node(const ast::FieldExpr& node, const ast::Expr& expr);
    void expr_node(const ast::IndexExpr& node, const ast::Expr& expr);
    void expr_node(const ast::UnaryExpr& node, const ast::Expr& expr);
    void expr_node(const ast::BinaryExpr& node, const ast::Expr& expr);
    void expr_node(const ast::PlaceOpExpr& node, const ast::Expr& expr);

    // lower_call.cpp
    void expr_node(const ast::CallExpr& node, const ast::Expr& expr);
    void expr_node(const ast::StaticCallExpr& node, const ast::Expr& expr);
    void expr_node(const ast::MethodCallExpr& node, const ast::Expr& expr);
    void expr_node(const ast::TryExpr& node, const ast::Expr& expr);
    void arguments(const std::vector<ast::Arg>& args);
    void receiver(const ast::Expr& receiver, const Signature& signature);
    void map_error(const ast::MethodCallExpr& node, const ast::Expr& expr);
    void builtin(const Signature& signature, const ast::Expr& expr);

    // Slots and code (lower.cpp).
    std::uint32_t local_index(const Local* local) const;
    std::uint32_t declare(std::uint32_t local);
    std::uint32_t slot(std::uint32_t local) const;
    // The slot of the local a NameExpr names.
    std::uint32_t local_slot(const ast::Expr& name) const;
    std::uint32_t hidden(std::string name, ir::Type type);
    std::uint32_t result_slot();
    std::uint32_t emit(ir::Instruction instruction);
    std::uint32_t next() const;
    void patch(std::uint32_t at, std::uint32_t target);
    void set_targets(std::uint32_t at, std::vector<std::uint32_t> targets);

    Context& cx_;
    ir::Function fn_;
    Type result_;
    std::unordered_map<std::uint32_t, std::uint32_t> slots_;  // ResolvedProgram local -> slot
    const ast::Clauses* clauses_ = nullptr;
    std::optional<std::uint32_t> result_slot_;
};

}  // namespace azri::lower_detail
