// G11 (Docs/specs/2026-12-07-azri-v0.2-design.md §2): the language reference
// an AI loads into context, plus the `azri mcp` tool schemas, fits in 20,000
// tokens. Since compact-1 (Docs/measurements/2026-12-07-p3.md) the AZRI arms load
// the compact reference, so G11 is carried by the compact budget below.
// azri-mvp.md is the full governing reference. It held the G11 ceiling of
// 44,800 bytes (0.4126 tokens per byte, Docs/measurements/2026-12-07-p2a.md)
// until 2026-12-09. Then the owner-approved modules (M1) and collections (COL1)
// needed room, so it is capped at 60,000 bytes to stay bounded.
// CR bytes are not counted, so a CRLF checkout measures the same text as an LF one.

#include <algorithm>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <string>

#include <doctest.h>

TEST_CASE("the full language reference azri-mvp.md stays within 60,000 bytes") {
    std::ifstream in(AZRI_SOURCE_DIR "/Docs/reference/azri-mvp.md", std::ios::binary);
    REQUIRE(in.is_open());
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    REQUIRE_FALSE(text.empty());
    const auto carriage_returns = static_cast<std::size_t>(std::count(text.begin(), text.end(), '\r'));
    const std::size_t size = text.size() - carriage_returns;
    CHECK_MESSAGE(size <= 60000, (std::string("azri-mvp.md is ") + std::to_string(size) + " bytes; budget 60000"));
}

// Docs/specs/2026-12-08-azri-compact-reference.md §2: the compact reference
// states the same rules in at most 18,540 bytes, CR bytes not counted. It was 15,000 until
// R1-3 (Docs/plans/2026-12-09-azri-r1-3-named-all.md): the adopted named-all text is 15,538.
// It was 15,600 until COL1-1/COL1-2 (Docs/specs/2026-12-09-azri-collections-col1.md), whose
// Dictionary and list-method rows add 891 bytes: 15,538 to 16,429. It was 16,491 until M1-5
// (Docs/specs/2026-12-08-azri-modules-m1.md §6): the module section (§5.7, with the two-file
// example reference_compact_test.cpp checks as one program) and the `use` grammar line add
// 1,748 bytes: 16,429 to 18,177. It was 18,177 until EXIT-1 (the built-in `exit(code:)`): its
// §4 row and its §5.2 and §6 rules add 268 bytes, measured on the text at 18,145: to 18,413.
// It was 18,445 until STDIN-1 (the built-in `read_stdin()`): its share of the §4 `args` row
// adds 95 bytes, measured as the file's growth from 18,606 to 18,701 bytes in a CRLF
// checkout (no CR added), and the budget grows by the same 95 bytes. It was 18,540 until
// INT-2 (the built-in types `Int256` and `UInt256`): their §4 type, `from`, `round_from` and
// `to_*` rows and their §1, §5.2 and §6 rules add 216 bytes, measured as the file's growth
// from 18,727 to 18,943 bytes in a CRLF checkout (no line added), and the budget grows by the
// same 216 bytes. It was 18,756 until STD-1 (Float64 math and formatting, code points,
// `env_var`, the clocks and the `io.fs` built-ins): their five §4 rows add 1,334 bytes,
// measured as the file's growth from 18,943 to 20,282 bytes in a CRLF checkout less the 5 CRs
// of the 5 added lines, and the budget grows by the same 1,334 bytes. It was 20,090 until
// OWN-7 (same-call value reads beside `mut x`, AZ-E0609): its §5.5 rule line grows from 76
// to 170 bytes, CR not counted and no line added, so the file grows by 94 bytes (20,282 to
// 20,376 in a CRLF checkout) and the budget grows by the same 94 bytes. It was 20,184 until
// STD-2 (the built-in type `Bytes` and the byte I/O): its §4 type row, its method and I/O
// rows, its Dictionary key and the free-function count add 938 bytes, measured as the file's
// growth from 20,376 to 21,317 bytes in a CRLF checkout less the 3 CRs of the 3 added lines,
// and the budget grows by the same 938 bytes. It was 21,122 until STD-3 (the built-in
// `run_process`, its struct `ProcessResult` and the effect `process.spawn`): its §4 row, the
// effect in the §1 words, layout order and grammar, the free-function count and the §5.3
// test-case rule add 545 bytes, measured as the file's growth from 21,317 to 21,863 bytes in
// a CRLF checkout less the 1 CR of the 1 added line (21,117 to 21,662 without CRs), and the
// budget grows by the same 545 bytes. It was 21,667 until FIX-2 (the command `azri fix`): its
// §7 line telling the reader to run it after an error adds 77 bytes, measured as the file's
// growth from 21,863 to 21,941 bytes in a CRLF checkout less the 1 CR of the 1 added line
// (21,662 to 21,739 without CRs), and the budget grows by the same 77 bytes. It was 21,744
// until DIAG-1, STD-4 and STD-5, merged together: AZ-E0322's clause in the §5.1 E0201 line
// (76 bytes), the `wrapping_from` `to_bits` `from_bits` row and names (305) and the List and
// Dictionary `clone()` clauses (74) add 455 bytes, no line added (21,739 to 22,194 without
// CRs), and the budget grows by the same 455 bytes. It was 22,199 until LANG-2 (`&`, `|`, `^`
// and `~` on every integer type; a signed shift's note): its §5.2 E0303 clause grows from 58
// to 203 bytes, no line added (22,194 to 22,339 without CRs), and the budget grows by the
// same 145 bytes. It was 22,344 until LANG-1 (the contextual words `entry`, `test`, `case`,
// `expect` and `semantic`, §1.3): the §4 keyword row loses those five words and a
// contextual-word row is added, so the file grows by 190 bytes (22,339 to 22,529 without
// CRs), and the budget grows by the same 190 bytes.
TEST_CASE("the compact language reference azri-compact.md fits its 22,534 byte budget") {
    std::ifstream in(AZRI_SOURCE_DIR "/Docs/reference/azri-compact.md", std::ios::binary);
    REQUIRE(in.is_open());
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    REQUIRE_FALSE(text.empty());
    const auto carriage_returns = static_cast<std::size_t>(std::count(text.begin(), text.end(), '\r'));
    const std::size_t size = text.size() - carriage_returns;
    CHECK_MESSAGE(size <= 22534, (std::string("azri-compact.md is ") + std::to_string(size) + " bytes; budget 22534"));
}
