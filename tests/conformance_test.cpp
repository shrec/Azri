// The file-based conformance suite (reference §7.2, §7.4, §7.5).
//
// Every tests/conformance/*.azr starts with header lines (a `//` comment block
// directly at the top, after an optional byte-order mark) that state the exact
// expectation:
//
//   // expect: AZ-E0601    one line per expected diagnostic code, in any order;
//                          the check must report exactly this multiset of codes,
//                          warnings included
//   // expect: none        the program checks clean
//   // run-panic: AZ-P0002 the program checks clean (for `run`) and `run` panics
//                          with this code and exit code 4
//   // pad-lines: 810      only for AZ-E0704, whose program must be longer than
//                          800 lines: the harness appends `// filler` lines in
//                          memory until the text has this many lines, so the
//                          file on disk stays under the repository size limit
//
// Every fix a diagnostic offers is applied to the file and the result is checked
// again: that diagnostic's code must occur less often than before, and no error
// may appear that was not there before (§7.2). The coverage test derives the
// code list from the §7.4 and §7.5 catalogs of the reference, which live in
// Docs/reference/azri-toolchain.md; it hardcodes none.

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <doctest.h>

#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/ir.hpp"
#include "azri/lower.hpp"
#include "azri/source.hpp"
#include "azri/vm.hpp"

