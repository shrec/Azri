#pragma once

// Claude Code stream-json output of the AI benchmark (Docs/plans/2026-12-07-azri-p3.md,
// Contract "Rounds" and "Run record"). One stdout line is one JSON event:
//   - a `result` event closes a round and carries that round's `usage`
//     (input_tokens, cache_creation_input_tokens, cache_read_input_tokens,
//     output_tokens), `num_turns` and `is_error`;
//   - a `user` event carries the `tool_result` blocks whose text is scanned for
//     AZ-codes; a block's `content` is a string or an array of `{type, text}`;
//   - an `assistant` event carries `tool_use` blocks; those that run the visible
//     tests are self-tests;
//   - a `system` event with subtype `permission_denied` is a denial.
// Every other line, and a line that is not JSON, is none of these.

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
    std::int64_t self_tests = 0;          // tool_use blocks that ran the visible tests
    std::int64_t denials = 0;             // 1 for a system `permission_denied` event
};
StreamLine read_stream_line(std::string_view line);

// Diagnostic codes by code, sorted.
using DiagnosticCounts = std::map<std::string, std::int64_t>;

// Adds one count per match of AZ-[EWP][0-9]{4} in `text`; matches do not overlap.
void count_diagnostics(std::string_view text, DiagnosticCounts& counts);

// What the model did in one round: the stream between the previous `result`
// event (or the start) and its own `result` event.
struct RoundCounts {
    std::int64_t self_tests = 0;  // a Bash tool_use whose trimmed input.command is
                                  // `bash test.sh`, or a tool_use named mcp__azri__test
    std::int64_t denials = 0;     // system events with subtype permission_denied
};

// Every result event of a transcript (LF-separated lines) in order, the counts
// of each of those rounds (`rounds[i]` belongs to `results[i]`; lines after the
// last result belong to no round), and the AZ-codes counted over all of its
// tool_result texts.
struct StreamSummary {
    std::vector<ResultEvent> results;
    std::vector<RoundCounts> rounds;
    DiagnosticCounts diagnostics;
};
StreamSummary summarize_stream(std::string_view text);

// One stdout line of `opencode run --format json` (Docs/measurements/2026-12-07-p3.md,
// section "opencode driver"). Every line is one JSON object
// {"type", "timestamp", "sessionID", "part"}:
//   - `step_start` is one model turn;
//   - `tool_use` carries part.tool and part.state {status, input, output, error};
//     its output and error texts are scanned for AZ-codes;
//   - `error` is a failure of opencode itself.
// Every other line, and a line that is not a JSON object, is none of these.
struct OpencodeLine {
    bool json = false;                      // the line is a JSON object
    std::optional<std::string> session_id;  // the string `sessionID`
    bool step_start = false;
    bool is_error = false;                // type `error`
    std::vector<std::string> tool_texts;  // state.output and state.error of a tool_use
    std::int64_t self_tests = 0;          // tool `shell` running `bash test.sh` (trimmed), or
                                          // tool `execute` whose code contains `azri.test(`
    std::int64_t denials = 0;  // state.status `error` and state.error `Permission denied...`
};
OpencodeLine read_opencode_line(std::string_view line);

}  // namespace azri::ai
