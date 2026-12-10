// COL1-3d (Docs/specs/2026-12-09-azri-collections-col1.md, decision C1): the
// built-in list type is `List<T>` and its append method is `add(item:)`.
//
// The old spellings `Vector<T>` and `push(x:)` have no alias: each is AZ-E0201
// with a machine-applicable fix, `Vector` to `List` (type arguments kept) and
// `push(x:` to `add(item:`. This file pins that: the code, the fix text and its
// span for each spelling, and that the fixed program checks and prints the same
// output as the `List` spelling. It is, with the dated Docs records, the only
// place that spells the old names.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

#include <doctest.h>

#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/ir.hpp"
#include "azri/lower.hpp"
#include "azri/source.hpp"
#include "azri/vm.hpp"

namespace {

// One program, spelled with `list` as the list type name and `append` as the
// append call up to its argument (`push(x: ` or `add(item: `).
std::string program_text(const std::string& list, const std::string& append) {
    std::string text;
    const auto line = [&text](const std::string& value) {
        text += value;
        text += '\n';
    };
    line("module Transition");
    line("");
    line("struct Bag { items: " + list + "<Int64> }");
    line("");
    line("fn fill(values: Mut<" + list + "<Int64>>) -> Unit");
    line("effects: none");
    line("{");
    line("    values." + append + "3)");
    line("}");
    line("");
    line("fn sum(values: Ref<" + list + "<Int64>>) -> Int64");
    line("effects: none");
    line("{");
    line("    let mut total: Int64 = 0");
    line("    let mut index: Int64 = 0");
    line("    while index < values.length() {");
    line("        total = total + values[index]");
    line("        index = index + 1");
    line("    }");
    line("    return total");
    line("}");
    line("");
    line("entry main() -> ExitCode");
    line("effects: io.stdout");
    line("{");
    line("    let mut values: " + list + "<Int64> = " + list + "<Int64>.empty()");
    line("    values." + append + "1)");
    line("    values." + append + "2)");
    line("    fill(values: mut values)");
    line("    print(text: sum(values: ref values).to_string())");
    line("    print(text: values.length().to_string())");
    line("    return ExitCode.Success");
    line("}");
    return text;
}

std::string codes_of(const std::string& text) {
    const azri::SourceFile source("transition.azr", text);
    std::string out;
    for (const azri::Diagnostic& diagnostic : azri::check_source(source).diagnostics) {
        out += out.empty() ? diagnostic.code : " " + diagnostic.code;
    }
    return out.empty() ? "none" : out;
}

struct Ran {
    int code = -1;
    std::string out;
};

// What `azri run` does after reading the file: check for run, lower, execute.
Ran run_program(const std::string& text) {
    const azri::SourceFile source("transition.azr", text);
    const azri::CheckResult checked = azri::check_source_for_run(source);
    Ran ran;
    if (checked.has_errors() || !checked.file || !checked.resolved || !checked.typed) {
        return ran;
    }
    const azri::ir::Module module =
        azri::lower(source, *checked.file, *checked.resolved, *checked.typed);
    std::ostringstream out;
    std::ostringstream err;
    const azri::RunResult result = azri::run_module(module, {}, out, err);
    ran.code = result.exit_code;
    ran.out = out.str();
    return ran;
}

}  // namespace

TEST_CASE("List<T> with add(item:) checks without a diagnostic and runs") {
    const std::string text = program_text("List", "add(item: ");
    CHECK(codes_of(text) == "none");
    const Ran ran = run_program(text);
    CHECK(ran.code == 0);
    CHECK(ran.out == "6\n3\n");
}

