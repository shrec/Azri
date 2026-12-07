#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include "azri/diag.hpp"
#include "azri/json.hpp"

// Edit receipts (Docs/plans/2026-12-07-azri-p2a.md, "Receipts" and AZ-W0002):
// `<root>/.azri/receipts.jsonl`, one JSON object per line, appended by a commit of
// the workspace and read back to notice a file changed outside the edit API.
namespace azri {

// A unified diff of one file (`--- a/<path>`, `+++ b/<path>`, one hunk
// `@@ -l,n +l,n @@`, 3 lines of context), computed on the lines left after the
// common prefix and suffix are trimmed. An empty `before` is a new file
// (`@@ -0,0 +1,n @@`), an empty `after` a deleted one (`@@ -1,n +0,0 @@`). Every
// line keeps its terminator; a last line without LF is followed by
// `\ No newline at end of file`. Identical texts give an empty string.
std::string unified_diff(std::string_view path, std::string_view before, std::string_view after);

// Appends one line to `<root>/.azri/receipts.jsonl`, creating `.azri/`. The line
// is the object `receipt_without_id` with the member `"id":"r<N>"` first, where N
// is the number of lines the file held before plus 1 (a last line without LF
// counts as a line and is terminated first); a missing `"time"` is set to the
// current UTC time (ISO 8601, seconds, `Z`). Returns the id it wrote, e.g. "r3".
// Throws std::invalid_argument when the receipt is not an object and
// std::runtime_error when the line cannot be written.
std::string append_receipt(const std::filesystem::path& root, const Json& receipt_without_id);

// AZ-W0002: the nearest ancestor directory of `file` that holds
// `.azri/receipts.jsonl` has a receipt listing `file`, and the last such receipt's
// `after` differs from the hash16 of the file's bytes now. A warning with an empty
// span at 0; nullopt otherwise (also when the file cannot be read).
std::optional<Diagnostic> receipt_warning(const std::filesystem::path& file);

}  // namespace azri
