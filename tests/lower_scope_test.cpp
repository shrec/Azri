#include <cstddef>
#include <initializer_list>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <doctest.h>

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/ir.hpp"
#include "azri/lexer.hpp"
#include "azri/lower.hpp"
#include "azri/parser.hpp"
#include "azri/resolve.hpp"
#include "azri/source.hpp"
#include "azri/typecheck.hpp"
#include "azri/vm.hpp"

// Scope elision (VM-4): a block that binds no local of its own emits no
// scope_begin/scope_end; one that binds a local emits the pair as before, and
// the destroy events (reference §6.5) are the same either way.

namespace {

namespace ast = azri::ast;
using azri::ir::Op;

azri::ir::Module checked_module(const std::string& text) {
    const azri::SourceFile source("test.azr", text);
    azri::DiagnosticSink sink;
    const std::vector<azri::Token> tokens = azri::lex(source, sink);
    const ast::File file = azri::parse(source, tokens, sink);
    const azri::ResolvedProgram resolved = azri::resolve(source, file, sink);
    const azri::TypedProgram typed = azri::check_types(source, file, resolved, sink);
    for (const azri::Diagnostic& diagnostic : sink.all()) {
        CAPTURE(diagnostic.code);
        CAPTURE(diagnostic.message);
        REQUIRE(diagnostic.severity != azri::Severity::error);
    }
    azri::ir::Module module = azri::lower(source, file, resolved, typed);
    const std::optional<std::string> problem = azri::ir::verify(module);
    CHECK_FALSE(problem.has_value());
    return module;
}

std::string program(std::initializer_list<std::string_view> lines) {
    std::string out;
    for (const std::string_view line : lines) {
        out += line;
        out += '\n';
    }
    return out;
}

const azri::ir::Function& function_named(const azri::ir::Module& module, std::string_view name) {
    for (const azri::ir::Function& each : module.functions) {
        if (each.name == name) {
            return each;
        }
    }
    FAIL("no function named " << name);
    return module.functions.front();
}

std::size_t count_op(const azri::ir::Module& module, std::string_view name, Op op) {
    std::size_t count = 0;
    for (const azri::ir::Instruction& each : function_named(module, name).code) {
        count += each.op == op ? 1 : 0;
    }
    return count;
}

// The destroy events of `function`, as "local" names, in order; `keep` limits
// them to the locals the test spells out (parameters and results excluded).
std::vector<std::string> destroyed(const azri::ir::Module& module, std::string_view function,
                                   const std::vector<std::string>& keep) {
    std::vector<std::string> events;
    azri::RunHooks hooks;
    hooks.on_destroy = [&](const azri::DestroyEvent& event) {
        if (event.function != function) {
            return;
        }
        for (const std::string& name : keep) {
            if (event.local == name) {
                events.push_back(name);
            }
        }
    };
    std::ostringstream out;
    std::ostringstream err;
    const azri::RunResult result = azri::run_module(module, {}, out, err, hooks);
    CHECK(result.exit_code == 0);
    return events;
}

}  // namespace

TEST_CASE("a while body without let has no scope pair; with let it keeps one") {
    const std::string text = program({
        "module Test",
        "",
        "fn plain(n: Int64) -> Int64",
        "effects: none",
        "{",
        "    let mut i: Int64 = 0",
        "    while i < n {",
        "        i = i + 1",
        "    }",
        "    return i",
        "}",
        "",
        "fn binding(n: Int64) -> Int64",
        "effects: none",
        "{",
        "    let mut i: Int64 = 0",
        "    while i < n {",
        "        let step: Int64 = 1",
        "        i = i + step",
        "    }",
        "    return i",
        "}",
        "",
        "entry main() -> ExitCode",
        "effects: none",
        "{",
        "    let a: Int64 = plain(n: 3)",
        "    let b: Int64 = binding(n: 3)",
        "    return ExitCode.Success",
        "}",
    });
    const azri::ir::Module module = checked_module(text);
    CHECK(count_op(module, "plain", Op::scope_begin) == 0);
    CHECK(count_op(module, "plain", Op::scope_end) == 0);
    CHECK(count_op(module, "binding", Op::scope_begin) == 1);
    CHECK(count_op(module, "binding", Op::scope_end) == 1);
}

