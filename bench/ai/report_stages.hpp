#pragma once

// The stage section of `azri_ai_bench report <runs.jsonl> --transcripts <dir>`
// (Docs/plans/2026-12-08-azri-p3-long-horizon.md, H-LH5 stages 1-3; the patterns:
// Docs/measurements/2026-12-07-p3.md, section Report). A tool result that answers a
// Bash tool use inside a session is placed at the first stage that showed a failure.

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "azri/json.hpp"

namespace azri::ai {

// static_check: rejected before it ran; crash: it started and died; visible: it ran to
// the end and the visible test reported a failing case; none: no failure shown.
enum class Stage { none, static_check, crash, visible };

// The stage of one tool result's text for the arm's language: the lowest stage whose
// pattern the text contains. Pure; an unknown arm gives none.
Stage classify_tool_result(std::string_view arm, std::string_view text);

// The text of every tool result of a claude stream-json transcript that answers a Bash
// tool use, in transcript order. A line that is not JSON is skipped.
std::vector<std::string> bash_tool_results(std::string_view transcript);

// The file `run` writes a record's transcript to: the key with `/` replaced by `_`,
// then `.jsonl`.
std::string transcript_file_name(std::string_view key);

// The text of the transcript file of that name, or nullopt when it cannot be read.
using TranscriptReader = std::function<std::optional<std::string>(const std::string& file_name)>;

// The section "## Stages" over the usable records, ending with an empty line; the
// empty string when `transcripts` is empty. A transcript that cannot be read is
// counted per model and arm, never an error.
std::string render_stages(const std::vector<Json>& records, const TranscriptReader& transcripts);

}  // namespace azri::ai
