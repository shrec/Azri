#pragma once

// The `gen-cases` subcommand of azri_ai_bench (Docs/measurements/2026-12-07-p3.md,
// "azri_ai_bench gen-cases"; Docs/specs/2026-12-09-azri-complex-app.md, section 4,
// "First lever"). It writes seeded invariant scripts into the hidden.json of every
// step of a chain and keeps a case only when the Python and the C++ reference of the
// step print the same bytes and the same exit code.
//
// The grammar of a chain is <root>/chains/<id>/gen.json, one JSON object:
//
//   "setup"      a list of command lines every script starts with (a fixed prefix);
//   "pools"      name -> where the value of a placeholder `{name}` comes from:
//                  a list of words                      one of them, equally likely
//                  {"kind": "range", "min": a, "max": b}        an integer a..b (a price
//                                          near a centre c is c - s .. c + s)
//                  {"kind": "issued"}      an order id already issued (1..issued)
//                  {"kind": "saved"}       the name of a snapshot already taken
//                  {"kind": "next_phase"}  a legal next phase of the line's `{symbol}`
//                  {"kind": "clock", "min": a, "max": b}   the clock moved on by a..b
//                  {"kind": "ahead", "min": a, "max": b}   the clock plus a..b
//   "templates"  weighted command forms: {"text": "buy {account} ...", "weight": w,
//                "step": k, "issues_id": true, "effect": "snapshot"|"restore"}.
//                A template with "step" k is used from step k on (default 0: from
//                state 0). "issues_id" marks a command that takes the next order id.
//                A placeholder is drawn once per line, so `{symbol}` twice is the same
//                symbol. A template that needs an issued order or a saved snapshot is
//                not used while there is none.
//
// Every choice comes from std::mt19937_64 output and the integer mapping of this
// file, so the same arguments give the same bytes with every standard library.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

#include "lang.hpp"

namespace azri::ai {

inline constexpr std::size_t max_gen_count = 1000;
inline constexpr std::size_t max_gen_commands = 2000;

struct GenPool {
    enum class Kind { list, range, issued, saved, next_phase, clock, ahead };
    Kind kind = Kind::list;
    std::vector<std::string> items;  // list
    std::int64_t low = 0;            // range, clock, ahead
    std::int64_t high = 0;
};

struct GenTemplate {
    std::string text;
    std::uint64_t weight = 1;
    std::size_t step = 0;
    bool issues_id = false;
    std::string effect;              // "", "snapshot" or "restore"
    std::vector<std::string> names;  // the placeholders of `text`, in order
};

struct GenGrammar {
    std::vector<std::string> setup;
    std::map<std::string, GenPool> pools;
    std::vector<GenTemplate> templates;
};

// The grammar of gen.json; nullopt with the reason (naming the pool or template) in
// `error` when it is malformed.
std::optional<GenGrammar> parse_grammar(std::string_view json, std::string* error);

// The script of case `index` (from 0) of step `step` (from 1): the setup lines,
// `commands` generated lines and a last line `audit`, each ending in LF. It depends
// on the arguments only.
std::string generate_script(const GenGrammar& grammar, std::uint64_t seed, std::size_t step,
                            std::size_t index, std::size_t commands);

// "" when the two outputs are equal, else `line <n>: python "<a>" cpp "<b>"` for the
// first line that differs (`<end of output>` for a missing line).
std::string first_difference(std::string_view python_out, std::string_view cpp_out);

struct GenOptions {
    std::filesystem::path root = "bench/ai";
    std::string chain;
    std::size_t count = 0;     // new cases per step, 1 to max_gen_count
    std::size_t commands = 0;  // generated lines per script, 1 to max_gen_commands
    std::uint64_t seed = 0;
    Toolchain tools;
    // This run's own directory for builds and case runs; removed before and after.
    std::filesystem::path scratch;
};

// For each step of the chain, in order: builds state k of the Python and the C++
// reference (build_program_files, as `validate` does), runs the carried generated
// cases of step k - 1 and `count` new scripts on both, and rewrites the step's
// hidden.json and retire.json. The carry of a chain is implicit (chains.hpp): hidden.json
// holds only the step's own cases, the loaded hidden set of the step is the set carried
// into it, without the retired names, followed by the file's cases:
//  - hand-written cases (names that do not start with `gen-`) keep their text byte for
//    byte, except an unchanged copy of a carried case, which is dropped; every earlier
//    generated case is dropped and made again, so a rerun with the same arguments writes
//    the same bytes;
//  - a new case is `gen-<seed>-<k>-<i>` (i from 1), kept only when both references
//    print identical stdout and exit code; every other script prints
//    `disagree <name>: <first differing line>` (`python timed out` and the like when a
//    run could not finish) and is skipped; the prefix `gen-` is reserved;
//  - a carried generated case whose state-k output is the same is kept as it is (and not
//    written: it is carried); one whose output changed is listed in retire.json and added
//    again as `<name>-s<k>` with the new output, which hidden.json holds; one on which
//    the references now disagree is retired and reported;
//  - retire.json keeps its hand-written entries and exists only while it has entries.
// Nothing is written unless every step could be built and run. Prints one line
// `step <k>: ...` per step. Returns 0 (also after disagreements), 1 when the chain,
// its grammar, a build or a write fails (`invalid <path>: <reason>`), 2 for a count or
// a number of commands out of range. Without Python it prints `python3 not found`.
// refs_through (chains.hpp): a step compares only the languages whose references reach
// it, and needs two. The compared languages are Python and C++ and AZRI never is, so a
// partial AZRI changes nothing, and a chain whose Python or C++ references end before
// its last step is refused before any build (`invalid <c>/chain.json: ` + refs_end).
int gen_cases_command(const GenOptions& options, std::ostream& out);

}  // namespace azri::ai