namespace {

namespace fs = std::filesystem;

using Codes = std::vector<std::string>;

constexpr std::string_view kBom = "\xEF\xBB\xBF";
constexpr std::string_view kFiller = "// filler\n";
constexpr int kPanicExitCode = 4;

struct Fixture {
    std::string name;   // the file name, which fixes the module name (§5.1)
    std::string text;   // the bytes of the file, padded when `pad-lines` asks
    Codes expect;       // sorted
    std::string panic;  // the `run-panic` code, empty otherwise
    bool declared = false;
    std::size_t pad_lines = 0;
    Codes problems;     // header lines the harness does not understand
};

std::string read_binary(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

std::string trim(std::string_view text) {
    const std::string_view blanks = " \t\r";
    const std::size_t begin = text.find_first_not_of(blanks);
    if (begin == std::string_view::npos) {
        return std::string();
    }
    const std::size_t end = text.find_last_not_of(blanks);
    return std::string(text.substr(begin, end - begin + 1));
}

// `// key: value` gives true with the trimmed key and value.
bool split_directive(std::string_view line, std::string& key, std::string& value) {
    if (line.substr(0, 2) != "//") {
        return false;
    }
    line.remove_prefix(2);
    const std::size_t colon = line.find(':');
    if (colon == std::string_view::npos) {
        return false;
    }
    key = trim(line.substr(0, colon));
    value = trim(line.substr(colon + 1));
    return true;
}

void apply_directive(Fixture& fixture, std::string_view line) {
    std::string key;
    std::string value;
    if (!split_directive(line, key, value)) {
        return;
    }
    if (key == "expect") {
        fixture.declared = true;
        if (value != "none") {
            fixture.expect.push_back(value);
        }
    } else if (key == "run-panic") {
        fixture.declared = true;
        fixture.panic = value;
    } else if (key == "pad-lines") {
        fixture.pad_lines = static_cast<std::size_t>(std::strtoul(value.c_str(), nullptr, 10));
    } else {
        fixture.problems.push_back("unknown header directive `" + key + "`");
    }
}

// Reads the leading comment block of the file.
void parse_header(Fixture& fixture) {
    std::string_view rest = fixture.text;
    if (rest.substr(0, kBom.size()) == kBom) {
        rest.remove_prefix(kBom.size());
    }
    while (rest.substr(0, 2) == "//") {
        const std::size_t end = rest.find('\n');
        apply_directive(fixture, rest.substr(0, end));
        if (end == std::string_view::npos) {
            break;
        }
        rest.remove_prefix(end + 1);
    }
}

void pad_to_lines(Fixture& fixture) {
    auto lines = static_cast<std::size_t>(std::count(fixture.text.begin(), fixture.text.end(), '\n'));
    while (lines < fixture.pad_lines) {
        fixture.text += kFiller;
        ++lines;
    }
}

std::vector<fs::path> conformance_paths() {
    std::vector<fs::path> out;
    std::error_code error;
    const fs::path dir = fs::path(AZRI_SOURCE_DIR) / "tests" / "conformance";
    for (const fs::directory_entry& entry : fs::directory_iterator(dir, error)) {
        if (entry.is_regular_file() && entry.path().extension() == ".azr") {
            out.push_back(entry.path());
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<Fixture> load_fixtures() {
    std::vector<Fixture> out;
    for (const fs::path& path : conformance_paths()) {
        Fixture fixture;
        fixture.name = path.filename().string();
        fixture.text = read_binary(path);
        parse_header(fixture);
        pad_to_lines(fixture);
        std::sort(fixture.expect.begin(), fixture.expect.end());
        out.push_back(std::move(fixture));
    }
    return out;
}

Codes codes_of(const std::vector<azri::Diagnostic>& diagnostics, bool errors_only = false) {
    Codes out;
    for (const azri::Diagnostic& diagnostic : diagnostics) {
        // A hole is a task (AZ-H0001), not a finding: no header lists it.
        if (diagnostic.severity == azri::Severity::hole) {
            continue;
        }
        if (!errors_only || diagnostic.severity == azri::Severity::error) {
            out.push_back(diagnostic.code);
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::string join(const Codes& codes) {
    std::string out;
    for (const std::string& code : codes) {
        out += out.empty() ? "" : " ";
        out += code;
    }
    return out.empty() ? "none" : out;
}

std::ptrdiff_t count_code(const std::vector<azri::Diagnostic>& diagnostics, const std::string& code) {
    return std::count_if(diagnostics.begin(), diagnostics.end(),
                         [&](const azri::Diagnostic& diagnostic) { return diagnostic.code == code; });
}

// The static check of the command the file stands for: `run` for a panic file.
azri::CheckResult check_fixture(const Fixture& fixture, const azri::SourceFile& source) {
    return fixture.panic.empty() ? azri::check_source(source) : azri::check_source_for_run(source);
}

// Reference §7.2 for one diagnostic: the fix changes the text, its code occurs
// less often afterwards, and no error appears that was not there before.
void check_one_fix(const Fixture& fixture, const std::vector<azri::Diagnostic>& before,
                   const azri::Diagnostic& diagnostic) {
    const std::string fixed = azri::apply_fix(fixture.text, *diagnostic.fix);
    CAPTURE(fixture.name);
    CAPTURE(diagnostic.code);
    CAPTURE(fixed);
    CHECK(fixed != fixture.text);
    const azri::SourceFile again(fixture.name, fixed);
    const azri::CheckResult after = azri::check_source(again);
    CHECK(count_code(after.diagnostics, diagnostic.code) < count_code(before, diagnostic.code));

    Codes allowed = codes_of(before, true);
    if (diagnostic.severity == azri::Severity::error) {
        const auto removed = std::find(allowed.begin(), allowed.end(), diagnostic.code);
        if (removed != allowed.end()) {
            allowed.erase(removed);
        }
    }
    const Codes now = codes_of(after.diagnostics, true);
    CAPTURE(join(allowed));
    CAPTURE(join(now));
    CHECK(std::includes(allowed.begin(), allowed.end(), now.begin(), now.end()));
}

void check_fixes(const Fixture& fixture) {
    const azri::SourceFile source(fixture.name, fixture.text);
    const azri::CheckResult result = check_fixture(fixture, source);
    for (const azri::Diagnostic& diagnostic : result.diagnostics) {
        if (diagnostic.fix.has_value()) {
            check_one_fix(fixture, result.diagnostics, diagnostic);
        }
    }
}

// Reference §6.3, §8.2: the program checks clean for `run`, then panics with
// the stated code and exit code 4.
void check_panic(const Fixture& fixture) {
    const azri::SourceFile source(fixture.name, fixture.text);
    const azri::CheckResult checked = azri::check_source_for_run(source);
    CAPTURE(fixture.name);
    CAPTURE(join(codes_of(checked.diagnostics)));
    if (checked.has_errors() || !checked.file || !checked.resolved || !checked.typed) {
        FAIL_CHECK("a run-panic file must check clean for run");
        return;
    }
    try {
        const azri::ir::Module module =
            azri::lower(source, *checked.file, *checked.resolved, *checked.typed);
        std::ostringstream out;
        std::ostringstream err;
        const azri::RunResult run = azri::run_module(module, {}, out, err);
        CHECK(run.exit_code == kPanicExitCode);
        if (!run.panic.has_value()) {
            FAIL_CHECK("the program did not panic");
            return;
        }
        CHECK(run.panic->code == fixture.panic);
        CHECK(run.panic->severity == azri::Severity::panic);
        CHECK(err.str().find("panic[" + fixture.panic + "]") != std::string::npos);
    } catch (const std::exception& error) {
        FAIL_CHECK((std::string("run threw: ") + error.what()));
    }
}

// The codes of the first column of every table row in the section that starts
// at the heading line beginning with `heading`, up to the next heading.
Codes catalog_section(const std::string& reference, std::string_view heading) {
    Codes out;
    std::istringstream in(reference);
    std::string line;
    bool inside = false;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.rfind('#', 0) == 0) {
            inside = line.rfind(heading, 0) == 0;
            continue;
        }
        if (inside && line.rfind("| AZ-", 0) == 0) {
            const std::size_t end = line.find(' ', 2);
            out.push_back(line.substr(2, end == std::string::npos ? end : end - 2));
        }
    }
    return out;
}

}  // namespace

TEST_CASE("every conformance file states its expectation in a header") {
    const std::vector<Fixture> fixtures = load_fixtures();
    REQUIRE_FALSE(fixtures.empty());
    for (const Fixture& fixture : fixtures) {
        CAPTURE(fixture.name);
        CHECK(fixture.declared);
        CHECK(join(fixture.problems) == "none");
        const bool both = !fixture.panic.empty() && !fixture.expect.empty();
        CHECK_FALSE(both);
    }
}

TEST_CASE("every conformance file reports exactly the codes of its header") {
    for (const Fixture& fixture : load_fixtures()) {
        const azri::SourceFile source(fixture.name, fixture.text);
        const azri::CheckResult result = check_fixture(fixture, source);
        CAPTURE(fixture.name);
        CAPTURE(join(fixture.expect));
        CAPTURE(join(codes_of(result.diagnostics)));
        CHECK(codes_of(result.diagnostics) == fixture.expect);
    }
}

TEST_CASE("every offered fix removes its diagnostic and adds no error (reference §7.2)") {
    for (const Fixture& fixture : load_fixtures()) {
        check_fixes(fixture);
    }
}

TEST_CASE("every run-panic file panics with its code and exit code 4 (reference §6.3)") {
    std::size_t panics = 0;
    for (const Fixture& fixture : load_fixtures()) {
        if (!fixture.panic.empty()) {
            check_panic(fixture);
            ++panics;
        }
    }
    CHECK(panics > 0);
}

TEST_CASE("every code of the reference catalogs §7.4 and §7.5 has a conformance file") {
    // The catalogs §7.4 and §7.5 of the reference live in azri-toolchain.md.
    const std::string reference = read_binary(fs::path(AZRI_SOURCE_DIR) / "Docs" / "reference" / "azri-toolchain.md");
    REQUIRE_FALSE(reference.empty());
    const Codes checker = catalog_section(reference, "### 7.4");
    const Codes runtime = catalog_section(reference, "### 7.5");
    CHECK_FALSE(checker.empty());
    CHECK_FALSE(runtime.empty());

    std::set<std::string> catalog(checker.begin(), checker.end());
    catalog.insert(runtime.begin(), runtime.end());
    std::set<std::string> covered;
    for (const Fixture& fixture : load_fixtures()) {
        covered.insert(fixture.expect.begin(), fixture.expect.end());
        if (!fixture.panic.empty()) {
            covered.insert(fixture.panic);
        }
    }
    // Codes a single conformance source file cannot reach; other tests prove them.
    // - AZ-W0002 compares a file with a receipt in `<ancestor>/.azri/receipts.jsonl`,
    //   which a source file cannot carry: tests/receipts_test.cpp and
    //   tests/cli_test.cpp.
    // - AZ-P0010 needs RunHooks::step_limit, which `azri run` never sets (only
    //   `azri mcp` does): tests/vm_test.cpp and tests/mcp_tools_test.cpp.
    // - AZ-H0001 is a task, not a finding: no `expect:` header lists it, and the
    //   test case above proves that none_typed_hole.azr checks with holes only.
    // - AZ-E0111 needs `azri run` or `azri test` on a program with a hole, which a
    //   check-based header cannot ask for: the same test case and tests/hole_test.cpp.
    // - AZ-E0207 to AZ-E0212 (modules, M1) need a program of several files, and a
    //   conformance file is checked on its own (`use` lines kept, never followed):
    //   tests/modules_test.cpp, on the programs of tests/modules/.
    // No other code is exempt.
    const std::set<std::string> not_in_a_source_file = {
        "AZ-W0002", "AZ-P0010", "AZ-H0001", "AZ-E0111", "AZ-E0207",
        "AZ-E0208", "AZ-E0209", "AZ-E0210", "AZ-E0211", "AZ-E0212"};
    for (const std::string& code : catalog) {
        CAPTURE(code);
        if (not_in_a_source_file.count(code) == 1) {
            CHECK(covered.count(code) == 0);
            continue;
        }
        CHECK(covered.count(code) == 1);
    }
    // A code in a header that the catalogs do not list is a typo.
    for (const std::string& code : covered) {
        CAPTURE(code);
        CHECK(catalog.count(code) == 1);
    }
}

TEST_CASE("none_typed_hole.azr checks with holes only, and run and test refuse it (reference §5.2)") {
    const std::string name = "none_typed_hole.azr";
    const std::string text = read_binary(fs::path(AZRI_SOURCE_DIR) / "tests" / "conformance" / name);
    REQUIRE_FALSE(text.empty());
    const azri::SourceFile source(name, text);
    const azri::CheckResult checked = azri::check_source(source);
    CHECK_FALSE(checked.has_errors());
    std::size_t holes = 0;
    for (const azri::Diagnostic& diagnostic : checked.diagnostics) {
        CHECK(diagnostic.code == "AZ-H0001");
        CHECK(diagnostic.severity == azri::Severity::hole);
        ++holes;
    }
    CHECK(holes == 2);
    const Codes two_refusals{"AZ-E0111", "AZ-E0111"};
    const azri::CheckResult run = azri::check_source_for_run(source);
    CHECK(run.has_errors());
    CHECK(codes_of(run.diagnostics) == two_refusals);
    const azri::CheckResult test = azri::check_source_for_test(source);
    CHECK(test.has_errors());
    CHECK(codes_of(test.diagnostics) == two_refusals);
}
