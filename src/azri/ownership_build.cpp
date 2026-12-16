#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <variant>
#include <vector>

#include "azri/ownership_internal.hpp"

// Builds one unit's control-flow graph in the evaluation order of reference
// §6.1: operands and arguments left to right, a receiver before its arguments,
// an assignment's target subexpressions, then its value, then the store.
namespace azri::ownership_detail {

namespace {

// The uses one argument or receiver produced, the root it passes as `mut`, and
// its span (the note of an AZ-E0609 on that root).
struct Position {
    std::size_t begin = 0;
    std::size_t end = 0;
    std::uint32_t mut_root = none;
    Span mut_span{};
};

bool contains(const std::vector<std::uint32_t>& values, std::uint32_t value) {
    for (const std::uint32_t candidate : values) {
        if (candidate == value) {
            return true;
        }
    }
    return false;
}

bool is_logical(ast::BinaryOp op) {
    return op == ast::BinaryOp::logical_and || op == ast::BinaryOp::logical_or;
}

// §5.6 derived references: the local `statement` declares when it is a `let`
// copying a reference in `reach` (`let s: Ref<T> = r`) or binding `ref`/`mut`
// of a place whose root is in `reach`; none otherwise.
std::uint32_t derived_from(const Context& ctx, const ast::Stmt& statement,
                           const std::vector<std::uint32_t>& reach) {
    const auto* binding = std::get_if<ast::LetStmt>(&statement.node);
    if (binding == nullptr || !binding->name || !binding->value) {
        return none;
    }
    const ast::Expr* source = &unparen(*binding->value);
    if (const auto* op = std::get_if<ast::PlaceOpExpr>(&source->node)) {
        if (op->kind == ast::PlaceOpKind::move || !op->operand || !ast::is_place(*op->operand)) {
            return none;
        }
        source = root_name(*op->operand);
    }
    const std::uint32_t local = source == nullptr ? none : ctx.local_of(*source);
    return local != none && contains(reach, local) ? declared_local(ctx, *binding) : none;
}

class Builder {
public:
    Builder(const Context& ctx, Unit& unit) : ctx_(ctx), unit_(unit) {}

    void clauses(const ast::Clauses& clauses);
    void start(const std::vector<ast::Param>* params);
    void stmts(const StmtList& list);

private:
    std::uint32_t new_block();
    void edge(std::uint32_t from, std::uint32_t to);
    void emit(EventKind kind, std::uint32_t index);
    std::uint32_t var_of(std::uint32_t local);
    void declare(std::uint32_t local);
    void bind(const StmtList& list, std::size_t from, Lock& lock) const;

    void stmt(const ast::Stmt& statement);
    void simple_stmt(const ast::Stmt& statement);
    void let_stmt(const ast::LetStmt& binding);
    void assign_stmt(const ast::AssignStmt& assign);
    void if_stmt(const ast::IfStmt& branch);
    void while_stmt(const ast::WhileStmt& loop);
    void for_stmt(const ast::ForStmt& each);
    void match_stmt(const ast::MatchStmt& match);

    void expr(const ast::Expr& e, Slot slot);
    void expr_node(const ast::Expr& e, Slot slot);
    void logical(const ast::BinaryExpr& binary);
    void call_expr(const std::vector<ast::Arg>& args, const ast::Expr* receiver,
                   const ast::Expr& whole);
    Position receiver_position(const ast::Expr& receiver, const ast::Expr& whole, CallPos at);
    Position argument(const ast::Expr& value, CallPos at, Slot slot);
    void mark_same_call(const std::vector<Position>& positions, std::uint32_t call);
    std::uint32_t mut_root(const ast::Expr& inner) const;
    void place_parts(const ast::Expr& place);
    std::uint32_t add_use(const ast::Expr& place, const ast::Expr& operand, UseKind kind,
                          Slot slot);
    void place_op(const ast::PlaceOpExpr& op, const ast::Expr& e, Slot slot);
    std::uint32_t new_lock(std::uint32_t root, bool is_mut, Span origin, CallPos owner);
    void acquire_unbound(std::uint32_t lock);

