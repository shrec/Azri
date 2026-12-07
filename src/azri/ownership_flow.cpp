#include <cstddef>
#include <cstdint>
#include <vector>

#include "azri/ownership_internal.hpp"

// The forward data-flow pass of reference §5.5 rule "use after move": a
// worklist over the unit's control-flow graph. The state of a program point is
// the set of maybe-moved variables (with the use that moved each) and the set
// of live references. Joins take the union of both sets; a block is processed
// again whenever its entry state grows, so loops reach their fixed point.
namespace azri::ownership_detail {

namespace {

struct State {
    bool reached = false;
    std::vector<std::uint32_t> moved_by;  // per variable: the moving use, or none
    std::vector<char> locks;              // per lock: live
};

State entry_state(const Unit& unit) {
    State state;
    state.reached = true;
    state.moved_by.assign(unit.vars.size(), none);
    state.locks.assign(unit.locks.size(), 0);
    return state;
}

// Merges `source` into `target`; true when `target` grew. A variable keeps the
// earliest moving use, so the entry states only ever grow and the pass ends.
bool join_into(State& target, const State& source) {
    if (!source.reached) {
        return false;
    }
    if (!target.reached) {
        target = source;
        return true;
    }
    bool changed = false;
    for (std::size_t i = 0; i < target.moved_by.size(); ++i) {
        if (source.moved_by[i] < target.moved_by[i]) {
            target.moved_by[i] = source.moved_by[i];
            changed = true;
        }
    }
    for (std::size_t i = 0; i < target.locks.size(); ++i) {
        if (source.locks[i] != 0 && target.locks[i] == 0) {
            target.locks[i] = 1;
            changed = true;
        }
    }
    return changed;
}

void apply(const Unit& unit, const Event& event, State& state, std::uint32_t extra_move) {
    switch (event.kind) {
    case EventKind::use: {
        const Use& use = unit.uses[event.index];
        const bool moves = use.marks_move || event.index == extra_move;
        if (moves && state.moved_by[use.var] == none) {
            state.moved_by[use.var] = event.index;
        }
        break;
    }
    case EventKind::init:
        state.moved_by[event.index] = none;
        break;
    case EventKind::acquire:
        state.locks[event.index] = 1;
        break;
    case EventKind::release:
        state.locks[event.index] = 0;
        break;
    }
}

// A reference created by another argument or the receiver of a call that also
// holds this use is that call's business (AZ-E0609), not a lock conflict.
bool same_call_sibling(const Use& use, const Lock& lock) {
    if (lock.owner.call == none) {
        return false;
    }
    for (const CallPos& at : use.calls) {
        if (at.call == lock.owner.call && at.position != lock.owner.position) {
            return true;
        }
    }
    return false;
}

void record(const Unit& unit, std::uint32_t index, const State& state, UseFacts& out) {
    const Use& use = unit.uses[index];
    out.reached = true;
    out.moved_by = state.moved_by[use.var];
    out.locks.clear();
    for (std::size_t id = 0; id < state.locks.size(); ++id) {
        const Lock& lock = unit.locks[id];
        if (state.locks[id] != 0 && lock.root == use.local && !same_call_sibling(use, lock)) {
            out.locks.push_back(static_cast<std::uint32_t>(id));
        }
    }
}

std::vector<State> entry_states(const Unit& unit, std::uint32_t extra_move) {
    std::vector<State> in(unit.blocks.size());
    std::vector<char> queued(unit.blocks.size(), 0);
    std::vector<std::uint32_t> work;
    const State start = entry_state(unit);
    for (const std::uint32_t root : unit.roots) {
        join_into(in[root], start);
        if (queued[root] == 0) {
            queued[root] = 1;
            work.push_back(root);
        }
    }
    while (!work.empty()) {
        const std::uint32_t block = work.back();
        work.pop_back();
        queued[block] = 0;
        State state = in[block];
        for (const Event& event : unit.blocks[block].events) {
            apply(unit, event, state, extra_move);
        }
        for (const std::uint32_t next : unit.blocks[block].next) {
            if (join_into(in[next], state) && queued[next] == 0) {
                queued[next] = 1;
                work.push_back(next);
            }
        }
    }
    return in;
}

}  // namespace

std::vector<UseFacts> run_flow(const Unit& unit, std::uint32_t extra_move) {
    const std::vector<State> in = entry_states(unit, extra_move);
    std::vector<UseFacts> facts(unit.uses.size());
    for (std::size_t block = 0; block < unit.blocks.size(); ++block) {
        if (!in[block].reached) {
            continue;  // unreachable code (AZ-E0313) is not checked
        }
        State state = in[block];
        for (const Event& event : unit.blocks[block].events) {
            if (event.kind == EventKind::use) {
                record(unit, event.index, state, facts[event.index]);
            }
            apply(unit, event, state, extra_move);
        }
    }
    return facts;
}

// Reading, `ref`, `mut` or `move` of a maybe-moved variable (§5.5); assigning
// the whole variable re-initializes it instead.
bool use_after_move(const Use& use, const UseFacts& facts) {
    return facts.reached && facts.moved_by != none &&
           !(use.kind == UseKind::assign && use.whole);
}

std::size_t count_use_after_move(const Unit& unit, const std::vector<UseFacts>& facts) {
    std::size_t count = 0;
    for (std::size_t i = 0; i < unit.uses.size(); ++i) {
        if (use_after_move(unit.uses[i], facts[i])) {
            ++count;
        }
    }
    return count;
}

}  // namespace azri::ownership_detail
