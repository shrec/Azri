#pragma once

// The size section of `azri_ai_bench report`, printed only when the records hold an
// azri-inferred run (Docs/specs/2026-12-11-azri-inferred-c2.md §4; method: Docs/measurements/
// 2026-12-07-p3.md, section "Program size and parse time"). Per model and AZRI arm: the
// median output tokens per run, and over the green final programs the median source bytes,
// lexer token count and lex-plus-parse time. A cell the records or files cannot give is
// `n/a`, never a number over part of the data.

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "azri/json.hpp"
#include "report_stages.hpp"

namespace azri::ai {

// Lex and parse are timed this many times for each program.
inline constexpr int parse_repetitions = 20;

// What the report says about one program.
struct ProgramShape {
    std::size_t bytes = 0;   // the size of the text
    std::size_t tokens = 0;  // the tokens azri::lex returns, newline and end_of_file included
    // Per repetition one lex plus one parse, in microseconds; the median of the repetitions.
    double microseconds = 0.0;
};

// Lexes and parses `text` in-process with azri_core, `repetitions` times (at least 1). nullopt
// when the program does not lex and parse without an error.
std::optional<ProgramShape> measure_program(std::string_view text,
                                            int repetitions = parse_repetitions);

// "## Output and program size" over the usable records, ending with an empty line; the empty
// string without a usable azri-inferred record. `programs` gives the file final_program_name(key)
// of a record (final_program.hpp); an empty reader gives n/a in the program columns.
std::string render_size(const std::vector<Json>& records, const TranscriptReader& programs);

}  // namespace azri::ai
