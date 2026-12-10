// COL1-3 (Docs/specs/2026-12-09-azri-collections-col1.md, decision C1): the
// built-in list type is `List<T>` and its append method is `add(item:)`.
//
// Transition, until COL1-3b renames bench/ai: the old spellings `Vector<T>` and
// `push(x:)` still check and run with exactly the meaning of `List<T>` and
// `add(item:)`, with no diagnostic. COL1-3b turns them into AZ-E0201 with a fix.
// This file pins the transition: one program written both ways checks cleanly
// and prints the same output. It is, with the dated Docs records, the only place
// that spells the old names.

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

TEST_CASE("the old spelling Vector<T> with push(x:) checks without a diagnostic and runs") {
    const std::string text = program_text("Vector", "push(x: ");
    CHECK(codes_of(text) == "none");
    const Ran ran = run_program(text);
    CHECK(ran.code == 0);
    CHECK(ran.out == "6\n3\n");
}

TEST_CASE("both spellings of the program print the same output") {
    const Ran fresh = run_program(program_text("List", "add(item: "));
    const Ran old = run_program(program_text("Vector", "push(x: "));
    CHECK(fresh.code == old.code);
    CHECK(fresh.out == old.out);
    CHECK_FALSE(fresh.out.empty());
}
