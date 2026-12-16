#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "azri/ownership_internal.hpp"

// The per-use rules of reference §5.5 and §5.6: consuming positions and
// `move` (AZ-E0602, AZ-E0603), mutable roots and writes through references
// (AZ-E0604, AZ-E0605), rebinding (AZ-E0610), redundant `ref` (AZ-E0612), and
// the flow facts turned into AZ-E0601, AZ-E0607, AZ-E0608 and AZ-E0609.
namespace azri::ownership_detail {

namespace {

bool is_tag(const Type* type, TypeTag tag) {
    return type != nullptr && type->tag == tag;
}

bool is_reference(const Type* type) {
    return is_tag(type, TypeTag::ref) || is_tag(type, TypeTag::mut);
}

const ast::Expr* base_of(const ast::Expr& place) {
    if (const auto* field = std::get_if<ast::FieldExpr>(&place.node)) {
        return field->base.get();
    }
    if (const auto* index = std::get_if<ast::IndexExpr>(&place.node)) {
        return index->base.get();
    }
    return nullptr;
}

// `move `, `ref ` or `mut ` with the space before its operand.
Span keyword_span(const Use& use) {
    const auto* op = std::get_if<ast::PlaceOpExpr>(&use.operand->node);
    const std::uint32_t start = op != nullptr ? op->keyword_span.start : use.operand->span.start;
    return Span{start, use.place->span.start};
}

// §5.6: what a live `Ref` forbids on its root.
bool changes(UseKind kind) {
    return kind == UseKind::move || kind == UseKind::mut || kind == UseKind::assign ||
           kind == UseKind::mut_receiver;
}

class UseRules {
public:
    UseRules(const Context& ctx, const Unit& unit, const std::vector<UseFacts>& facts)
        : ctx_(ctx), unit_(unit), facts_(facts), baseline_(count_use_after_move(unit, facts)) {}

    Candidates check(std::uint32_t index) const;

private:
    void locked(const Use& use, const UseFacts& fact, Candidates& out) const;
    void consume(std::uint32_t index, Candidates& out) const;
    std::optional<Fix> consume_fix(std::uint32_t index, const Type& type) const;
    std::optional<Fix> mut_fix(const Use& use, const UseFacts& fact) const;
    bool let_range_free(const Use& use) const;
    bool creates_use_after_move(std::uint32_t index) const;
    bool movable_return(const Use& use) const;
    bool has_mut_lock(const UseFacts& fact) const;
    void check_move(const Use& use, Candidates& out) const;
    void check_ref(const Use& use, Candidates& out) const;
    void check_mut(const Use& use, Candidates& out) const;
    void check_assign(const Use& use, Candidates& out) const;
    void check_write(const Use& use, Candidates& out) const;