TEST_CASE("an outer block without let keeps only the nested block's pair") {
    const std::string text = program({
        "module Test",
        "",
        "fn nest(flag: Int64) -> Unit",
        "effects: none",
        "{",
        "    if flag == 1 {",
        "        if flag == 1 {",
        "            let inner: Int64 = 2",
        "        }",
        "    }",
        "}",
        "",
        "entry main() -> ExitCode",
        "effects: none",
        "{",
        "    nest(flag: 1)",
        "    return ExitCode.Success",
        "}",
    });
    const azri::ir::Module module = checked_module(text);
    CHECK(count_op(module, "nest", Op::scope_begin) == 1);
    CHECK(count_op(module, "nest", Op::scope_end) == 1);
    CHECK(destroyed(module, "nest", {"inner"}) == std::vector<std::string>{"inner"});
}

TEST_CASE("destroy events of nested scopes: inner first, then the outer locals in reverse") {
    const std::string text = program({
        "module Test",
        "",
        "fn nest(flag: Int64) -> Unit",
        "effects: none",
        "{",
        "    let first: String = \"first\"",
        "    if flag == 1 {",
        "        let middle: String = \"middle\"",
        "        if flag == 1 {",
        "            let inner: String = \"inner\"",
        "        }",
        "    }",
        "    if flag == 1 {",
        "        if flag == 1 {",
        "            let deep: String = \"deep\"",
        "        }",
        "    }",
        "    let last: String = \"last\"",
        "}",
        "",
        "entry main() -> ExitCode",
        "effects: none",
        "{",
        "    nest(flag: 1)",
        "    return ExitCode.Success",
        "}",
    });
    const azri::ir::Module module = checked_module(text);
    const std::vector<std::string> expected{"inner", "middle", "deep", "last", "first"};
    CHECK(destroyed(module, "nest", {"first", "middle", "inner", "deep", "last"}) == expected);
}

TEST_CASE("an early return inside a scope destroys every open scope's locals at once") {
    const std::string text = program({
        "module Test",
        "",
        "fn early(flag: Int64) -> Int64",
        "effects: none",
        "{",
        "    let outer: String = \"outer\"",
        "    if flag == 1 {",
        "        if flag == 1 {",
        "            let inside: String = \"inside\"",
        "            return 7",
        "        }",
        "    }",
        "    let after: String = \"after\"",
        "    return 0",
        "}",
        "",
        "entry main() -> ExitCode",
        "effects: none",
        "{",
        "    let value: Int64 = early(flag: 1)",
        "    return ExitCode.Success",
        "}",
    });
    const azri::ir::Module module = checked_module(text);
    const std::vector<std::string> expected{"inside", "outer"};
    CHECK(destroyed(module, "early", {"outer", "inside", "after"}) == expected);
}

TEST_CASE("a match arm binding keeps its scope; an arm binding nothing has none") {
    const std::string text = program({
        "module Test",
        "",
        "fn pick(flag: Int64) -> Option<Int64>",
        "effects: none",
        "{",
        "    if flag == 1 {",
        "        return Some(5)",
        "    }",
        "    return None",
        "}",
        "",
        "fn arms(flag: Int64) -> Unit",
        "effects: io.stdout",
        "{",
        "    let before: Int64 = 0",
        "    match pick(flag: flag) {",
        "        Some(payload) => {",
        "            let local: Int64 = payload + 1",
        "        }",
        "        None => print(text: \"none\")",
        "    }",
        "}",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout",
        "{",
        "    arms(flag: 1)",
        "    arms(flag: 0)",
        "    return ExitCode.Success",
        "}",
    });
    const azri::ir::Module module = checked_module(text);
    CHECK(count_op(module, "arms", Op::scope_begin) == 1);
    CHECK(count_op(module, "arms", Op::scope_end) == 1);
    const std::vector<std::string> expected{"local", "payload", "before", "before"};
    CHECK(destroyed(module, "arms", {"before", "payload", "local"}) == expected);
}
