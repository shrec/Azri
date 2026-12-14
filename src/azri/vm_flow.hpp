#pragma once

#include <cstddef>
#include <string>
#include <string_view>

#include "azri/ir.hpp"
#include "azri/vm.hpp"

// Names and the JSON report of the VM instruction-flow counter (VmFlow in vm.hpp).
// `azri run` writes the report to the file named by the environment variable
// AZRI_VM_FLOW after the program ends (see cli.cpp and bench/vm/flow.py).
namespace azri {

// The most pairs and the most triples the report lists.
inline constexpr std::size_t kFlowTableLimit = 64;

// The name of an opcode / built-in as the report and the tools spell it (the
// enumerator's name); empty for a value that is no enumerator.
std::string_view op_name(ir::Op op);
std::string_view builtin_name(ir::Builtin builtin);

// One compact JSON object and a newline:
//   {"steps": n, "ops": {name: count}, "builtins": {name: count},
//    "pairs": [[a, b, count], ...], "triples": [[a, b, c, count], ...],
//    "calls": {function: count}, "max_depth": n}
// ops, builtins and calls list the non-zero counts (ops and builtins in enumerator
// order, calls by name); pairs and triples are the kFlowTableLimit most frequent,
// by count descending and ties by opcode names.
std::string flow_to_json(const VmFlow& flow);

}  // namespace azri
