#pragma once

// Claude Code stream-json output of the AI benchmark (Docs/plans/2026-12-07-azri-p3.md,
// Contract "Rounds" and "Run record"). One stdout line is one JSON event:
//   - a `result` event closes a round and carries that round's `usage`
//     (input_tokens, cache_creation_input_tokens, cache_read_input_tokens,
//     output_tokens), `num_turns` and `is_error`;
//   - a `user` event carries the `tool_result` blocks whose text is scanned for
//     AZ-codes; a block's `content` is a string or an array of `{type, text}`.
// Every other line, and a line that is not JSON, is neither.

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace azri::ai {

// The token usage of one round; a missing or non-integer field counts as 0.
struct Usage {
    std::int64_t input = 0;
    std::int64_t cache_creation = 0;
    std::int64_t cache_read = 0;
    std::int64_t output = 0;
    std::int64_t turns = 0;  // num_turns
};

struct ResultEvent {
    Usage usage;
    bool is_error = false;
};

// One stdout line of claude (a trailing CR is ignored).
struct StreamLine {
    std::optional<ResultEvent> result;    // set for a `result` event
    std::vector<std::string> tool_texts;  // the text of every tool_result block
};
StreamLine read_stream_line(std::string_view line);

// Diagnostic codes by code, sorted.
using DiagnosticCounts = std::map<std::string, std::int64_t>;

// Adds one count per match of AZ-[EWP][0-9]{4} in `text`; matches do not overlap.
void count_diagnostics(std::string_view text, DiagnosticCounts& counts);

// Every result event of a transcript (LF-separated lines) in order, and the
// AZ-codes counted over all of its tool_result texts.
struct StreamSummary {
    std::vector<ResultEvent> results;
    DiagnosticCounts diagnostics;
};
StreamSummary summarize_stream(std::string_view text);

}  // namespace azri::ai
