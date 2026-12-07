#pragma once

// Edit blocks (`*.edits`) of brownfield reference solutions
// (Docs/plans/2026-12-07-azri-p3.md, Contract "Edit blocks"):
//
//   <<<<<<< FIND
//   <exact lines of the current text>
//   =======
//   <replacement lines>
//   >>>>>>> REPLACE
//
// Blocks apply in order, each to the result of the previous one. A FIND text is
// its lines joined with \n plus a final \n and must occur exactly once in the
// current text; the replacement is its lines the same way (empty when it has no
// line). Marker lines match exactly, a FIND has at least one line, there is at
// least one block, and only empty lines may stand between blocks.

#include <optional>
#include <string>
#include <string_view>

namespace azri::ai {

// The edited text, or nullopt with the reason (naming the block and line).
std::optional<std::string> apply_edits(std::string_view text, std::string_view edits,
                                       std::string* error);

}  // namespace azri::ai
