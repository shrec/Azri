#include "azri/vm_verify.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "azri/vm_internal.hpp"

// Decode-time work, done once per function per run (VM-5, VM-10): the decoder with
// its fusions and per-operator codes, the verifier and the rewrite of a verified
// function's codes, and Machine::decode_first, which runs them on the function's first
// enter. The fusions are the sequences measured hottest with bench/vm/flow.py:
// load_local, push_int and an operator; a compare of two locals or of a local and a
// constant followed by jump_if_false (VM-2 at 35c96b4); the store of an operator's
// result into a local, as in `i = i + 1` and `sum = sum + (i % 7)` (bench/vm/loop.azr
// at 4b98f61); and the field chains through a Ref or Mut or of a local struct, as in
// `counter.count = counter.count + 1` (bench/vm/fields.azr and copies.azr at 199612c,
// VM-16). The run loops are in vm.cpp (counted) and vm_run.cpp (uncounted).
namespace azri::vm_detail {

namespace {

using ir::Num;
using ir::Op;

// The operators kLocalConstOp fuses.
bool is_local_const_operator(Op op) {
    return op == Op::add || op == Op::sub || op == Op::mul || op == Op::rem ||
           is_comparison(op);
}

// The operators fast_arith covers, which kLocalConstStore, kLocalsStore and kOpStore
// fuse.
bool is_arithmetic(Op op) {
    return op == Op::add || op == Op::sub || op == Op::mul || op == Op::div || op == Op::rem;
}

}  // namespace

// Every pc a jump, jump_if_false, and_then, or_else or branch_tag continues at. A
// target past the code (ir::verify rejects one) is ignored: it blocks no fusion.
// Outside the anonymous namespace since VM-17: bind_hot_codes reads it too.
std::vector<bool> jump_targets(const ir::Function& function) {
    std::vector<bool> targets(function.code.size(), false);
    const auto mark = [&targets](std::uint32_t target) {
        if (target < targets.size()) {
            targets[target] = true;
        }
    };
    for (const ir::Instruction& in : function.code) {
        switch (in.op) {
            case Op::jump:
            case Op::jump_if_false:
            case Op::and_then:
            case Op::or_else:
                mark(in.a);
                break;
            case Op::branch_tag:
                std::for_each(in.targets.begin(), in.targets.end(), mark);
                break;
            default:
                break;
        }
    }
    return targets;
}

namespace {

// A push_int of a signed or unsigned integer num that the operator `op` shares. An
// Int256 or UInt256 constant never fuses: Decoded::imm holds 64 bits, so it stays
// its own kPushWide slot (bind_wide_constants) and its operator the plain one.
bool integer_constant(const ir::Instruction& push, const ir::Instruction& op) {
    return push.op == Op::push_int && push.num != Num::float64 && !ir::is_wide(push.num) &&
           op.num == push.num;
}

// push_int's constant as Decoded::imm: the integer, or a UInt64's bits.
std::int64_t constant_bits(const ir::Instruction& push) {
    return push.num == Num::uint64 ? static_cast<std::int64_t>(push.natural) : push.integer;
}

Decoded plain(const ir::Instruction& in) {
    Decoded out;
    out.code = code_of(in.op);
    out.op = in.op;
    out.num = in.num;
    out.a = in.a;
    out.b = in.b;
    out.source = &in;
    if (in.op == Op::push_int) {
        out.imm = constant_bits(in);
    } else if (in.op == Op::push_bool) {
        out.imm = in.integer != 0 ? 1 : 0;
    }
    return out;
}

// Whether the `length` instructions from `pc` lie in the code and no jump, jump_if_false,
// and_then, or_else or branch_tag target falls after the first of them.
bool unbroken_at(const std::vector<ir::Instruction>& code, const std::vector<bool>& targets,
                 std::size_t pc, std::size_t length) {
    if (pc + length > code.size()) {
        return false;
    }
    for (std::size_t inner = pc + 1; inner < pc + length; ++inner) {
        if (targets[inner]) {
            return false;
        }
    }
    return true;
}

// The place chain (VM-16) starting at the addr_local at `pc`, longest first:
// kRefFieldLoad (addr_local; deref; addr_field; load), then kRefFieldAddr (the same
// without the load) or kLocalFieldLoad (addr_local; addr_field; load). An addr_local
// followed by addr_field alone stays plain. a is the local, b the field and source the
// addr_field, which raises nothing; classify_addresses then stores the addr_field's use.
std::optional<Decoded> fuse_place_at(const std::vector<ir::Instruction>& code,
                                     const std::vector<bool>& targets, std::size_t pc) {
    const auto is = [&code](std::size_t at, Op op) {
        return at < code.size() && code[at].op == op;
    };
    const bool through_ref = is(pc + 1, Op::deref);
    const std::size_t field = pc + (through_ref ? 2 : 1);
    if (!is(field, Op::addr_field) || !unbroken_at(code, targets, pc, field - pc + 1)) {
        return std::nullopt;
    }
    const bool load = is(field + 1, Op::load) && unbroken_at(code, targets, pc, field - pc + 2);
    if (!through_ref && !load) {
        return std::nullopt;
    }
    Decoded out;
    out.code = through_ref ? (load ? kRefFieldLoad : kRefFieldAddr) : kLocalFieldLoad;
    out.op = Op::addr_field;
    out.a = code[pc].a;
    out.b = code[field].a;
    out.source = &code[field];
    return out;
}

// The fused instruction for the sequence starting at `pc`, if one matches there:
// at an arithmetic operator kOpStore (two instructions); at a load_local the four
// instruction kLocalConstBranch, kLocalsBranch, kLocalConstStore and kLocalsStore,
// told apart by their fourth (jump_if_false or store_local), before kLocalConstOp
// (three); at an addr_local a place chain (fuse_place_at). None spans a jump target
// after its first instruction.
std::optional<Decoded> fuse_at(const ir::Function& function, const std::vector<bool>& targets,
                               std::size_t pc) {
    const std::vector<ir::Instruction>& code = function.code;
    if (code[pc].op == Op::addr_local) {
        return fuse_place_at(code, targets, pc);
    }
    const auto unbroken = [&](std::size_t length) {
        return unbroken_at(code, targets, pc, length);
    };
    Decoded out;
    if (is_arithmetic(code[pc].op) && unbroken(2) && code[pc + 1].op == Op::store_local) {
        out.code = kOpStore;
        out.op = code[pc].op;
        out.num = code[pc].num;
        out.target = code[pc + 1].a;
        out.source = &code[pc];
        return out;
    }
    if (code[pc].op != Op::load_local || !unbroken(3)) {
        return std::nullopt;
    }
    const ir::Instruction& second = code[pc + 1];
    const ir::Instruction& third = code[pc + 2];
    const ir::Instruction* fourth = unbroken(4) ? &code[pc + 3] : nullptr;
    const bool branch =
        fourth != nullptr && is_comparison(third.op) && fourth->op == Op::jump_if_false;
    const bool store =
        fourth != nullptr && is_arithmetic(third.op) && fourth->op == Op::store_local;
    const bool with_constant = integer_constant(second, third);
    out.op = third.op;
    out.num = second.num;
    out.a = code[pc].a;
    out.source = &third;  // the operator: its op and span, as the plain sequence
    if ((branch || store) && (with_constant || second.op == Op::load_local)) {
        out.target = fourth->a;  // the jump_if_false target or the stored local
        if (with_constant) {
            out.code = branch ? kLocalConstBranch : kLocalConstStore;
            out.imm = constant_bits(second);
        } else {
            out.code = branch ? kLocalsBranch : kLocalsStore;
            out.b = second.a;
        }
        return out;
    }
    if (with_constant && is_local_const_operator(third.op)) {
        out.code = kLocalConstOp;
        out.imm = constant_bits(second);
        return out;
    }
    return std::nullopt;
}

}  // namespace

std::vector<Decoded> decode(const ir::Function& function, bool fuse) {
    std::vector<Decoded> out;
    out.reserve(function.code.size() + 1);
    const std::vector<bool> targets = fuse ? jump_targets(function) : std::vector<bool>{};
    for (std::size_t pc = 0; pc < function.code.size(); ++pc) {
        std::optional<Decoded> fused;
        if (fuse) {
            fused = fuse_at(function, targets, pc);
        }
        out.push_back(fused ? *fused : plain(function.code[pc]));
    }
    out.push_back(Decoded{});  // the trap
    return out;
}

void specialize(std::vector<Decoded>& code) {
    for (Decoded& in : code) {
        if (in.code >= kLocalConstOp && in.code < kTrap) {
            in.code = specialized(in.code, in.op);
        }
    }
}

namespace {

constexpr std::int32_t kUntracked = -1;

StaticKind declared_kind(const ir::Type& type) {
    switch (type.kind) {
        case ir::TypeKind::int64:
            return StaticKind::int64;
        case ir::TypeKind::float64:
            return StaticKind::float64;
        case ir::TypeKind::boolean:
            return StaticKind::boolean;
        default:
            return StaticKind::unknown;
    }
}

// The kind add, sub, mul, div or rem pushes on operands of kinds `left` and `right`.
StaticKind arithmetic_kind(StaticKind left, StaticKind right) {
    const bool number = left == StaticKind::int64 || left == StaticKind::float64;
    return left == right && number ? left : StaticKind::unknown;
}

// A fixed stack effect: `pops` operands, then one of `kind` when `pushes`.
struct Effect {
    std::uint32_t pops = 0;
    bool pushes = false;
    StaticKind kind = StaticKind::unknown;
};

// Every built-in, as run_builtin and Machine::host_builtin pop and push: its
// builtin_operands, then one result (panic and exit end the run instead, ends_run).
// A builtin past ir::Builtin's last enumerator has none.
std::optional<Effect> builtin_effect(ir::Builtin builtin) {
    if (static_cast<std::size_t>(builtin) >= ir::kBuiltinCount) {
        return std::nullopt;
    }
    return Effect{builtin_operands(builtin), true, StaticKind::unknown};
}

// The fixed stack effect of `in`, as the Machine runs it; none for the instructions
// Verifier::apply and Verifier::step handle themselves or do not model.
std::optional<Effect> effect_of(const ir::Instruction& in) {
    switch (in.op) {
        case Op::push_unit:
        case Op::push_string:
        case Op::addr_local:
            return Effect{0, true, StaticKind::unknown};
        case Op::push_bool:
            return Effect{0, true, StaticKind::boolean};
        case Op::push_int:
            return Effect{0, true, in.num == Num::int64 ? StaticKind::int64 : StaticKind::unknown};
        case Op::push_float:
            return Effect{0, true, StaticKind::float64};
        case Op::addr_field:
        case Op::deref:
        case Op::load:
        case Op::get_field:
        case Op::unwrap_payload:
        case Op::make_box:
        case Op::neg:
        // A bit operator's result has its operands' type, any integer type since LANG-2:
        // Unknown here and below, never a kind assumed from one type.
        case Op::bit_not:
            return Effect{1, true, StaticKind::unknown};
        case Op::logic_not:
            return Effect{1, true, StaticKind::boolean};
        case Op::addr_index:
        case Op::get_index:
        case Op::bit_and:
        case Op::bit_or:
        case Op::bit_xor:
        case Op::shl:
        case Op::shr:
            return Effect{2, true, StaticKind::unknown};
        case Op::eq:
        case Op::ne:
        case Op::lt:
        case Op::le:
        case Op::gt:
        case Op::ge:
            return Effect{2, true, StaticKind::boolean};
        case Op::store:
            return Effect{2, false, StaticKind::unknown};
        case Op::pop:
        case Op::jump_if_false:
        case Op::require:
        case Op::ensure:
        case Op::expect:
            return Effect{1, false, StaticKind::unknown};
        case Op::make_struct:
            return Effect{in.a, true, StaticKind::unknown};
        case Op::make_variant:
            return Effect{in.b == 1 ? 1U : 0U, true, StaticKind::unknown};
        case Op::call_builtin:
            return builtin_effect(in.builtin);
        default:
            return std::nullopt;
    }
}

// A built-in after which the run never continues at the next pc.
bool ends_run(const ir::Instruction& in) {
    return in.op == Op::call_builtin &&
           (in.builtin == ir::Builtin::panic || in.builtin == ir::Builtin::exit);
}

// `known` met with `state` (same depth and scopes): a kind that differs becomes
// Unknown, a bound scope takes the larger. Whether anything changed.
bool meet(PcFacts& known, const PcFacts& state) {
    bool changed = false;
    const auto lower = [&changed](std::vector<StaticKind>& into,
                                  const std::vector<StaticKind>& from) {
        for (std::size_t index = 0; index < into.size(); ++index) {
            if (into[index] != from[index] && into[index] != StaticKind::unknown) {
                into[index] = StaticKind::unknown;
                changed = true;
            }
        }
    };
    lower(known.operands, state.operands);
    lower(known.locals, state.locals);
    for (std::size_t index = 0; index < known.bound_at.size(); ++index) {
        if (state.bound_at[index] > known.bound_at[index]) {
            known.bound_at[index] = state.bound_at[index];
            changed = true;
        }
    }
    return changed;
}

// One verification of one function (verify_function): a worklist over the pcs whose
// facts changed, each stepped from its facts to its successors'.
class Verifier {
public:
    Verifier(const ir::Module& module, const ir::Function& function, FunctionFacts& facts)
        : module_(module), function_(function), facts_(facts) {}

