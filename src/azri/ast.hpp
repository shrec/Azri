#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "azri/source.hpp"

// The syntax tree of reference §2. Every node carries the Span of its exact
// source bytes; children are owned by value or through std::unique_ptr, and no
// node points to its parent. Declarations, statements, expressions, patterns
// and type expressions are separate node families. Comments are not nodes: the
// formatter re-reads them from the source between node spans. Literals are not
// decoded here; a literal node keeps its span and later stages read the bytes.
//
// Division of the §2 grammar codes between stages. The parser reports the codes
// whose condition and fix follow from the tokens alone: AZ-E0006 (a keyword in
// a name slot), AZ-E0101, AZ-E0103, AZ-E0105, AZ-E0106, AZ-E0110, AZ-E0311 (a
// pattern outside the `pattern` production), AZ-E0401 to AZ-E0405 and
// AZ-E0611. It accepts without a diagnostic the forms whose code needs
// declarations or computed types, and records them for the later stages:
// - Clauses::effects empty: AZ-E0102 (its fix needs the computed effect set);
// - LetStmt::type empty: AZ-E0104 (its fix needs the computed type);
// - Arg::name present or absent: AZ-E0107 and AZ-E0108; StructLiteralExpr
//   fields: AZ-E0109 (both need the callee or struct declaration);
// - any IDENT in a TypeName or ValueName slot: AZ-E0204 (its fix renames every
//   occurrence in the file);
// - VariantExpr and Pattern without an enum: AZ-E0205 unless the name is
//   `Some`, `None`, `Ok` or `Error`.
// The parser tells TypeName from ValueName by the first byte only (an ASCII
// capital letter starts a TypeName), so a wrong shape never changes the tree.
namespace azri::ast {

struct Identifier {
    std::string name;
    Span span{};
};

// ---------------------------------------------------------------------------
// Type expressions: `type = TypeName [ "<" type { "," type } ">" ]`.

struct TypeExpr {
    Identifier name;
    std::vector<TypeExpr> args;
    Span span{};
};

// ---------------------------------------------------------------------------
// Expressions.

enum class OperatorFamily : std::uint8_t { arithmetic, shift, bitwise, comparison, logic };

enum class UnaryOp : std::uint8_t { negate, logical_not, bitwise_not };

enum class BinaryOp : std::uint8_t {
    mul,
    div,
    rem,
    add,
    sub,
    shl,
    shr,
    bit_and,
    bit_xor,
    bit_or,
    eq,
    ne,
    lt,
    le,
    gt,
    ge,
    logical_and,
    logical_or,
};

// `ref place`, `mut place`, `move place` (§2 operand).
enum class PlaceOpKind : std::uint8_t { ref, mut, move };

struct Expr;
using ExprPtr = std::unique_ptr<Expr>;

// `arg = [ ValueName ":" ] expr`.
struct Arg {
    std::optional<Identifier> name;
    ExprPtr value;
    Span span{};
};

struct IntLiteral {};
struct FloatLiteral {};
struct StringLiteral {};
struct BoolLiteral {
    bool value = false;
};
struct UnitLiteral {};  // `()`

// A bare ValueName: a variable or a converter reference (§2).
struct NameExpr {
    Identifier name;
};

// The keyword `result` (§5.4); the grammar of §2 has no other slot for it.
struct ResultExpr {};

// The keyword `hole` (§5.2): an expression that takes its expected type. As a
// whole statement it is the last statement of a function body (an ExprStmt whose
// expression is this node); anywhere else, or in a contract, the parser reports
// AZ-E0112.
struct HoleExpr {};

// `ValueName args`: a call of a user or built-in function.
struct CallExpr {
    Identifier callee;
    std::vector<Arg> args;
};

// `type_ref "." TypeName [ "(" expr ")" ]`, `Some(e)`, `Ok(e)`, `Error(e)`,
// `None`, and an unqualified user variant (`enum_type` empty).
struct VariantExpr {
    std::optional<TypeExpr> enum_type;
    Identifier variant;
    ExprPtr payload;  // null when there is no payload
};

// `type_ref "." ValueName args`, for example `Int64.from(x)`.
struct StaticCallExpr {
    TypeExpr type;
    Identifier method;
    std::vector<Arg> args;
};

struct FieldInit {
    Identifier name;
    ExprPtr value;
    Span span{};
};

// `TypeName "{" [ ValueName ":" expr { "," ValueName ":" expr } ] "}"`.
struct StructLiteralExpr {
    Identifier type_name;
    std::vector<FieldInit> fields;
};

// `"(" expr ")"`: kept as a node because §3 treats it as one operand and the
// formatter keeps every parenthesis.
struct ParenExpr {
    ExprPtr inner;
};

// postfix `"." ValueName` without arguments.
struct FieldExpr {
    ExprPtr base;
    Identifier field;
};

// postfix `"." ValueName args`.
struct MethodCallExpr {
    ExprPtr receiver;
    Identifier method;
    std::vector<Arg> args;
};

// postfix `"[" expr "]"`.
struct IndexExpr {
    ExprPtr base;
    ExprPtr index;
};

struct UnaryExpr {
    UnaryOp op = UnaryOp::negate;
    Span op_span{};
    ExprPtr operand;
};

// The structure §3 assigns to one operator chain. A chain the parser rejected
// (AZ-E0401 to AZ-E0405) is still built, by the conventional binding order of
// §3.3 that its fix spells out.
struct BinaryExpr {
    BinaryOp op = BinaryOp::add;
    Span op_span{};
    ExprPtr lhs;
    ExprPtr rhs;
};

// `ref`/`mut`/`move` and its operand. The operand is a place unless the parser
// reported AZ-E0611.
struct PlaceOpExpr {
    PlaceOpKind kind = PlaceOpKind::ref;
    Span keyword_span{};
    ExprPtr operand;
};

// `"try" postfix`. Outside the four positions of §2 the parser reported
// AZ-E0105.
struct TryExpr {
    ExprPtr operand;
};

struct Expr {
    Span span{};
    std::variant<IntLiteral, FloatLiteral, StringLiteral, BoolLiteral, UnitLiteral, NameExpr,
                 ResultExpr, CallExpr, VariantExpr, StaticCallExpr, StructLiteralExpr, ParenExpr,
                 FieldExpr, MethodCallExpr, IndexExpr, UnaryExpr, BinaryExpr, PlaceOpExpr, TryExpr,
                 HoleExpr>
        node;
};

// ---------------------------------------------------------------------------
// Patterns: `( TypeName "." TypeName | TypeName ) [ "(" ( ValueName | "_" ) ")" ]`.

struct Binder {
    std::optional<Identifier> name;  // empty for the discard `_`
    Span span{};
};

struct Pattern {
    std::optional<Identifier> enum_name;  // empty for Some/None/Ok/Error or an unqualified variant
    Identifier variant;
    std::optional<Binder> binder;
    Span span{};
};

// ---------------------------------------------------------------------------
// Statements.

struct Stmt;
using StmtPtr = std::unique_ptr<Stmt>;

// `block = "{" NL { stmt NL } "}"`.
struct Block {
    std::vector<StmtPtr> stmts;
    Span span{};
};

// `"let" [ "mut" ] ( ValueName | "_" ) ":" type "=" value`.
struct LetStmt {
    bool is_mut = false;
    Span mut_span{};
    std::optional<Identifier> name;  // empty for the discard `_`
    Span name_span{};
    std::optional<TypeExpr> type;    // empty: AZ-E0104, reported by the type checker
    ExprPtr value;
};

// `place "=" value`.
struct AssignStmt {
    ExprPtr target;
    ExprPtr value;
};

// `"if" expr block [ "else" ( if_stmt | block ) ]`. At most one of
// `else_if` (a Stmt holding an IfStmt) and `else_block` is set.
struct IfStmt {
    ExprPtr condition;
    Block then_block;
    StmtPtr else_if;
    std::optional<Block> else_block;
};

struct WhileStmt {
    ExprPtr condition;
    Block body;
};

// `"for" ValueName ":" type "in" place block`.
struct ForStmt {
    Identifier variable;
    TypeExpr type;
    ExprPtr collection;
    Block body;
};

// `arm = pattern "=>" ( block | return_stmt | assign_stmt | expr_stmt )`.
using ArmBody = std::variant<Block, StmtPtr>;

struct MatchArm {
    Pattern pattern;
    ArmBody body;
    Span span{};
};

struct MatchStmt {
    ExprPtr scrutinee;
    std::vector<MatchArm> arms;
};

struct ReturnStmt {
    ExprPtr value;  // null for a bare `return`
};

struct ExpectStmt {
    ExprPtr condition;
};

struct ExprStmt {
    ExprPtr expr;
};

struct Stmt {
    Span span{};
    std::variant<LetStmt, AssignStmt, IfStmt, WhileStmt, ForStmt, MatchStmt, ReturnStmt, ExpectStmt,
                 ExprStmt>
        node;
};

// ---------------------------------------------------------------------------
// Declarations.

struct Param {
    Identifier name;
    TypeExpr type;
    Span span{};
};

// `requires: expr` or `ensures: expr`. `line_span` runs from the keyword to the
// end of its line (a trailing comment included), the unit AZ-E0103 reorders.
struct ContractClause {
    ExprPtr condition;
    Span span{};
    Span line_span{};
};

// One effect name as written, dotted parts joined: `none`, `io.stdout`,
// `process`. Unknown names, duplicates and order are AZ-E0503 (type checker).
struct EffectRef {
    std::string name;
    Span span{};
};

struct EffectsClause {
    std::vector<EffectRef> effects;
    Span span{};
    Span line_span{};
};

// The clauses of a function or entry, already in §2 order (the parser reports
// AZ-E0103 for any other order). `effects` empty: AZ-E0102.
struct Clauses {
    std::vector<ContractClause> requires_clauses;
    std::vector<ContractClause> ensures_clauses;
    std::optional<EffectsClause> effects;
};

// `"fn" ValueName "(" [ param { "," param } ] ")" "->" type NL clauses block`.
struct FnDecl {
    Identifier name;
    std::vector<Param> params;
    TypeExpr return_type;
    Span header_span{};  // from `fn` to the end of the return type
    Clauses clauses;
    Block body;
};

// `"entry" "main" "(" ")" "->" "ExitCode" NL clauses block`.
struct EntryDecl {
    Identifier name;
    TypeExpr return_type;
    Span header_span{};
    Clauses clauses;
    Block body;
};

struct FieldDecl {
    Identifier name;
    TypeExpr type;
    Span span{};
};

struct StructDecl {
    Identifier name;
    std::vector<FieldDecl> fields;
};

struct VariantDecl {
    Identifier name;
    std::optional<TypeExpr> payload;
    Span span{};
};

struct EnumDecl {
    Identifier name;
    std::vector<VariantDecl> variants;
};

// `"type" TypeName "=" "semantic" type`.
struct TypeDecl {
    Identifier name;
    TypeExpr base;
};

// `"case" STRING ":" NL stmt NL { stmt NL }`. `label` is the string literal
// token, quotes included.
struct TestCase {
    Span label{};
    std::vector<StmtPtr> body;
    Span span{};
};

// `"test" ValueName "{" NL { case } "}"`.
struct TestDecl {
    Identifier target;
    std::vector<TestCase> cases;
};

// `span` starts at `pub` when the item has it. `is_pub` is set only on `fn`,
// `struct`, `enum` and `type` items (the parser reports AZ-E0101 for any other
// `pub`); only `pub` items are visible to the other modules of a program, and a
// file checked on its own treats `pub` as a no-op (modules, M1).
struct Item {
    Span span{};
    std::variant<FnDecl, EntryDecl, StructDecl, EnumDecl, TypeDecl, TestDecl> node;
    bool is_pub = false;
    Span pub_span{};  // the `pub` token; empty when `is_pub` is false
};

// `"use" TypeName NL`: one imported module, kept in source order. `span` runs
// from `use` to the end of the module name; `module.span` is the name alone.
struct UseDecl {
    Identifier module;
    Span span{};
};

// `file = [ NL ] "module" TypeName NL { use } { item }`. `module_name` is empty
// when the module line is missing (the parser reported AZ-E0106). `uses` is in
// source order; the program loader (program.hpp) follows them, and a qualified
// name `M.x` of a used module is one Identifier spelled `M.x` (parser.hpp).
struct File {
    std::optional<Identifier> module_name;
    Span module_span{};
    std::vector<UseDecl> uses;
    std::vector<Item> items;
    Span span{};
};

// ---------------------------------------------------------------------------
// Helpers shared by the stages.

// `place = ValueName { "." ValueName | "[" expr "]" }` (§2).
bool is_place(const Expr& expr);

OperatorFamily family(BinaryOp op);
OperatorFamily family(UnaryOp op);
std::string_view spelling(BinaryOp op);
std::string_view spelling(UnaryOp op);
std::string_view spelling(PlaceOpKind kind);

}  // namespace azri::ast