    const Context& ctx_;
    Unit& unit_;
    std::uint32_t current_ = 0;
    std::uint32_t next_loop_ = 0;
    std::uint32_t next_call_ = 0;
    std::vector<std::uint32_t> loops_;
    std::vector<const ast::Stmt*> stmt_stack_;
    // Unbound locks of each open statement. One a call took on an argument or
    // its receiver is released when that call returns (call_expr); the others
    // (a `for` collection, `match ref x`/`match mut x`) at the statement's end.
    std::vector<std::vector<std::uint32_t>> unbound_;
    std::vector<CallPos> calls_;
    // A `ref`/`mut` that is directly an argument or receiver, to its position.
    std::unordered_map<const ast::Expr*, CallPos> owners_;
    // The `ref`/`mut` initializer of the `let` being built, and the lock it
    // created; then the lock that `let` holds until its statement is bound.
    const ast::Expr* let_bound_ = nullptr;
    std::uint32_t let_lock_ = none;
    std::uint32_t pending_lock_ = none;
};

// ---------------------------------------------------------------------------
// Graph and variables.

std::uint32_t Builder::new_block() {
    unit_.blocks.emplace_back();
    return static_cast<std::uint32_t>(unit_.blocks.size() - 1);
}

void Builder::edge(std::uint32_t from, std::uint32_t to) {
    unit_.blocks[from].next.push_back(to);
}

void Builder::emit(EventKind kind, std::uint32_t index) {
    unit_.blocks[current_].events.push_back(Event{kind, index});
}

std::uint32_t Builder::var_of(std::uint32_t local) {
    const auto next = static_cast<std::uint32_t>(unit_.vars.size());
    return unit_.vars.try_emplace(local, next).first->second;
}

void Builder::declare(std::uint32_t local) {
    unit_.decl_loop[local] = loops_.empty() ? none : loops_.back();
    emit(EventKind::init, var_of(local));
}

// §5.6 live range of the `let`-bound `lock` held by `list[from]`: to the last
// statement of `list` mentioning its reference or a reference derived from it,
// transitively. A reference derived inside a nested block lives within a
// statement that already mentions its source.
void Builder::bind(const StmtList& list, std::size_t from, Lock& lock) const {
    lock.list = &list;
    lock.first = from;
    lock.last = from;
    lock.derived.clear();
    if (lock.ref_local == none) {
        return;
    }
    std::vector<std::uint32_t> reach{lock.ref_local};
    for (std::size_t k = from + 1; k < list.size(); ++k) {
        if (!list[k]) {
            continue;
        }
        bool hit = false;
        for (const std::uint32_t local : locals_in(ctx_, *list[k])) {
            hit = hit || contains(reach, local);
        }
        if (!hit) {
            continue;
        }
        lock.last = k;
        const std::uint32_t derived = derived_from(ctx_, *list[k], reach);
        if (derived != none && !contains(reach, derived)) {
            reach.push_back(derived);
            lock.derived.push_back(derived);
        }
    }
}

void Builder::clauses(const ast::Clauses& clauses) {
    current_ = new_block();
    unit_.roots.push_back(current_);
    unbound_.emplace_back();
    for (const ast::ContractClause& clause : clauses.requires_clauses) {
        if (clause.condition) {
            expr(*clause.condition, Slot::read);
        }
    }
    for (const ast::ContractClause& clause : clauses.ensures_clauses) {
        if (clause.condition) {
            expr(*clause.condition, Slot::read);
        }
    }
    for (const std::uint32_t lock : unbound_.back()) {
        emit(EventKind::release, lock);
    }
    unbound_.pop_back();
}

void Builder::start(const std::vector<ast::Param>* params) {
    current_ = new_block();
    unit_.roots.push_back(current_);
    if (params == nullptr) {
        return;
    }
    for (const ast::Param& param : *params) {
        const std::uint32_t local = declared_local(ctx_, param);
        if (local != none) {
            declare(local);
        }
    }
}

// ---------------------------------------------------------------------------
// Statements.

void Builder::stmts(const StmtList& list) {
    std::vector<std::uint32_t> bound;
    for (std::size_t k = 0; k < list.size(); ++k) {
        if (!list[k]) {
            continue;
        }
        unit_.positions[list[k].get()] = StmtPosition{&list, k};
        stmt(*list[k]);
        if (pending_lock_ != none) {
            bind(list, k, unit_.locks[pending_lock_]);
            bound.push_back(pending_lock_);
            pending_lock_ = none;
        }
        for (const std::uint32_t lock : bound) {
            if (unit_.locks[lock].last == k) {
                emit(EventKind::release, lock);
            }
        }
    }
}

void Builder::stmt(const ast::Stmt& statement) {
    stmt_stack_.push_back(&statement);
    unbound_.emplace_back();
    if (const auto* binding = std::get_if<ast::LetStmt>(&statement.node)) {
        let_stmt(*binding);
    } else if (const auto* assign = std::get_if<ast::AssignStmt>(&statement.node)) {
        assign_stmt(*assign);
    } else if (const auto* branch = std::get_if<ast::IfStmt>(&statement.node)) {
        if_stmt(*branch);
    } else if (const auto* loop = std::get_if<ast::WhileStmt>(&statement.node)) {
        while_stmt(*loop);
    } else if (const auto* each = std::get_if<ast::ForStmt>(&statement.node)) {
        for_stmt(*each);
    } else if (const auto* match = std::get_if<ast::MatchStmt>(&statement.node)) {
        match_stmt(*match);
    } else {
        simple_stmt(statement);
    }
    for (const std::uint32_t lock : unbound_.back()) {
        emit(EventKind::release, lock);
    }
    unbound_.pop_back();
    stmt_stack_.pop_back();
}

void Builder::simple_stmt(const ast::Stmt& statement) {
    if (const auto* back = std::get_if<ast::ReturnStmt>(&statement.node)) {
        if (back->value) {
            expr(*back->value, Slot::returned);
        }
        current_ = new_block();  // nothing reaches the code after a return
    } else if (const auto* expectation = std::get_if<ast::ExpectStmt>(&statement.node)) {
        if (expectation->condition) {
            expr(*expectation->condition, Slot::read);
        }
    } else if (const auto* plain = std::get_if<ast::ExprStmt>(&statement.node)) {
        if (plain->expr) {
            expr(*plain->expr, Slot::read);
            if (is_terminating_call(ctx_, *plain->expr)) {
                current_ = new_block();
            }
        }
    }
}

// A `let` adopts only the lock its own initializer created; the enclosing
// block (stmts) or single-statement arm (match_stmt) then binds it.
void Builder::let_stmt(const ast::LetStmt& binding) {
    const std::uint32_t local = binding.name ? declared_local(ctx_, binding) : none;
    std::uint32_t created = none;
    if (binding.value) {
        const ast::Expr& init = unparen(*binding.value);
        const auto* op = std::get_if<ast::PlaceOpExpr>(&init.node);
        const bool bound = local != none && op != nullptr &&
                           op->kind != ast::PlaceOpKind::move && op->operand &&
                           ast::is_place(*op->operand);
        let_bound_ = bound ? &init : nullptr;
        let_lock_ = none;
        expr(*binding.value, Slot::value);
        created = let_lock_;
        let_bound_ = nullptr;
        let_lock_ = none;
    }
    if (local != none) {
        unit_.lets.push_back(&binding);
        unit_.let_of[local] = &binding;
        declare(local);
    }
    if (created != none) {
        unit_.locks[created].ref_local = local;
        emit(EventKind::acquire, created);
        pending_lock_ = created;
    }
}

void Builder::assign_stmt(const ast::AssignStmt& assign) {
    const ast::Expr* target = assign.target ? &unparen(*assign.target) : nullptr;
    const bool is_place = target != nullptr && ast::is_place(*target);
    if (is_place) {
        place_parts(*target);
    } else if (target != nullptr) {
        expr(*target, Slot::read);
    }
    if (assign.value) {
        expr(*assign.value, Slot::value);
    }
    if (is_place) {
        const std::uint32_t use = add_use(*target, *target, UseKind::assign, Slot::read);
        if (use != none && unit_.uses[use].whole) {
            emit(EventKind::init, unit_.uses[use].var);
        }
    }
}

void Builder::if_stmt(const ast::IfStmt& branch) {
    if (branch.condition) {
        expr(*branch.condition, Slot::read);
    }
    const std::uint32_t fork = current_;
    current_ = new_block();
    edge(fork, current_);
    stmts(branch.then_block.stmts);
    const std::uint32_t then_end = current_;
    current_ = new_block();
    edge(fork, current_);
    if (branch.else_if) {
        stmt(*branch.else_if);
    } else if (branch.else_block) {
        stmts(branch.else_block->stmts);
    }
    const std::uint32_t else_end = current_;
    current_ = new_block();
    edge(then_end, current_);
    edge(else_end, current_);
}

void Builder::while_stmt(const ast::WhileStmt& loop) {
    const std::uint32_t head = new_block();
    edge(current_, head);
    current_ = head;
    loops_.push_back(next_loop_++);
    if (loop.condition) {
        expr(*loop.condition, Slot::read);
    }
    const std::uint32_t test = current_;
    current_ = new_block();
    edge(test, current_);
    stmts(loop.body.stmts);
    edge(current_, head);
    loops_.pop_back();
    current_ = new_block();
    edge(test, current_);
}

// §5.6: the `for` holds a `Ref` to its collection for the whole statement.
void Builder::for_stmt(const ast::ForStmt& each) {
    if (each.collection) {
        const ast::Expr& collection = unparen(*each.collection);
        if (ast::is_place(collection)) {
            place_parts(collection);
            const std::uint32_t use =
                add_use(collection, *each.collection, UseKind::read, Slot::read);
            if (use != none) {
                acquire_unbound(
                    new_lock(unit_.uses[use].local, false, each.collection->span, CallPos{}));
            }
        } else {
            expr(*each.collection, Slot::read);
        }
    }
    const std::uint32_t head = new_block();
    edge(current_, head);
    loops_.push_back(next_loop_++);
    current_ = new_block();
    edge(head, current_);
    const std::uint32_t variable = declared_local(ctx_, each);
    if (variable != none) {
        declare(variable);
    }
    stmts(each.body.stmts);
    edge(current_, head);
    loops_.pop_back();
    current_ = new_block();
    edge(head, current_);
}

void Builder::match_stmt(const ast::MatchStmt& match) {
    if (match.scrutinee) {
        expr(*match.scrutinee, Slot::scrutinee);
    }
    const std::uint32_t fork = current_;
    std::vector<std::uint32_t> ends;
    for (const ast::MatchArm& arm : match.arms) {
        current_ = new_block();
        edge(fork, current_);
        if (arm.pattern.binder) {
            const std::uint32_t local = declared_local(ctx_, *arm.pattern.binder);
            if (local != none) {
                declare(local);
            }
        }
        if (const auto* block = std::get_if<ast::Block>(&arm.body)) {
            stmts(block->stmts);
        } else if (const auto* single = std::get_if<ast::StmtPtr>(&arm.body)) {
            if (*single) {
                stmt(**single);
            }
            // A `let` reference as the whole arm lives to the end of the arm.
            if (pending_lock_ != none) {
                emit(EventKind::release, pending_lock_);
                pending_lock_ = none;
            }
        }
        ends.push_back(current_);
    }
    current_ = new_block();
    if (ends.empty()) {
        edge(fork, current_);
    }
    for (const std::uint32_t end : ends) {
        edge(end, current_);
    }
}

// ---------------------------------------------------------------------------
// Expressions.

void Builder::expr(const ast::Expr& e, Slot slot) {
    const ast::Expr& inner = unparen(e);
    if (ast::is_place(inner)) {
        place_parts(inner);
        add_use(inner, e, slot == Slot::read ? UseKind::read : UseKind::consume, slot);
        return;
    }
    expr_node(inner, slot);
}

void Builder::expr_node(const ast::Expr& e, Slot slot) {
    if (const auto* call = std::get_if<ast::CallExpr>(&e.node)) {
        call_expr(call->args, nullptr, e);
    } else if (const auto* variant = std::get_if<ast::VariantExpr>(&e.node)) {
        if (variant->payload) {
            expr(*variant->payload, Slot::value);
        }
    } else if (const auto* static_call = std::get_if<ast::StaticCallExpr>(&e.node)) {
        call_expr(static_call->args, nullptr, e);
    } else if (const auto* literal = std::get_if<ast::StructLiteralExpr>(&e.node)) {
        for (const ast::FieldInit& field : literal->fields) {
            if (field.value) {
                expr(*field.value, Slot::value);
            }
        }
    } else if (const auto* field = std::get_if<ast::FieldExpr>(&e.node)) {
        if (field->base) {
            expr(*field->base, Slot::read);
        }
    } else if (const auto* method = std::get_if<ast::MethodCallExpr>(&e.node)) {
        call_expr(method->args, method->receiver.get(), e);
    } else if (const auto* index = std::get_if<ast::IndexExpr>(&e.node)) {
        if (index->base) {
            expr(*index->base, Slot::read);
        }
        if (index->index) {
            expr(*index->index, Slot::read);
        }
    } else if (const auto* unary = std::get_if<ast::UnaryExpr>(&e.node)) {
        if (unary->operand) {
            expr(*unary->operand, Slot::read);
        }
    } else if (const auto* binary = std::get_if<ast::BinaryExpr>(&e.node)) {
        if (is_logical(binary->op)) {
            logical(*binary);
        } else {
            if (binary->lhs) {
                expr(*binary->lhs, Slot::read);
            }
            if (binary->rhs) {
                expr(*binary->rhs, Slot::read);
            }
        }
    } else if (const auto* op = std::get_if<ast::PlaceOpExpr>(&e.node)) {
        place_op(*op, e, slot);
    } else if (const auto* attempt = std::get_if<ast::TryExpr>(&e.node)) {
        if (attempt->operand) {
            expr(*attempt->operand, slot);
        }
    }
}

// `&&` and `||` short-circuit: the right operand may not run.
void Builder::logical(const ast::BinaryExpr& binary) {
    if (binary.lhs) {
        expr(*binary.lhs, Slot::read);
    }
    const std::uint32_t fork = current_;
    current_ = new_block();
    edge(fork, current_);
    if (binary.rhs) {
        expr(*binary.rhs, Slot::read);
    }
    const std::uint32_t right_end = current_;
    current_ = new_block();
    edge(right_end, current_);
    edge(fork, current_);
}

void Builder::call_expr(const std::vector<ast::Arg>& args, const ast::Expr* receiver,
                        const ast::Expr& whole) {
    const std::uint32_t id = next_call_++;
    std::vector<Position> positions;
    std::uint32_t position = 0;
    if (receiver != nullptr) {
        positions.push_back(receiver_position(*receiver, whole, CallPos{id, position}));
        ++position;
    }
    // §5.5: a built-in that only reads its arguments never consumes them.
    const Signature* signature = ctx_.typed.call(whole);
    const Slot slot = signature != nullptr && signature->function == nullptr &&
                              reads_arguments(signature->op)
                          ? Slot::read
                          : Slot::value;
    for (const ast::Arg& arg : args) {
        // The converter of `map_error` is a reference to a function or variant.
        if (arg.value && ctx_.typed.converters.count(arg.value.get()) == 0) {
            positions.push_back(argument(*arg.value, CallPos{id, position}, slot));
        }
        ++position;
    }
    mark_same_call(positions, id);
    // §5.6: no call result holds a reference (AZ-E0606), so the references this
    // call took on its arguments and receiver end when it returns.
    if (!unbound_.empty()) {
        std::vector<std::uint32_t>& open = unbound_.back();
        std::size_t kept = 0;
        for (const std::uint32_t lock : open) {
            if (unit_.locks[lock].owner.call == id) {
                emit(EventKind::release, lock);
            } else {
                open[kept++] = lock;
            }
        }
        open.resize(kept);
    }
}

// A consuming receiver (`ok_or`, `map_error`) is a consuming position; a
// mutating one (`add`, `pop`) is an implicit `Mut` of its root (§5.5, §5.6).
Position Builder::receiver_position(const ast::Expr& receiver, const ast::Expr& whole,
                                    CallPos at) {
    Position out{unit_.uses.size(), 0, none, receiver.span};
    const Signature* signature = ctx_.typed.call(whole);
    const ast::Expr& inner = unparen(receiver);
    owners_[&inner] = at;
    calls_.push_back(at);
    const bool special =
        signature != nullptr && (signature->mutating || signature->consumes_receiver);
    if (special && ast::is_place(inner)) {
        place_parts(inner);
        const bool mutating = signature->mutating;
        const std::uint32_t use = add_use(inner, receiver,
                                          mutating ? UseKind::mut_receiver : UseKind::consume,
                                          mutating ? Slot::read : Slot::receiver);
        if (use != none) {
            unit_.uses[use].derefs = signature->receiver_derefs;
            if (mutating) {
                out.mut_root = unit_.uses[use].local;
                acquire_unbound(new_lock(out.mut_root, true, receiver.span, at));
            }
        }
    } else {
        expr(receiver, Slot::read);
        out.mut_root = mut_root(inner);
    }
    calls_.pop_back();
    out.end = unit_.uses.size();
    return out;
}

Position Builder::argument(const ast::Expr& value, CallPos at, Slot slot) {
    const ast::Expr& inner = unparen(value);
    const auto* op = std::get_if<ast::PlaceOpExpr>(&inner.node);
    const Span from = op != nullptr ? Span{op->keyword_span.start, inner.span.end} : inner.span;
    Position out{unit_.uses.size(), 0, none, from};
    owners_[&inner] = at;
    calls_.push_back(at);
    expr(value, slot);
    calls_.pop_back();
    out.end = unit_.uses.size();
    out.mut_root = mut_root(inner);
    return out;
}

// §5.6 same-call exclusivity: one AZ-E0609 per call and root, at the first
// mention of the root in another argument or the receiver that is not a read
// leaving no reference into the root live while the call runs (same_call_read).
void Builder::mark_same_call(const std::vector<Position>& positions, std::uint32_t call) {
    std::vector<std::uint32_t> reported;
    for (std::size_t p = 0; p < positions.size(); ++p) {
        const std::uint32_t root = positions[p].mut_root;
        if (root == none || contains(reported, root)) {
            continue;
        }
        for (std::size_t q = 0; q < positions.size() && !contains(reported, root); ++q) {
            for (std::size_t k = positions[q].begin; q != p && k < positions[q].end; ++k) {
                Use& use = unit_.uses[k];
                const auto owner = owners_.find(use.place);
                const bool direct = owner != owners_.end() && owner->second.call == call;
                if (use.local == root && !same_call_read(ctx_, use, call, direct)) {
                    use.same_call = true;
                    use.same_call_mut = positions[p].mut_span;
                    reported.push_back(root);
                    break;
                }
            }
        }
    }
}

std::uint32_t Builder::mut_root(const ast::Expr& inner) const {
    const auto* op = std::get_if<ast::PlaceOpExpr>(&inner.node);
    if (op == nullptr || op->kind != ast::PlaceOpKind::mut || !op->operand ||
        !ast::is_place(*op->operand)) {
        return none;
    }
    const ast::Expr* root = root_name(*op->operand);
    return root == nullptr ? none : ctx_.local_of(*root);
}

// The index expressions inside a place, left to right; they are reads.
void Builder::place_parts(const ast::Expr& place) {
    if (const auto* field = std::get_if<ast::FieldExpr>(&place.node)) {
        if (field->base) {
            place_parts(*field->base);
        }
    } else if (const auto* index = std::get_if<ast::IndexExpr>(&place.node)) {
        if (index->base) {
            place_parts(*index->base);
        }
        if (index->index) {
            expr(*index->index, Slot::read);
        }
    }
}

std::uint32_t Builder::add_use(const ast::Expr& place, const ast::Expr& operand, UseKind kind,
                               Slot slot) {
    const ast::Expr* root = root_name(place);
    const std::uint32_t local = root != nullptr ? ctx_.local_of(*root) : none;
    if (local == none) {
        return none;
    }
    Use use;
    use.root = root;
    use.place = &place;
    use.operand = &operand;
    use.stmt = stmt_stack_.empty() ? nullptr : stmt_stack_.back();
    use.local = local;
    use.var = var_of(local);
    use.loop = loops_.empty() ? none : loops_.back();
    use.kind = kind;
    use.slot = slot;
    use.whole = root == &place;
    use.calls = calls_;
    unit_.uses.push_back(std::move(use));
    const auto index = static_cast<std::uint32_t>(unit_.uses.size() - 1);
    emit(EventKind::use, index);
    return index;
}

void Builder::place_op(const ast::PlaceOpExpr& op, const ast::Expr& e, Slot slot) {
    if (!op.operand) {
        return;
    }
    if (!ast::is_place(*op.operand)) {
        expr(*op.operand, Slot::read);  // AZ-E0611, already reported by the parser
        return;
    }
    const ast::Expr& place = *op.operand;
    place_parts(place);
    const UseKind kind = op.kind == ast::PlaceOpKind::move ? UseKind::move
                         : op.kind == ast::PlaceOpKind::ref ? UseKind::ref
                                                             : UseKind::mut;
    // Only a `match` scrutinee keeps its slot: there `ref` selects the match mode.
    const std::uint32_t use =
        add_use(place, e, kind, slot == Slot::scrutinee ? Slot::scrutinee : Slot::read);
    if (use == none || kind == UseKind::move) {
        return;
    }
    const std::uint32_t root = unit_.uses[use].local;
    const bool is_mut = kind == UseKind::mut;
    if (&e == let_bound_) {
        let_lock_ = new_lock(root, is_mut, e.span, CallPos{});
        return;
    }
    const auto owner = owners_.find(&e);
    acquire_unbound(new_lock(root, is_mut, e.span,
                             owner == owners_.end() ? CallPos{} : owner->second));
}

std::uint32_t Builder::new_lock(std::uint32_t root, bool is_mut, Span origin, CallPos owner) {
    Lock lock;
    lock.root = root;
    lock.is_mut = is_mut;
    lock.origin = origin;
    lock.owner = owner;
    unit_.locks.push_back(lock);
    return static_cast<std::uint32_t>(unit_.locks.size() - 1);
}

void Builder::acquire_unbound(std::uint32_t lock) {
    emit(EventKind::acquire, lock);
    if (!unbound_.empty()) {
        unbound_.back().push_back(lock);
    }
}

}  // namespace

Unit build_callable(const Context& ctx, const std::vector<ast::Param>* params,
                    const ast::Clauses& clauses, const ast::Block& body) {
    Unit unit;
    Builder builder(ctx, unit);
    builder.clauses(clauses);
    builder.start(params);
    builder.stmts(body.stmts);
    return unit;
}

Unit build_case(const Context& ctx, const ast::TestCase& test_case) {
    Unit unit;
    Builder builder(ctx, unit);
    builder.start(nullptr);
    builder.stmts(test_case.body);
    return unit;
}

}  // namespace azri::ownership_detail