    void run() {
        facts_.pcs.assign(function_.code.size(), PcFacts{});
        queued_.assign(function_.code.size(), false);
        track_locals();
        PcFacts entry;  // depth 0, no open scope, every local Unknown
        entry.locals.assign(declared_.size(), StaticKind::unknown);
        entry.bound_at.assign(declared_.size(), 0);
        flow(0, std::move(entry));
        while (!worklist_.empty() && facts_.verified()) {
            const std::size_t pc = worklist_.back();
            worklist_.pop_back();
            queued_[pc] = false;
            step(pc);
        }
    }

private:
    void track_locals();
    void step(std::size_t pc);
    bool apply(std::size_t pc, const ir::Instruction& in, PcFacts& state);
    bool local(std::size_t pc, const ir::Instruction& in, PcFacts& state);
    bool end_scope(std::size_t pc, PcFacts& state);
    bool call(std::size_t pc, const ir::Instruction& in, PcFacts& state);
    bool need(std::size_t pc, const PcFacts& state, std::size_t count);
    void flow(std::size_t target, PcFacts state);
    void reject(Verdict verdict, std::size_t pc);

    const ir::Module& module_;
    const ir::Function& function_;
    FunctionFacts& facts_;
    std::vector<StaticKind> declared_;  // per tracked local: its declared kind
    std::vector<std::size_t> worklist_;
    std::vector<bool> queued_;          // per pc: on the worklist
};

// A local is tracked when its declared type is Int64, Float64 or Bool and no addr_local
// names it: no address can then reach its slot.
void Verifier::track_locals() {
    const std::size_t count = function_.locals.size();
    std::vector<bool> addressed(count, false);
    for (const ir::Instruction& in : function_.code) {
        if (in.op == Op::addr_local && in.a < count) {
            addressed[in.a] = true;
        }
    }
    facts_.tracked.assign(count, kUntracked);
    for (std::size_t slot = 0; slot < count; ++slot) {
        const StaticKind kind = declared_kind(function_.locals[slot].type);
        if (kind != StaticKind::unknown && !addressed[slot]) {
            facts_.tracked[slot] = static_cast<std::int32_t>(declared_.size());
            declared_.push_back(kind);
        }
    }
}

void Verifier::step(std::size_t pc) {
    PcFacts state = facts_.pcs[pc];
    const ir::Instruction& in = function_.code[pc];
    switch (in.op) {
        case Op::jump:
            return flow(in.a, std::move(state));
        case Op::ret:
            need(pc, state, 1);
            return;
        case Op::branch_tag:  // reads its operand, continues at one of the targets
            if (need(pc, state, 1)) {
                for (const std::uint32_t target : in.targets) {
                    flow(target, state);
                }
            }
            return;
        case Op::and_then:
        case Op::or_else:  // the target keeps the deciding Bool, the next pc drops it
            if (need(pc, state, 1)) {
                state.operands.back() = StaticKind::boolean;
                flow(in.a, state);
                state.operands.pop_back();
                flow(pc + 1, std::move(state));
            }
            return;
        default:
            break;
    }
    if (!apply(pc, in, state) || ends_run(in)) {
        return;
    }
    if (in.op == Op::jump_if_false) {
        flow(in.a, state);
    }
    flow(pc + 1, std::move(state));
}

// `state` after `in`, which falls through (or jumps, jump_if_false); false when
// rejected.
bool Verifier::apply(std::size_t pc, const ir::Instruction& in, PcFacts& state) {
    std::vector<StaticKind>& operands = state.operands;
    switch (in.op) {
        case Op::load_local:
        case Op::move_local:
        case Op::bind_local:
        case Op::store_local:
            return local(pc, in, state);
        case Op::add:
        case Op::sub:
        case Op::mul:
        case Op::div:
        case Op::rem: {
            if (!need(pc, state, 2)) {
                return false;
            }
            const StaticKind kind = arithmetic_kind(operands[operands.size() - 2], operands.back());
            operands.pop_back();
            operands.back() = kind;
            return true;
        }
        case Op::dup: {
            if (!need(pc, state, 1)) {
                return false;
            }
            const StaticKind top = operands.back();
            operands.push_back(top);
            return true;
        }
        case Op::scope_begin:
            ++state.scopes;
            return true;
        case Op::scope_end:
            return end_scope(pc, state);
        case Op::call:
            return call(pc, in, state);
        default:
            break;
    }
    const std::optional<Effect> effect = effect_of(in);
    if (!effect) {
        reject(Verdict::unmodeled, pc);
        return false;
    }
    if (!need(pc, state, effect->pops)) {
        return false;
    }
    operands.resize(operands.size() - effect->pops);
    if (effect->pushes) {
        operands.push_back(effect->kind);
    }
    return true;
}

// load_local, move_local, bind_local and store_local of local in.a.
bool Verifier::local(std::size_t pc, const ir::Instruction& in, PcFacts& state) {
    if (in.a >= facts_.tracked.size()) {
        reject(Verdict::unmodeled, pc);
        return false;
    }
    const std::int32_t index = facts_.tracked[in.a];
    const bool tracked = index != kUntracked;
    const auto at = static_cast<std::size_t>(tracked ? index : 0);
    const StaticKind kind = tracked ? state.locals[at] : StaticKind::unknown;
    if (in.op == Op::load_local || in.op == Op::move_local) {
        state.operands.push_back(kind);
        if (tracked && in.op == Op::move_local) {
            state.locals[at] = StaticKind::unknown;  // the slot is unit now
        }
        return true;
    }
    if (!need(pc, state, 1)) {
        return false;
    }
    const StaticKind stored = state.operands.back();
    state.operands.pop_back();
    if (tracked) {
        state.locals[at] = stored == declared_[at] ? stored : StaticKind::unknown;
        if (in.op == Op::bind_local) {
            state.bound_at[at] = state.scopes;
        }
    }
    return true;
}

// scope_end destroys (leaves unit) every local bound since its scope_begin.
bool Verifier::end_scope(std::size_t pc, PcFacts& state) {
    if (state.scopes == 0) {
        reject(Verdict::scope, pc);
        return false;
    }
    for (std::size_t index = 0; index < state.locals.size(); ++index) {
        if (state.bound_at[index] >= state.scopes) {
            state.locals[index] = StaticKind::unknown;
            state.bound_at[index] = 0;
        }
    }
    --state.scopes;
    return true;
}

// A call takes the callee's param_count operands and leaves its result.
bool Verifier::call(std::size_t pc, const ir::Instruction& in, PcFacts& state) {
    if (in.a >= module_.functions.size()) {
        reject(Verdict::unmodeled, pc);
        return false;
    }
    const std::uint32_t params = module_.functions[in.a].param_count;
    if (state.operands.size() < params) {
        reject(Verdict::short_call, pc);
        return false;
    }
    state.operands.resize(state.operands.size() - params);
    state.operands.push_back(StaticKind::unknown);
    return true;
}

bool Verifier::need(std::size_t pc, const PcFacts& state, std::size_t count) {
    if (state.operands.size() >= count) {
        return true;
    }
    reject(Verdict::underflow, pc);
    return false;
}

// `state` reaches `target`: its first facts, or met with the ones it has. Its depth
// counts toward max_depth even at the trap: the instruction before it pushed there.
void Verifier::flow(std::size_t target, PcFacts state) {
    if (!facts_.verified()) {
        return;
    }
    facts_.max_depth =
        std::max(facts_.max_depth, static_cast<std::uint32_t>(state.operands.size()));
    if (target >= facts_.pcs.size()) {
        return;  // the trap (or a target ir::verify rejects) faults, whatever the facts
    }
    PcFacts& known = facts_.pcs[target];
    bool changed = true;
    if (!known.reached) {
        known = std::move(state);
        known.reached = true;
    } else if (known.operands.size() != state.operands.size()) {
        return reject(Verdict::merge_depth, target);
    } else if (known.scopes != state.scopes) {
        return reject(Verdict::scope, target);
    } else {
        changed = meet(known, state);
    }
    if (changed && !queued_[target]) {
        queued_[target] = true;
        worklist_.push_back(target);
    }
}

void Verifier::reject(Verdict verdict, std::size_t pc) {
    if (facts_.verified()) {
        facts_.verdict = verdict;
        facts_.failed_pc = pc;
    }
}

// The code of instruction `in` at `pc` of a verified function (rewrite_verified).
Code verified_code(const Decoded& in, const FunctionFacts& facts, std::size_t pc) {
    switch (in.code) {
        case code_of(Op::store_local):
            return kVerifiedStore;
        case code_of(Op::jump_if_false):
            return facts.operand(pc, 0) == StaticKind::boolean ? kVerifiedBranchBool
                                                               : kVerifiedBranch;
        case code_of(Op::call):
            return kVerifiedCall;
        case code_of(Op::ret):  // VM-15: only the result above the base, so it stays put
            return facts.pcs[pc].operands.size() == 1 ? kVerifiedRet : in.code;
        case code_of(Op::load_local):
            return kVerifiedLoad;
        case code_of(Op::push_int):
            return kVerifiedPushInt;
        case code_of(Op::call_builtin):  // the host ones keep their own pops
            return in.source->builtin < ir::Builtin::print ? kVerifiedBuiltin : in.code;
        default:
            break;
    }
    const Op op = in.op;
    if (operator_index(op) == kOperatorCount) {
        return in.code;
    }
    const bool operands = facts.operand(pc, 0) == StaticKind::int64 &&
                          facts.operand(pc, 1) == StaticKind::int64;
    const bool x = facts.local(pc, in.a) == StaticKind::int64;
    const bool y = facts.local(pc, in.b) == StaticKind::int64;
    const bool k = in.num == Num::int64;  // a fused constant is an Int64
    if (in.code == code_of(op)) {
        return family_code(operands ? Family::stack_int64 : Family::stack, op);
    }
    if (in.code == specialized(kLocalConstOp, op)) {
        return x && k ? family_code(Family::const_op_int64, op) : in.code;
    }
    if (in.code == specialized(kLocalsBranch, op)) {
        return x && y ? family_code(Family::locals_branch_int64, op) : in.code;
    }
    if (in.code == specialized(kLocalConstBranch, op)) {
        return x && k ? family_code(Family::const_branch_int64, op) : in.code;
    }
    if (in.code == specialized(kLocalConstStore, op)) {
        return family_code(x && k ? Family::const_store_int64 : Family::const_store_fast, op);
    }
    if (in.code == specialized(kLocalsStore, op)) {
        return family_code(x && y ? Family::locals_store_int64 : Family::locals_store_fast, op);
    }
    if (in.code == specialized(kOpStore, op)) {
        return family_code(operands ? Family::op_store_int64 : Family::op_store_fast, op);
    }
    return in.code;
}

}  // namespace

StaticKind FunctionFacts::operand(std::size_t pc, std::size_t from_top) const {
    if (pc >= pcs.size() || !pcs[pc].reached || from_top >= pcs[pc].operands.size()) {
        return StaticKind::unknown;
    }
    return pcs[pc].operands[pcs[pc].operands.size() - 1 - from_top];
}

StaticKind FunctionFacts::local(std::size_t pc, std::uint32_t slot) const {
    if (pc >= pcs.size() || !pcs[pc].reached || slot >= tracked.size() ||
        tracked[slot] == kUntracked) {
        return StaticKind::unknown;
    }
    return pcs[pc].locals[static_cast<std::size_t>(tracked[slot])];
}

FunctionFacts verify_function(const ir::Module& module, const ir::Function& function) {
    FunctionFacts facts;
    Verifier(module, function, facts).run();
    return facts;
}

void rewrite_verified(std::vector<Decoded>& code, const FunctionFacts& facts) {
    if (!facts.verified()) {
        return;
    }
    for (std::size_t pc = 0; pc < facts.pcs.size() && pc < code.size(); ++pc) {
        if (facts.pcs[pc].reached) {
            code[pc].code = verified_code(code[pc], facts, pc);
        }
    }
}

// With fusion each fused instruction runs under its operator's code (specialize, VM-8),
// the addresses are classified (VM-9) and the function verified (VM-10); a verified
// function of a Machine without on_destroy then runs its verified codes, and only such a
// function reserves its max_depth; then the VM-17 codes (bind_hot_codes), last the
// back-edge copies of VM-18 (fuse_back_edges), over the final codes of the heads.
std::vector<Decoded> decode_for_run(const ir::Module& module, const ir::Function& function,
                                    bool fuse, bool fast_store, std::deque<Value>& pool,
                                    std::uint32_t& max_depth) {
    std::vector<Decoded> code = decode(function, fuse);
    classify_addresses(function, code);  // VM-9, both loops
    bind_wide_constants(function, code, pool);  // INT-2, both loops
    const FunctionFacts facts = verify_function(module, function);
    const bool rewritten = fuse && fast_store && facts.verified();
    if (fuse) {
        specialize(code);
    }
    if (rewritten) {
        rewrite_verified(code, facts);
    }
    if (fuse) {
        bind_hot_codes(function, code, rewritten ? &facts : nullptr, pool);
        fuse_back_edges(code, rewritten ? &facts : nullptr);
    }
    max_depth = rewritten ? facts.max_depth : 0;
    return code;
}

// The first enter of `function` in the run decodes it (decode_for_run); decoded() finds
// the result after that, with the per-function constants enter reads.
const FunctionInfo& Machine::decode_first(std::uint32_t index) {
    const ir::Function& function = module_.functions[index];
    FunctionInfo& info = info_[index];
    decoded_[index] =
        decode_for_run(module_, function, fuse_, fast_store_, constants_, info.max_depth);
    info.function = &function;
    info.params = function.param_count;
    info.locals = static_cast<std::uint32_t>(function.locals.size());
    info.code = decoded_[index].data();
    return info;
}

}  // namespace azri::vm_detail