    const Context& ctx_;
    const Unit& unit_;
    const std::vector<UseFacts>& facts_;
    std::size_t baseline_;
};

Candidates UseRules::check(std::uint32_t index) const {
    Candidates out;
    const Use& use = unit_.uses[index];
    const UseFacts& fact = facts_[index];
    if (!fact.reached) {
        return out;
    }
    if (use_after_move(use, fact)) {
        const Use& mover = unit_.uses[fact.moved_by];
        out.push_back(make_candidate("AZ-E0601", use.root->span, std::nullopt,
                                     {Note{"moved here", mover.operand->span}}));
    }
    locked(use, fact, out);
    if (use.same_call) {
        // The catalog's `x` is the root's own name; the note marks the `mut`.
        const auto* root = std::get_if<ast::NameExpr>(&use.root->node);
        const std::string name = root != nullptr ? root->name.name : std::string("x");
        Candidate found = make_candidate(
            "AZ-E0609", use.root->span, std::nullopt,
            {Note{"`" + name + "` is passed as `mut` here", use.same_call_mut}});
        found.message =
            "`mut " + name + "` together with another use of `" + name + "` in one call";
        out.push_back(std::move(found));
    }
    switch (use.kind) {
    case UseKind::read:
        break;
    case UseKind::consume:
        consume(index, out);
        break;
    case UseKind::move:
        check_move(use, out);
        break;
    case UseKind::ref:
        check_ref(use, out);
        break;
    case UseKind::mut:
        check_mut(use, out);
        break;
    case UseKind::assign:
        check_assign(use, out);
        break;
    case UseKind::mut_receiver:
        check_write(use, out);
        break;
    }
    return out;
}

// §5.6 whole-variable lock: a live `Ref` forbids changing its root, a live
// `Mut` forbids any other use of it.
void UseRules::locked(const Use& use, const UseFacts& fact, Candidates& out) const {
    const Lock* shared = nullptr;
    const Lock* exclusive = nullptr;
    for (const std::uint32_t id : fact.locks) {
        const Lock& lock = unit_.locks[id];
        if (lock.is_mut) {
            exclusive = exclusive == nullptr ? &lock : exclusive;
        } else if (changes(use.kind) && shared == nullptr) {
            shared = &lock;
        }
    }
    if (shared == nullptr && exclusive == nullptr) {
        return;
    }
    std::optional<Fix> fix;
    if (fact.locks.size() == 1 && unit_.locks[fact.locks.front()].list != nullptr) {
        fix = statement_move_fix(ctx_, unit_, use, unit_.locks[fact.locks.front()]);
    }
    if (shared != nullptr) {
        out.push_back(make_candidate("AZ-E0607", use.place->span, fix,
                                     {Note{"the `Ref` is live from here", shared->origin}}));
    }
    if (exclusive != nullptr) {
        out.push_back(make_candidate("AZ-E0608", use.place->span, fix,
                                     {Note{"the `Mut` is live from here", exclusive->origin}}));
    }
}

// §5.5: a non-copy place in a consuming position needs `move`; `return name`
// of a whole local or by-value parameter moves implicitly. A consuming
// receiver reached through a handle consumes the referent.
void UseRules::consume(std::uint32_t index, Candidates& out) const {
    const Use& use = unit_.uses[index];
    const Type* type = ctx_.type_of(*use.place);
    if (type == nullptr || (use.slot == Slot::returned && movable_return(use))) {
        return;
    }
    const Type* consumed = type;
    if (use.derefs && is_handle(*type)) {
        consumed = &type->args.front();
    }
    if (consumed->tag == TypeTag::error || ctx_.typed.is_copy(*consumed)) {
        return;
    }
    out.push_back(make_candidate("AZ-E0602", use.operand->span, consume_fix(index, *type)));
}

std::optional<Fix> UseRules::consume_fix(std::uint32_t index, const Type& type) const {
    const Use& use = unit_.uses[index];
    const UseFacts& fact = facts_[index];
    if (use.whole && type.tag == TypeTag::mut) {
        if (use.slot == Slot::receiver) {
            return std::nullopt;
        }
        return mut_fix(use, fact);
    }
    if (use.derefs) {
        return std::nullopt;
    }
    if (fact.locks.empty() && use.whole && use.operand == use.place &&
        movable(ctx_, unit_, use) && !creates_use_after_move(index)) {
        const Span at = use.place->span;
        if (use.slot == Slot::receiver) {
            return insert_fix("insert `move `", {{at.start, "(move "}, {at.end, ")"}});
        }
        return insert_fix("insert `move `", {{at.start, "move "}});
    }
    // STD-5: a List or Dictionary takes `.clone()` when its element types hold no Own.
    const bool collection = (type.tag == TypeTag::vector || type.tag == TypeTag::dictionary) &&
                            !held_own(ctx_.typed, type);
    if ((type.tag == TypeTag::string || type.tag == TypeTag::bytes ||
         type.tag == TypeTag::shared || collection) &&
        !has_mut_lock(fact)) {
        return insert_fix("append `.clone()`", {{use.operand->span.end, ".clone()"}});
    }
    return std::nullopt;
}

// §5.5: a bare `Mut` is reborrowed with `mut `. The new reference must meet
// no other mention of the variable while it is live.
std::optional<Fix> UseRules::mut_fix(const Use& use, const UseFacts& fact) const {
    if (!fact.locks.empty() || use.stmt == nullptr || use.operand != use.place) {
        return std::nullopt;
    }
    const std::vector<std::uint32_t> found = locals_in(ctx_, *use.stmt);
    if (std::count(found.begin(), found.end(), use.local) != 1) {
        return std::nullopt;
    }
    const auto* binding = std::get_if<ast::LetStmt>(&use.stmt->node);
    if (binding != nullptr && binding->value && &unparen(*binding->value) == use.place &&
        !let_range_free(use)) {
        return std::nullopt;
    }
    return insert_fix("insert `mut `", {{use.place->span.start, "mut "}});
}

// The fixed `let r: Mut<T> = mut x` would lock `x` up to the last statement of
// its block mentioning `r`; none of those may mention `x`.
bool UseRules::let_range_free(const Use& use) const {
    const auto found = unit_.positions.find(use.stmt);
    if (found == unit_.positions.end()) {
        return false;
    }
    const StmtList& list = *found->second.list;
    const std::size_t at = found->second.index;
    const std::uint32_t bound = declared_local(ctx_, std::get<ast::LetStmt>(use.stmt->node));
    if (bound == none) {
        return true;
    }
    std::size_t last = at;
    for (std::size_t k = at + 1; k < list.size(); ++k) {
        if (list[k] && mentions(ctx_, *list[k], bound)) {
            last = k;
        }
    }
    for (std::size_t k = at + 1; k <= last; ++k) {
        if (list[k] && mentions(ctx_, *list[k], use.local)) {
            return false;
        }
    }
    return true;
}

// Reruns the flow pass as if `move ` were written at this use.
bool UseRules::creates_use_after_move(std::uint32_t index) const {
    return count_use_after_move(unit_, run_flow(unit_, index)) > baseline_;
}

bool UseRules::movable_return(const Use& use) const {
    const LocalKind kind = ctx_.program.locals[use.local].kind;
    return use.whole &&
           (kind == LocalKind::let || kind == LocalKind::parameter ||
            kind == LocalKind::pattern_binder) &&
           !is_reference(ctx_.local_type(use.local));
}

bool UseRules::has_mut_lock(const UseFacts& fact) const {
    for (const std::uint32_t id : fact.locks) {
        if (unit_.locks[id].is_mut) {
            return true;
        }
    }
    return false;
}

// §5.5 `move` requirements; a valid one is marked by mark_moves.
void UseRules::check_move(const Use& use, Candidates& out) const {
    const Type* type = ctx_.type_of(*use.place);
    if (use.marks_move || type == nullptr || ctx_.local_type(use.local) == nullptr) {
        return;
    }
    std::optional<Fix> fix;
    const bool ref_binder = ctx_.program.locals[use.local].kind == LocalKind::pattern_binder &&
                            is_reference(ctx_.local_type(use.local));
    if (ctx_.typed.is_copy(*type) && !ref_binder) {
        fix = delete_fix("delete `move `", keyword_span(use));
    }
    out.push_back(make_candidate("AZ-E0603", use.operand->span, fix));
}

// §5.6 reborrowing: `ref p` on a whole `Ref<U>` variable is redundant, except
// as a `match` scrutinee, where `ref` selects the match mode.
void UseRules::check_ref(const Use& use, Candidates& out) const {
    if (use.whole && use.slot != Slot::scrutinee &&
        is_tag(ctx_.local_type(use.local), TypeTag::ref)) {
        out.push_back(make_candidate("AZ-E0612", use.operand->span,
                                     delete_fix("delete `ref `", keyword_span(use))));
    }
}

void UseRules::check_mut(const Use& use, Candidates& out) const {
    const Type* local = ctx_.local_type(use.local);
    if (use.whole && is_tag(local, TypeTag::ref)) {
        out.push_back(make_candidate("AZ-E0605", use.operand->span));
        return;
    }
    if (use.whole && is_tag(local, TypeTag::mut)) {
        return;  // a reborrow
    }
    check_write(use, out);
}

// §5.6 no rebinding: a whole `Ref`/`Mut` variable is never assigned.
void UseRules::check_assign(const Use& use, Candidates& out) const {
    const Type* local = ctx_.local_type(use.local);
    if (local == nullptr) {
        return;
    }
    if (use.whole && is_reference(local)) {
        out.push_back(make_candidate("AZ-E0610", use.place->span));
        return;
    }
    check_write(use, out);
}

// §5.5: a write needs a mutable root (a `let mut` local, or a path through a
// `Mut`); a path through a `Ref` or `Shared` is AZ-E0605.
void UseRules::check_write(const Use& use, Candidates& out) const {
    bool through_mut = false;
    for (const ast::Expr* node = use.place; node != use.root;) {
        const ast::Expr* base = base_of(*node);
        const Type* type = base != nullptr ? ctx_.type_of(*base) : nullptr;
        if (type == nullptr) {
            return;
        }
        if (type->tag == TypeTag::ref || type->tag == TypeTag::shared) {
            out.push_back(make_candidate("AZ-E0605", use.place->span));
            return;
        }
        through_mut = through_mut || type->tag == TypeTag::mut;
        node = base;
    }
    if (use.derefs) {
        const Type* type = ctx_.type_of(*use.place);
        if (type == nullptr) {
            return;
        }
        if (type->tag == TypeTag::ref || type->tag == TypeTag::shared) {
            out.push_back(make_candidate("AZ-E0605", use.place->span));
            return;
        }
        through_mut = through_mut || type->tag == TypeTag::mut;
    }
    const Local& local = ctx_.program.locals[use.local];
    if (through_mut || (local.kind == LocalKind::let && local.is_mut)) {
        return;
    }
    std::optional<Fix> fix;
    const auto binding = unit_.let_of.find(use.local);
    if (local.kind == LocalKind::let && binding != unit_.let_of.end() &&
        !is_reference(ctx_.local_type(use.local))) {
        fix = insert_fix("insert `mut `", {{binding->second->name_span.start, "mut "}});
    }
    out.push_back(make_candidate("AZ-E0604", use.place->span, fix));
}

}  // namespace

Candidate make_candidate(std::string code, Span span, std::optional<Fix> fix,
                         std::vector<Note> notes) {
    Candidate out;
    out.code = std::move(code);
    out.span = span;
    out.notes = std::move(notes);
    out.fix = std::move(fix);
    return out;
}

// The §7.4 catalog meanings, used verbatim as messages, except that AZ-E0609
// writes the root's own name for `x` (UseRules::check).
std::string_view message(std::string_view code) {
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 11> messages{{
        {"AZ-E0601", "use after move"},
        {"AZ-E0602", "non-copy place used by value without `move` (or a bare `Mut`)"},
        {"AZ-E0603", "invalid `move` operand"},
        {"AZ-E0604", "write to an immutable place"},
        {"AZ-E0605", "write through `Ref` or `Shared`"},
        {"AZ-E0606", "`Ref`/`Mut` in a forbidden position"},
        {"AZ-E0607",
         "locked variable changed while a `Ref` from it is live (including a `for` collection)"},
        {"AZ-E0608", "variable used while a `Mut` from it is live"},
        {"AZ-E0609", "`mut x` together with another use of `x` in one call"},
        {"AZ-E0610", "`Ref`/`Mut` variable rebound or declared `let mut`"},
        {"AZ-E0612", "redundant `ref` on a `Ref` variable"},
    }};
    for (const auto& [key, text] : messages) {
        if (key == code) {
            return text;
        }
    }
    return {};
}

bool movable(const Context& ctx, const Unit& unit, const Use& use) {
    if (!use.whole) {
        return false;
    }
    const LocalKind kind = ctx.program.locals[use.local].kind;
    if (kind != LocalKind::let && kind != LocalKind::parameter &&
        kind != LocalKind::pattern_binder) {
        return false;
    }
    const Type* type = ctx.local_type(use.local);
    if (type == nullptr || is_reference(type)) {
        return false;
    }
    const auto found = unit.decl_loop.find(use.local);
    const std::uint32_t declared_in = found == unit.decl_loop.end() ? none : found->second;
    return declared_in == use.loop;
}

void mark_moves(const Context& ctx, Unit& unit) {
    for (Use& use : unit.uses) {
        if (use.kind != UseKind::move) {
            continue;
        }
        const Type* type = ctx.type_of(*use.place);
        use.marks_move = type != nullptr && !ctx.typed.is_copy(*type) && movable(ctx, unit, use);
    }
}

// (a) A by-value read of a copy type that is not a reference copies the value
// before the call runs; a direct read-only argument or receiver is passed by
// reference instead. (b) Inside a call nested in the argument, a read or `ref`
// ends when that call returns, before this one runs. A `mut`, a mutating
// receiver, a move and a consume of a non-copy part never qualify.
bool same_call_read(const Context& ctx, const Use& use, std::uint32_t call, bool direct) {
    const Type* type = ctx.type_of(*use.place);
    const bool copied = type != nullptr && ctx.typed.is_copy(*type) && !is_reference(type) &&
                        !is_tag(type, TypeTag::shared) && !use.derefs;
    const bool nested = !use.calls.empty() && use.calls.back().call != call;
    if (use.kind == UseKind::read) {
        return nested || (copied && !direct);
    }
    if (use.kind == UseKind::consume) {
        return copied;
    }
    return use.kind == UseKind::ref && nested;
}

std::vector<Candidates> check_uses(const Context& ctx, const Unit& unit,
                                   const std::vector<UseFacts>& facts) {
    const UseRules rules(ctx, unit, facts);
    std::vector<Candidates> out;
    out.reserve(unit.uses.size());
    for (std::size_t i = 0; i < unit.uses.size(); ++i) {
        out.push_back(rules.check(static_cast<std::uint32_t>(i)));
    }
    return out;
}

// §5.6: a `Ref`/`Mut` variable declared `let mut`; the fix deletes `mut `.
Candidates check_let(const Context& ctx, const ast::LetStmt& binding) {
    Candidates out;
    const std::uint32_t local = declared_local(ctx, binding);
    if (!binding.is_mut || local == none || !is_reference(ctx.local_type(local))) {
        return out;
    }
    out.push_back(make_candidate(
        "AZ-E0610", binding.name_span,
        delete_fix("delete `mut `", Span{binding.mut_span.start, binding.name_span.start})));
    return out;
}

}  // namespace azri::ownership_detail
