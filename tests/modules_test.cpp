// Modules (M1-2, M1-3, Docs/specs/2026-12-08-azri-modules-m1.md §3-§5): the
// program loader and the resolver across modules, on the programs of
// tests/modules/, and the lowering that links a program into one image.
// Each of AZ-E0207 to AZ-E0212 has a failing program and a passing neighbour;
// every failing check names the exact code, file and span, and the fix where §4
// gives one. A directory holds the roots of one code and the modules they use.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <doctest.h>

#include "azri/cli.hpp"
#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/ir.hpp"
#include "azri/lower.hpp"
#include "azri/program.hpp"
#include "azri/source.hpp"

namespace {

namespace fs = std::filesystem;

std::string read_bytes(const std::string& path) {
    std::ifstream in(fs::path(path), std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

// A file of tests/modules/, read whole; its path is the one every module of its
// program is read beside.
azri::SourceFile load(const std::string& relative) {
    const std::string path =
        (fs::path(AZRI_SOURCE_DIR) / "tests" / "modules" / relative).generic_string();
    return azri::SourceFile(path, read_bytes(path));
}

std::string file_name(const std::string& path) {
    const std::size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

// One diagnostic of a program and the file it belongs to.
struct Found {
    std::string file;
    const azri::SourceFile* source = nullptr;
    azri::Diagnostic diagnostic;
};

std::vector<Found> found(const azri::Program& program) {
    std::vector<Found> out;
    for (const azri::ProgramModule& module : program.modules) {
        for (const azri::Diagnostic& diagnostic : module.diagnostics) {
            out.push_back(Found{file_name(module.source->path()), module.source, diagnostic});
        }
    }
    return out;
}

// `file code: message` per diagnostic, for the failure report.
std::string listing(const azri::Program& program) {
    std::string out;
    for (const Found& entry : found(program)) {
        out += entry.file + " " + entry.diagnostic.code + ": " + entry.diagnostic.message + "\n";
    }
    return out.empty() ? "none" : out;
}

// The span of occurrence `index` (from 0) of `needle` in `text`.
azri::Span span_of(std::string_view text, std::string_view needle, std::size_t index = 0) {
    std::size_t at = text.find(needle);
    for (std::size_t seen = 0; seen < index && at != std::string_view::npos; ++seen) {
        at = text.find(needle, at + 1);
    }
    REQUIRE(at != std::string_view::npos);
    const auto start = static_cast<std::uint32_t>(at);
    return azri::Span{start, static_cast<std::uint32_t>(start + needle.size())};
}

void check_span(azri::Span actual, azri::Span expected) {
    CHECK(actual.start == expected.start);
    CHECK(actual.end == expected.end);
}

azri::Program check(const azri::SourceFile& root) {
    return azri::check_program(root, azri::CheckMode::check);
}

// The one diagnostic of a program that must report exactly one.
Found only(const azri::Program& program) {
    const std::vector<Found> all = found(program);
    CAPTURE(listing(program));
    REQUIRE(all.size() == 1);
    return all.front();
}

void check_clean(const std::string& relative) {
    const azri::SourceFile root = load(relative);
    REQUIRE_FALSE(root.text().empty());
    const azri::Program program = check(root);
    CAPTURE(relative);
    CAPTURE(listing(program));
    CHECK(found(program).empty());
}

}  // namespace

TEST_CASE("a program of three modules checks clean across modules") {
    // main.azr uses Books and Ledger, books.azr uses Ledger. Across modules it
    // calls qualified functions, names qualified types, builds `Books.Sale { .. }`,
    // matches `Ledger.Kind.Income`, calls `Ledger.Amount.from` and reads the `pub`
    // field `posted.kind`.
    const azri::SourceFile root = load("three/main.azr");
    REQUIRE_FALSE(root.text().empty());
    const azri::Program program = check(root);
    CAPTURE(listing(program));
    CHECK(found(program).empty());
    REQUIRE(program.modules.size() == 3);
    CHECK(program.modules[0].name == "Main");
    CHECK(program.modules[1].name == "Books");
    CHECK(program.modules[2].name == "Ledger");
    CHECK(file_name(program.modules[1].source->path()) == "books.azr");
    CHECK(file_name(program.modules[2].source->path()) == "ledger.azr");
    // Dependencies first, the root last; every module is checked once.
    const std::vector<std::size_t> dependencies_first{2, 1, 0};
    CHECK(program.order == dependencies_first);
    for (const azri::ProgramModule& module : program.modules) {
        CHECK(module.typed != nullptr);
    }
}

TEST_CASE("lowering links every module of a program into one image (M1-3)") {
    const azri::SourceFile root = load("three/main.azr");
    const azri::Program program = azri::check_program(root, azri::CheckMode::run);
    CAPTURE(listing(program));
    REQUIRE_FALSE(program.has_errors());
    const azri::ir::Module module = azri::lower_program(program);
    CHECK_FALSE(azri::ir::verify(module).has_value());
    // Program::order is Ledger, Books, Main: the root keeps file 0 (`path`,
    // `text`), the others follow in that order.
    CHECK(module.path == root.path());
    REQUIRE(module.files.size() == 2);
    CHECK(file_name(module.files[0].path) == "ledger.azr");
    CHECK(file_name(module.files[1].path) == "books.azr");
    const std::vector<std::string> names{"Ledger.make_entry", "Ledger.signed",
                                         "Books.sale_entry", "describe", "main"};
    const std::vector<std::uint32_t> files{1, 1, 2, 0, 0};
    REQUIRE(module.functions.size() == names.size());
    for (std::size_t index = 0; index < names.size(); ++index) {
        CHECK(module.functions[index].name == names[index]);
        CHECK(module.functions[index].file == files[index]);
    }
    REQUIRE(module.entry.has_value());
    CHECK(*module.entry == 4);
    // One declaration per type, whichever module names it: Entry and Sale, Kind,
    // Amount. Entry's `kind` field is the one Kind.
    REQUIRE(module.structs.size() == 2);
    CHECK(module.structs[0].name == "Entry");
    CHECK(module.structs[1].name == "Sale");
    REQUIRE(module.enums.size() == 1);
    CHECK(module.enums[0].name == "Kind");
    CHECK(module.semantics.size() == 1);
    REQUIRE_FALSE(module.structs[0].fields.empty());
    CHECK(module.structs[0].fields[0].type.kind == azri::ir::TypeKind::user_enum);
    CHECK(module.structs[0].fields[0].type.decl == 0);
    // `M.f(...)` calls the one function of f.
    const auto calls = [&](std::size_t caller, std::uint32_t callee) {
        for (const azri::ir::Instruction& instruction : module.functions[caller].code) {
            if (instruction.op == azri::ir::Op::call && instruction.a == callee) {
                return true;
            }
        }
        return false;
    };
    CHECK(calls(2, 0));  // Books.sale_entry -> Ledger.make_entry
    CHECK(calls(4, 2));  // main -> Books.sale_entry
    CHECK(calls(4, 1));  // main -> Ledger.signed
    CHECK(calls(4, 3));  // main -> describe
}

TEST_CASE("run and test execute a program of several modules") {
    const azri::SourceFile root = load("three/main.azr");
    std::ostringstream out;
    std::ostringstream err;
    CHECK(azri::run_command(azri::Command::run, root, {}, false, out, err) == 0);
    CHECK(out.str() == "income\n25\n");
    CHECK(err.str().empty());
    // No module has a test case: zero executed is still not a pass.
    std::ostringstream test_out;
    std::ostringstream test_err;
    CHECK(azri::run_command(azri::Command::test, root, {}, false, test_out, test_err) == 1);
    CHECK(test_out.str() == "test result: 0 passed, 0 failed, 0 executed\n");
    CHECK(test_err.str().empty());
}

TEST_CASE("a root without use lines checks exactly like check_source") {
    for (const char* name : {"none_hello.azr", "e0309_missing_variant.azr", "w0001_unreachable.azr",
                             "e0007_layout.azr", "none_typed_hole.azr"}) {
        const std::string path =
            (fs::path(AZRI_SOURCE_DIR) / "tests" / "conformance" / name).generic_string();
        const azri::SourceFile source(name, read_bytes(path));
        REQUIRE_FALSE(source.text().empty());
        const azri::CheckResult single = azri::check_source(source);
        const azri::Program program = check(source);
        REQUIRE(program.modules.size() == 1);
        const std::vector<azri::Diagnostic>& again = program.modules.front().diagnostics;
        CAPTURE(name);
        REQUIRE(again.size() == single.diagnostics.size());
        for (std::size_t index = 0; index < again.size(); ++index) {
            CHECK(again[index].code == single.diagnostics[index].code);
            CHECK(again[index].message == single.diagnostics[index].message);
            check_span(again[index].span, single.diagnostics[index].span);
            CHECK(again[index].fix.has_value() == single.diagnostics[index].fix.has_value());
        }
        CHECK(azri::render_text(source, again) == azri::render_text(source, single.diagnostics));
    }
}

TEST_CASE("AZ-E0207: a missing module file, fixed to the one module within edit distance 2") {
    const azri::SourceFile root = load("e0207/bad.azr");
    const Found entry = only(check(root));
    CHECK(entry.diagnostic.code == "AZ-E0207");
    CHECK(entry.file == "bad.azr");
    const azri::Span name = span_of(root.text(), "Ledgr");
    check_span(entry.diagnostic.span, name);
    REQUIRE(entry.diagnostic.fix.has_value());
    REQUIRE(entry.diagnostic.fix->edits.size() == 1);
    check_span(entry.diagnostic.fix->edits.front().span, name);
    CHECK(entry.diagnostic.fix->edits.front().replacement == "Ledger");
    check_clean("e0207/good.azr");
}

TEST_CASE("AZ-E0207: a module file present only under another letter case, on every platform") {
    // `use Tally` names `tally.azr`; the directory holds `Tally.azr`. A
    // case-insensitive file system would read it, a case-sensitive one would not.
    const azri::SourceFile root = load("e0207/case.azr");
    const Found entry = only(check(root));
    CHECK(entry.diagnostic.code == "AZ-E0207");
    CHECK(entry.file == "case.azr");
    check_span(entry.diagnostic.span, span_of(root.text(), "Tally"));
    CHECK(entry.diagnostic.message.find("found Tally.azr") != std::string::npos);
    CHECK_FALSE(entry.diagnostic.fix.has_value());
}

TEST_CASE("AZ-E0208: a private item named from another module gives both sides (D10)") {
    const azri::SourceFile root = load("e0208/bad.azr");
    const Found entry = only(check(root));
    CHECK(entry.diagnostic.code == "AZ-E0208");
    CHECK(entry.file == "bad.azr");
    check_span(entry.diagnostic.span, span_of(root.text(), "Ledger.base"));
    CHECK_FALSE(entry.diagnostic.fix.has_value());
    // The use site is bad.azr:8 (where the diagnostic is), the definition ledger.azr:3.
    CHECK(root.location(entry.diagnostic.span.start).line == 8);
    CHECK(entry.diagnostic.message.find("ledger.azr:3") != std::string::npos);
    const std::string text = azri::render_text(root, {entry.diagnostic});
    CHECK(text.find("bad.azr:8:") != std::string::npos);
    CHECK(text.find("ledger.azr:3") != std::string::npos);
    check_clean("e0208/good.azr");
}

TEST_CASE("AZ-E0209: a use cycle is reported at the closing use line, its modules in order") {
    const azri::SourceFile root = load("e0209/bad.azr");
    const azri::Program program = check(root);  // owns the module sources `entry` points to
    const Found entry = only(program);
    CHECK(entry.diagnostic.code == "AZ-E0209");
    CHECK(entry.file == "beta.azr");
    REQUIRE(entry.source != nullptr);
    check_span(entry.diagnostic.span, span_of(entry.source->text(), "use Alpha"));
    CHECK(entry.diagnostic.message.find("Alpha -> Beta -> Alpha") != std::string::npos);
    CHECK_FALSE(entry.diagnostic.fix.has_value());

    // A module that uses itself is a cycle of one module.
    const azri::SourceFile loop = load("e0209/loop.azr");
    const Found self = only(check(loop));
    CHECK(self.diagnostic.code == "AZ-E0209");
    CHECK(self.file == "loop.azr");
    check_span(self.diagnostic.span, span_of(loop.text(), "use Loop"));
    CHECK(self.diagnostic.message.find("Loop -> Loop") != std::string::npos);
    check_clean("e0209/good.azr");
}

TEST_CASE("AZ-E0210: an unused use line, fixed by deleting it") {
    const azri::SourceFile root = load("e0210/bad.azr");
    const Found entry = only(check(root));
    CHECK(entry.diagnostic.code == "AZ-E0210");
    CHECK(entry.file == "bad.azr");
    const azri::Span line = span_of(root.text(), "use Ledger");
    check_span(entry.diagnostic.span, line);
    REQUIRE(entry.diagnostic.fix.has_value());
    REQUIRE(entry.diagnostic.fix->edits.size() == 1);
    // The only `use` line goes with the blank line after it, so the layout holds.
    check_span(entry.diagnostic.fix->edits.front().span,
               azri::Span{line.start, span_of(root.text(), "entry").start});
    CHECK(entry.diagnostic.fix->edits.front().replacement.empty());
    const std::string fixed = azri::apply_fix(root.text(), *entry.diagnostic.fix);
    CHECK(fixed.find("module Bad\n\nentry main()") == 0);
    check_clean("e0210/good.azr");
}

TEST_CASE("AZ-E0211: a pub signature that names a private type") {
    const azri::SourceFile root = load("e0211/bad.azr");
    const azri::Program program = check(root);  // owns the module sources `entry` points to
    const Found entry = only(program);
    CHECK(entry.diagnostic.code == "AZ-E0211");
    CHECK(entry.file == "vault.azr");
    REQUIRE(entry.source != nullptr);
    const std::string_view vault = entry.source->text();
    const azri::Span arrow = span_of(vault, "-> Coin");
    check_span(entry.diagnostic.span, azri::Span{arrow.start + 3, arrow.end});
    CHECK(entry.diagnostic.message.find("vault.azr:3") != std::string::npos);
    CHECK_FALSE(entry.diagnostic.fix.has_value());
    check_clean("e0211/good.azr");
}

TEST_CASE("AZ-E0212: entry main in a module other than the root") {
    const azri::SourceFile root = load("e0212/bad.azr");
    const azri::Program program = check(root);  // owns the module sources `entry` points to
    const Found entry = only(program);
    CHECK(entry.diagnostic.code == "AZ-E0212");
    CHECK(entry.file == "tool.azr");
    REQUIRE(entry.source != nullptr);
    check_span(entry.diagnostic.span,
               span_of(entry.source->text(), "entry main() -> ExitCode"));
    CHECK_FALSE(entry.diagnostic.fix.has_value());
    check_clean("e0212/good.azr");
}

TEST_CASE("AZ-E0202: the same module used twice, and a type named like a used module") {
    const azri::SourceFile twice = load("names/dup_use.azr");
    const Found duplicate = only(check(twice));
    CHECK(duplicate.diagnostic.code == "AZ-E0202");
    CHECK(duplicate.file == "dup_use.azr");
    check_span(duplicate.diagnostic.span, span_of(twice.text(), "Ledger", 1));

    const azri::SourceFile clash = load("names/type_clash.azr");
    const Found type = only(check(clash));
    CHECK(type.diagnostic.code == "AZ-E0202");
    CHECK(type.file == "type_clash.azr");
    check_span(type.diagnostic.span, span_of(clash.text(), "Ledger", 1));
    check_clean("names/good.azr");
}

TEST_CASE("AZ-E0201: an unqualified pub item of a used module, fixed by qualifying it") {
    const azri::SourceFile root = load("names/unqualified.azr");
    const Found entry = only(check(root));
    CHECK(entry.diagnostic.code == "AZ-E0201");
    CHECK(entry.file == "unqualified.azr");
    const azri::Span name = span_of(root.text(), "zero");
    check_span(entry.diagnostic.span, name);
    REQUIRE(entry.diagnostic.fix.has_value());
    REQUIRE(entry.diagnostic.fix->edits.size() == 1);
    check_span(entry.diagnostic.fix->edits.front().span, azri::Span{name.start, name.start});
    CHECK(entry.diagnostic.fix->edits.front().replacement == "Ledger.");
}

TEST_CASE("AZ-E0317 in a type position gets the fixes of the value path") {
    const auto unknown_type = [](const azri::Program& program) {
        std::vector<Found> out;
        for (const Found& entry : found(program)) {
            if (entry.diagnostic.code == "AZ-E0317") {
                out.push_back(entry);
            }
        }
        return out;
    };

    // `Page` that only the used module Shelf declares `pub`: qualify it.
    const azri::SourceFile bare = load("names/type_unqualified.azr");
    const azri::Program unqualified = check(bare);
    CAPTURE(listing(unqualified));
    const std::vector<Found> first = unknown_type(unqualified);
    REQUIRE(first.size() == 1);
    CHECK(first.front().file == "type_unqualified.azr");
    const azri::Span page = span_of(bare.text(), "Page");
    check_span(first.front().diagnostic.span, page);
    REQUIRE(first.front().diagnostic.fix.has_value());
    REQUIRE(first.front().diagnostic.fix->edits.size() == 1);
    check_span(first.front().diagnostic.fix->edits.front().span,
               azri::Span{page.start, page.start});
    CHECK(first.front().diagnostic.fix->edits.front().replacement == "Shelf.");

    // `Shelf.Pge` that Shelf does not declare: its one `pub` type within edit
    // distance 2.
    const azri::SourceFile typo = load("names/type_misspelled.azr");
    const azri::Program misspelled = check(typo);
    CAPTURE(listing(misspelled));
    const std::vector<Found> second = unknown_type(misspelled);
    REQUIRE(second.size() == 1);
    CHECK(second.front().file == "type_misspelled.azr");
    const azri::Span name = span_of(typo.text(), "Shelf.Pge");
    check_span(second.front().diagnostic.span, name);
    REQUIRE(second.front().diagnostic.fix.has_value());
    REQUIRE(second.front().diagnostic.fix->edits.size() == 1);
    check_span(second.front().diagnostic.fix->edits.front().span, name);
    CHECK(second.front().diagnostic.fix->edits.front().replacement == "Shelf.Page");
}

TEST_CASE("a type mismatch against another module's pub signature gives both sides (D10)") {
    const azri::SourceFile root = load("names/mismatch.azr");
    const Found entry = only(check(root));
    CHECK(entry.diagnostic.code == "AZ-E0301");
    CHECK(entry.file == "mismatch.azr");
    check_span(entry.diagnostic.span, span_of(root.text(), "\"two\""));
    // The use site is mismatch.azr:8, the definition of `Ledger.double` ledger.azr:9.
    CHECK(root.location(entry.diagnostic.span.start).line == 8);
    CHECK(entry.diagnostic.message.find("Ledger.double") != std::string::npos);
    CHECK(entry.diagnostic.message.find("ledger.azr:9") != std::string::npos);
    const std::string text = azri::render_text(root, {entry.diagnostic});
    CHECK(text.find("mismatch.azr:8:") != std::string::npos);
    CHECK(text.find("ledger.azr:9") != std::string::npos);
}