namespace {

std::vector<azri::Diagnostic> diagnostics_of(const std::string& text) {
    const azri::SourceFile source("transition.azr", text);
    return azri::check_source(source).diagnostics;
}

std::vector<azri::Diagnostic> unresolved_of(const std::string& text) {
    std::vector<azri::Diagnostic> found;
    for (azri::Diagnostic& diagnostic : diagnostics_of(text)) {
        if (diagnostic.code == "AZ-E0201") {
            found.push_back(std::move(diagnostic));
        }
    }
    return found;
}

std::string replaced(std::string text, const std::string& from, const std::string& to) {
    const std::size_t at = text.find(from);
    REQUIRE(at != std::string::npos);
    text.replace(at, from.size(), to);
    return text;
}

std::string slice_of(const std::string& text, azri::Span span) {
    return text.substr(span.start, span.end - span.start);
}

// Applies the fix of every diagnostic that has one. The last in the file goes
// first, so every edit still refers to the bytes it was made for.
std::string apply_fixes(std::string text, std::vector<azri::Diagnostic> diagnostics) {
    std::erase_if(diagnostics, [](const azri::Diagnostic& diagnostic) {
        return !diagnostic.fix || diagnostic.fix->edits.empty();
    });
    std::ranges::sort(diagnostics, [](const azri::Diagnostic& a, const azri::Diagnostic& b) {
        return a.fix->edits.front().span.start > b.fix->edits.front().span.start;
    });
    for (const azri::Diagnostic& diagnostic : diagnostics) {
        text = azri::apply_fix(text, *diagnostic.fix);
    }
    return text;
}

// `text` has one `Vector` and no other diagnostic of that code: the type written
// there is AZ-E0201, its fix swaps the name for `List`, and the fixed program checks.
void check_vector_fix(const std::string& text) {
    const std::size_t at = text.find("Vector");
    REQUIRE(at != std::string::npos);
    const auto start = static_cast<std::uint32_t>(at);
    const auto end = static_cast<std::uint32_t>(at + 6);
    const std::vector<azri::Diagnostic> found = unresolved_of(text);
    REQUIRE(found.size() == 1);
    const azri::Diagnostic& diagnostic = found.front();
    CHECK(diagnostic.span.start == start);
    CHECK(diagnostic.span.end == end);
    CHECK(diagnostic.message.find("`List`") != std::string::npos);
    REQUIRE(diagnostic.fix.has_value());
    CHECK(diagnostic.fix->title == "replace `Vector` with `List`");
    REQUIRE(diagnostic.fix->edits.size() == 1);
    const azri::TextEdit& edit = diagnostic.fix->edits.front();
    CHECK(edit.span.start == start);
    CHECK(edit.span.end == end);
    CHECK(edit.replacement == "List");
    CHECK(codes_of(azri::apply_fix(text, *diagnostic.fix)) == "none");
}

}  // namespace

TEST_CASE("the old spelling gives AZ-E0201 with the fix") {
    const std::string fresh = program_text("List", "add(item: ");

    // Vector<T> in a let type, in a parameter type and in a static call.
    check_vector_fix(replaced(fresh, "let mut values: List<Int64>", "let mut values: Vector<Int64>"));
    check_vector_fix(replaced(fresh, "fn sum(values: Ref<List<Int64>>)", "fn sum(values: Ref<Vector<Int64>>)"));
    check_vector_fix(replaced(fresh, "= List<Int64>.empty()", "= Vector<Int64>.empty()"));

    // .push(x: v) on a list, through a Mut<List<T>> parameter and on a local.
    const std::string pushed = program_text("List", "push(x: ");
    const std::vector<azri::Diagnostic> found = unresolved_of(pushed);
    REQUIRE(found.size() == 3);
    for (const azri::Diagnostic& diagnostic : found) {
        CHECK(slice_of(pushed, diagnostic.span) == "push");
        CHECK(diagnostic.message.find("`add(item:)`") != std::string::npos);
        REQUIRE(diagnostic.fix.has_value());
        CHECK(diagnostic.fix->title == "replace `push(x:` with `add(item:`");
        REQUIRE(diagnostic.fix->edits.size() == 1);
        const azri::TextEdit& edit = diagnostic.fix->edits.front();
        CHECK(slice_of(pushed, edit.span) == "push(x");
        CHECK(edit.replacement == "add(item");
    }
    const std::string fixed = apply_fixes(pushed, found);
    CHECK(fixed == fresh);
    CHECK(codes_of(fixed) == "none");
}

TEST_CASE("the fixed old spelling prints the same output as the List spelling") {
    const Ran fresh = run_program(program_text("List", "add(item: "));
    CHECK(fresh.code == 0);
    CHECK_FALSE(fresh.out.empty());

    // Vector<T> hides every push(x:) from the checker until its fix is applied,
    // so the fixes come in rounds, as `azri check` shows them.
    std::string text = program_text("Vector", "push(x: ");
    CHECK(codes_of(text) != "none");
    for (int round = 0; round < 3 && codes_of(text) != "none"; ++round) {
        text = apply_fixes(text, diagnostics_of(text));
    }
    CHECK(codes_of(text) == "none");
    CHECK(text == program_text("List", "add(item: "));
    const Ran fixed = run_program(text);
    CHECK(fixed.code == fresh.code);
    CHECK(fixed.out == fresh.out);
}
