#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/resolve.hpp"
#include "azri/source.hpp"
#include "azri/typecheck.hpp"

// Shared by ownership*.cpp; not part of the interface (see ownership.hpp).
//
// Each fn, entry and test case is one Unit. The builder (ownership_build.cpp)
// walks it once in the evaluation order of reference §6.1 and produces a
// control-flow graph whose blocks hold events: every occurrence of a local is
// one Use, `let`, a whole assignment, a parameter, a binder and a `for`
// variable are Inits, and every reference is a Lock acquired and released at
// the ends of its §5.6 live range. The flow pass (ownership_flow.cpp) runs the
// forward data-flow over that graph to a fixed point; the rules
// (ownership_rules.cpp, ownership_fix.cpp) turn uses and flow facts into
// candidate diagnostics, and ownership.cpp reports one code per site.
namespace azri::ownership_detail {

inline constexpr std::uint32_t none = no_index;

using StmtList = std::vector<ast::StmtPtr>;

// The checked program; every lookup skips the error type, so a node whose type
// could not be computed never produces a second diagnostic.
struct Context {
    const SourceFile& source;
    const ResolvedProgram& program;
    const TypedProgram& typed;

    // The local a NameExpr names, or none.
    std::uint32_t local_of(const ast::Expr& expr) const;
    // Null when unknown or the error type.
    const Type* local_type(std::uint32_t local) const;
    const Type* type_of(const ast::Expr& expr) const;
};

template <typename Node>
std::uint32_t declared_local(const Context& ctx, const Node& node) {
    const Local* local = ctx.program.local(node);
    return local == nullptr ? none : static_cast<std::uint32_t>(local - ctx.program.locals.data());
}

// The expression inside any number of parentheses.
const ast::Expr& unparen(const ast::Expr& expr);
// The NameExpr that starts a place (§2 `place`); null for another expression.
const ast::Expr* root_name(const ast::Expr& place);
// An expression statement calling a built-in that ends control flow (§4.6):
// `panic` or `exit`.
bool is_terminating_call(const Context& ctx, const ast::Expr& expr);
// §5.2 "returns": `return`, `panic(...)`, `exit(...)`, an `if` with `else` whose
// branches all return, a `match` whose arms all return.
bool returns(const Context& ctx, const ast::Stmt& stmt);

using ExprFn = std::function<void(const ast::Expr&)>;
using StmtFn = std::function<void(const ast::Stmt&)>;
// Pre-order walks over a whole subtree, nested statements included.
void visit_expr(const ast::Expr& expr, const ExprFn& on_expr);
void visit_stmt(const ast::Stmt& stmt, const StmtFn& on_stmt, const ExprFn& on_expr);
// Every occurrence of a local in `stmt`, repeats kept, in source order.
std::vector<std::uint32_t> locals_in(const Context& ctx, const ast::Stmt& stmt);
bool mentions(const Context& ctx, const ast::Stmt& stmt, std::uint32_t local);

// How an occurrence of a local is used (§5.5 consuming and read positions).
enum class UseKind : std::uint8_t {
    read,          // a read position
    consume,       // a place in a consuming position, written without `move`
    move,          // the operand of `move`
    ref,           // the operand of `ref`
    mut,           // the operand of `mut`
    assign,        // an assignment target, whole or part
    mut_receiver,  // the receiver of a mutating method: an implicit `Mut`
};

// The position an expression is evaluated in.
enum class Slot : std::uint8_t { read, value, receiver, scrutinee, returned };

// One argument or the receiver (position 0 of a method) of one call.
struct CallPos {
    std::uint32_t call = none;
    std::uint32_t position = none;
};

struct Use {
    const ast::Expr* root = nullptr;     // the NameExpr naming the local
    const ast::Expr* place = nullptr;    // the whole place, the root included
    const ast::Expr* operand = nullptr;  // the slot's expression, or the PlaceOpExpr
    const ast::Stmt* stmt = nullptr;     // innermost statement; null in a clause
    std::uint32_t local = none;
    std::uint32_t var = none;   // dense index of the local inside its Unit
    std::uint32_t loop = none;  // innermost loop
    UseKind kind = UseKind::read;
    Slot slot = Slot::read;
    bool whole = false;       // the place is the bare variable
    bool derefs = false;      // a receiver dereferenced one level (§4.4)
    bool same_call = false;   // AZ-E0609
    Span same_call_mut{};     // AZ-E0609: the `mut` operand or mutating receiver
    bool marks_move = false;  // a valid `move` (set by mark_moves)
    std::vector<CallPos> calls;  // enclosing call positions, outermost first
};

// A reference rooted at `root` (§5.6). An unbound one that is an argument or a
// receiver (`owner` set) lives until its call returns; another unbound one (a
// `for` collection, a `match ref` scrutinee) to the end of its statement; a
// `let`-bound one holds `list[first]` and lives to the end of
// `list[last]`, the last statement of that block mentioning `ref_local` or a
// reference derived from it there (`derived`, transitively). A `let`-bound one
// that is a single-statement `match` arm lives to the end of that arm and has
// no `list`.
struct Lock {
    std::uint32_t root = none;
    bool is_mut = false;
    Span origin{};
    CallPos owner{};  // set when it is directly an argument or receiver of a call
    std::uint32_t ref_local = none;
    std::vector<std::uint32_t> derived;  // `let`s of that block derived from `ref_local`
    const StmtList* list = nullptr;
    std::size_t first = 0;
    std::size_t last = 0;
};

enum class EventKind : std::uint8_t { use, init, acquire, release };

// `index`: a Use for `use`, a dense variable for `init`, a Lock otherwise.
struct Event {
    EventKind kind = EventKind::use;
    std::uint32_t index = 0;
};

struct BasicBlock {
    std::vector<Event> events;
    std::vector<std::uint32_t> next;
};

struct StmtPosition {
    const StmtList* list = nullptr;
    std::size_t index = 0;
};

struct Unit {
    std::vector<BasicBlock> blocks;
    std::vector<std::uint32_t> roots;  // the clause entry and the body entry
    std::vector<Use> uses;
    std::vector<Lock> locks;
    std::vector<const ast::LetStmt*> lets;
    std::unordered_map<std::uint32_t, const ast::LetStmt*> let_of;
    std::unordered_map<std::uint32_t, std::uint32_t> decl_loop;  // local to its innermost loop
    std::unordered_map<std::uint32_t, std::uint32_t> vars;       // local to dense variable
    std::unordered_map<const ast::Stmt*, StmtPosition> positions;
};

// ownership_build.cpp. `params` is null for an entry.
Unit build_callable(const Context& ctx, const std::vector<ast::Param>* params,
                    const ast::Clauses& clauses, const ast::Block& body);
Unit build_case(const Context& ctx, const ast::TestCase& test_case);

// ownership_flow.cpp. Facts at the moment a use is evaluated. `extra_move`
// treats one more use as a `move` (none for the real program).
struct UseFacts {
    bool reached = false;
    std::uint32_t moved_by = none;     // the moving use when maybe moved
    std::vector<std::uint32_t> locks;  // live locks on the use's local
};
std::vector<UseFacts> run_flow(const Unit& unit, std::uint32_t extra_move);
bool use_after_move(const Use& use, const UseFacts& facts);
std::size_t count_use_after_move(const Unit& unit, const std::vector<UseFacts>& facts);

// ownership_rules.cpp and ownership_fix.cpp.
struct Candidate {
    std::string code;
    Span span{};
    std::vector<Note> notes;
    std::optional<Fix> fix;
    std::string message;  // empty: the catalog meaning of `code`
};
using Candidates = std::vector<Candidate>;

Candidate make_candidate(std::string code, Span span, std::optional<Fix> fix = std::nullopt,
                         std::vector<Note> notes = {});
std::string_view message(std::string_view code);
// A whole `let` local or by-value parameter of non-reference type, declared in
// the innermost loop of the use (§5.5 `move` requirements).
bool movable(const Context& ctx, const Unit& unit, const Use& use);
void mark_moves(const Context& ctx, Unit& unit);
// §5.6 same-call exclusivity: a mention of the `mut` root in another argument
// or the receiver of call `call` that leaves no reference into the root live
// while that call runs. `direct`: the place is itself that argument or receiver.
bool same_call_read(const Context& ctx, const Use& use, std::uint32_t call, bool direct);
std::vector<Candidates> check_uses(const Context& ctx, const Unit& unit,
                                   const std::vector<UseFacts>& facts);
Candidates check_let(const Context& ctx, const ast::LetStmt& binding);

Fix insert_fix(std::string title, std::vector<std::pair<std::uint32_t, std::string>> inserts);
Fix delete_fix(std::string title, Span span);
// The AZ-E0607/AZ-E0608 fix of §5.6 for a use blocked by the `let`-bound `lock`.
std::optional<Fix> statement_move_fix(const Context& ctx, const Unit& unit, const Use& use,
                                      const Lock& lock);

}  // namespace azri::ownership_detail
