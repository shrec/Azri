#include "azri/vm_decode.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "azri/vm.hpp"
#include "azri/vm_internal.hpp"
#include "azri/vm_verify.hpp"

// Machine::execute, which runs the entry function through one of the two run loops, and
// the back-edge fusion of VM-18, a decode-time pass. The uncounted loop, run<false>, which
// this file held from VM-5 to VM-17, is in vm_run.cpp since VM-18 made its dispatch
// threaded, and its operators are in vm_internal.hpp: the file had no room for both.
namespace azri::vm_detail {

Value Machine::execute(std::uint32_t function) {
    enter(function, nullptr);  // the entry frame has no call site
    if (fuse_) {
        run<false>();
    } else {
        run<true>();
    }
    if (finished_) {
        return std::move(*finished_);
    }
    return Value{};
}

namespace {

// The back-edge block of a compare-and-branch head's code (a per-operator code of
// locals_branch, const_branch or their Int64 forms); none for any other code.
std::optional<Family> back_edge_of(Code head) {
    if (head < kSpecialized || head >= kVerifiedStore) {
        return std::nullopt;
    }
    switch (static_cast<Family>((head - kSpecialized) / kOperatorCount)) {
        case Family::locals_branch:
            return Family::back_locals_branch;
        case Family::const_branch:
            return Family::back_const_branch;
        case Family::locals_branch_int64:
            return Family::back_locals_branch_int64;
        case Family::const_branch_int64:
            return Family::back_const_branch_int64;
        default:
            return std::nullopt;
    }
}

}  // namespace

// VM-18, back-edge fusion, decided once at decode in fused code only. `while i < n { body }`
// lowers to the head [load_local i; load_local n; lt; jump_if_false exit], which VM-5 fuses
// into one compare-and-branch, then the body, then `jump head`. Each iteration ran two
// dispatches for its test, the jump's and the head's; now the jump's slot holds the head's
// test with the sense inverted, a branch back into the body: while the compare holds it
// continues at the body (the head's pc + 4, past the four slots the head covers), else at
// the head's exit. Cost: one dispatch fewer per iteration for the same compare, nothing
// per execution; the saving is a hypothesis until the manager's callgrind measures it.
// Safe: the copy does exactly what the jump and then the head did (the jump changes no
// state; the copy reads the same locals with the same kernel, holds or int64_compare, and
// a compare that faults faults the same, with no span the jump would have given). Only
// the uncounted loop runs it: step_limit and AZRI_VM_FLOW decode without fusion, so their
// counts are unchanged. The head stays in its slot for every other way in (the loop's
// entry, a jump_if_false of a `continue`), and a jump onto the copy's slot runs the same
// test. An Int64 head's operands were proven Int64 at the head, which the verifier met
// from every edge into it, so at every jump it reached into it too; an unreached jump
// keeps its plain code.
//
// FORL (LuaJIT's increment-test-branch) is not done: fusing `i = i + c` (kLocalConstStore,
// four slots of its own) into the copy needs x, c, the stored local, y or k, the body
// and exit pcs and two operators, so two 64-bit constants (c and k), past Decoded's a, b,
// target and imm in its 32 bytes (vm_decode.hpp).
void fuse_back_edges(std::vector<Decoded>& code, const FunctionFacts* facts) {
    for (std::size_t pc = 0; pc < code.size(); ++pc) {
        if (code[pc].code != code_of(ir::Op::jump) || code[pc].a >= code.size()) {
            continue;
        }
        const std::uint32_t head = code[pc].a;
        const std::optional<Family> back = back_edge_of(code[head].code);
        if (!back) {
            continue;
        }
        const bool proven = *back == Family::back_locals_branch_int64 ||
                            *back == Family::back_const_branch_int64;
        if (proven && (facts == nullptr || pc >= facts->pcs.size() || !facts->pcs[pc].reached)) {
            continue;
        }
        Decoded edge = code[head];
        edge.code = family_code(*back, edge.op);
        const std::uint32_t body = head + 4;
        if (*back == Family::back_locals_branch || *back == Family::back_locals_branch_int64) {
            edge.imm = body;  // b holds y
        } else {
            edge.b = body;  // imm holds k
        }
        code[pc] = edge;
    }
}

}  // namespace azri::vm_detail
