// The inferred variant (Docs/specs/2026-12-11-azri-inferred-c2.md §3, card C2-1): under
// `AZRI_INFER=on` (CheckOptions::infer) a `let` may omit its type and a non-`pub` function
// or `entry` its `effects:` clause. Every rule is checked under both values; the fence test
// of Docs/reference/azri-compact-inferred.md is in reference_compact_test.cpp.

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include <doctest.h>

#include "azri/ast.hpp"
#include "azri/cli.hpp"
#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/format.hpp"
#include "azri/lexer.hpp"
#include "azri/parser.hpp"
#include "azri/source.hpp"
#include "azri/token.hpp"
#include "azri/typecheck.hpp"
#include "azri/vm.hpp"
#include "azri/workspace.hpp"
#include "scratch_dir.hpp"

namespace {

namespace ast = azri::ast;

using Codes = std::vector<std::string>;

azri::CheckOptions options_for(bool infer) {
    azri::CheckOptions options;
    options.infer = infer;
    return options;
}

// The canonical layout of `text` (reference §1.8), so a program written here is never
// rejected for its layout; unchanged when it does not parse.
std::string canonical(const std::string& text) {
    const azri::SourceFile source("main.azr", text);
    azri::DiagnosticSink sink;
    const std::vector<azri::Token> tokens = azri::lex(source, sink);
    const ast::File tree = azri::parse(source, tokens, sink);
    return sink.has_errors() ? text : azri::format_file(source, tree);
}

struct Outcome {
    std::string text;  // the canonical text that was checked
    std::vector<azri::Diagnostic> diagnostics;
};

Outcome check(const std::string& text, bool infer) {
    Outcome outcome;
    outcome.text = canonical(text);
    const azri::SourceFile source("main.azr", outcome.text);
    outcome.diagnostics = azri::check_source(source, options_for(infer)).diagnostics;
    return outcome;
}

// The error codes of an outcome, sorted, each once.
Codes error_codes(const Outcome& outcome) {
    std::set<std::string> codes;
    for (const azri::Diagnostic& diagnostic : outcome.diagnostics) {
        if (diagnostic.severity == azri::Severity::error) {
            codes.insert(diagnostic.code);
        }
    }
    return Codes(codes.begin(), codes.end());
}

std::string describe(const Outcome& outcome) {
    std::string out;
    for (const azri::Diagnostic& diagnostic : outcome.diagnostics) {
        out += diagnostic.code + ": " + diagnostic.message + "; ";
    }
    return out.empty() ? "no diagnostics" : out;
}

// Every AZ-E0104 of `outcome`: whether each carries a fix, and how many there are.
struct LetReports {
    std::size_t count = 0;
    std::size_t with_fix = 0;
};

LetReports let_reports(const Outcome& outcome) {
    LetReports reports;
    for (const azri::Diagnostic& diagnostic : outcome.diagnostics) {
        if (diagnostic.code == "AZ-E0104") {
            ++reports.count;
            if (diagnostic.fix.has_value()) {
                ++reports.with_fix;
            }
        }
    }
    return reports;
}

// `module Main`, `items`, then an `entry main` that runs `statements`; `effects` is its
// clause, omitted when null.
std::string main_with(const std::string& items, const std::string& statements,
                      const char* effects) {
    std::string text = "module Main\n\n" + items + "entry main() -> ExitCode\n";
    if (effects != nullptr) {
        text += std::string("effects: ") + effects + "\n";
    }
    text += "{\n" + statements + "\n    return ExitCode.Success\n}\n";
    return text;
}

const std::string add_item =
    "fn add(a: Int64, b: Int64) -> Int64\neffects: none\n{\n    return a + b\n}\n\n";

}  // namespace

// ---------------------------------------------------------------------------
// §3, `let` without a type.

namespace {

struct LetCase {
    const char* name;
    const char* statements;
    Codes on;      // the error codes under `on`
    bool off_fix;  // under `off`, AZ-E0104 carries a fix (the type is known without context)
};

const std::vector<LetCase>& let_cases() {
    static const std::vector<LetCase> table{
        {"bare INT literal is Int64", "    let count = 0", {}, false},
        {"negated INT literal is Int64", "    let low = -5", {}, false},
        {"mutable INT local, updated", "    let mut count = 0\n    count = count + 1", {}, false},
        {"the INT local has type Int64", "    let n = 0\n    let m: Int64 = n", {}, false},
        {"the INT local is not Int32", "    let n = 0\n    let m: Int32 = n", {"AZ-E0301"}, false},
        {"INT literal out of range for Int64", "    let big = 9223372036854775808",
         {"AZ-E0305"}, false},
        {"most negative Int64", "    let low = -9223372036854775808", {}, false},
        {"String literal", "    let name = \"azri\"", {}, true},
        {"Bool literal", "    let flag = true", {}, true},
        {"Float64 literal", "    let ratio = 1.5", {}, true},
        {"user function call", "    let total = add(a: 1, b: 2)", {}, true},
        {"typed operand of an INT literal", "    let base: Int64 = 4\n    let next = base + 1", {},
         true},
        {"method result", "    let text: String = \"abc\"\n    let size = text.length()", {},
         true},
        {"bare None stays AZ-E0104", "    let missing = None", {"AZ-E0104"}, false},
        {"Some(x) stays AZ-E0104", "    let found = Some(3)", {"AZ-E0104"}, false},
        {"Ok(x) stays AZ-E0104", "    let fine = Ok(3)", {"AZ-E0104"}, false},
        {"Error(x) stays AZ-E0104", "    let bad = Error(3)", {"AZ-E0104"}, false},
        {"INT literals in a larger expression", "    let sum = 1 + 2", {"AZ-E0104"}, false},
        {"parenthesized INT literal is not bare", "    let wrapped = (7)", {"AZ-E0104"}, false},
        {"negated parenthesized INT literal is not bare", "    let flipped = -(7)",
         {"AZ-E0104"}, false},
    };
    return table;
}

}  // namespace

TEST_CASE("infer: an unannotated let under off is AZ-E0104, with a fix when the type is known") {
    for (const LetCase& let_case : let_cases()) {
        INFO(let_case.name);
        const Outcome off = check(main_with(add_item, let_case.statements, "none"), false);
        const LetReports reports = let_reports(off);
        CHECK_MESSAGE(reports.count > 0, describe(off));
        CHECK_MESSAGE(reports.with_fix == (let_case.off_fix ? reports.count : 0), describe(off));
    }
}

TEST_CASE("infer: an unannotated let under on takes its initializer's type when determinable") {
    for (const LetCase& let_case : let_cases()) {
        INFO(let_case.name);
        const Outcome on = check(main_with(add_item, let_case.statements, "none"), true);
        CHECK_MESSAGE(error_codes(on) == let_case.on, describe(on));
        // The AZ-E0104 that stays carries no fix, and AZ-E0306 is never added next to it.
        CHECK(let_reports(on).with_fix == 0);
        CHECK_MESSAGE(std::none_of(on.diagnostics.begin(), on.diagnostics.end(),
                                   [](const azri::Diagnostic& diagnostic) {
                                       return diagnostic.code == "AZ-E0306";
                                   }),
                      describe(on));
    }
}

TEST_CASE("infer: a written let type is checked the same under both values") {
    struct Written {
        const char* statements;
        Codes codes;
    };
    const std::vector<Written> cases{
        {"    let fine: Int64 = 1", {}},
        {"    let wrong: Bool = 1", {"AZ-E0301"}},
        {"    let tiny: Int32 = 3000000000", {"AZ-E0305"}},
        {"    let nothing: Option<Int64> = None", {}},
    };
    for (const Written& written : cases) {
        INFO(written.statements);
        for (const bool infer : {false, true}) {
            const Outcome outcome = check(main_with(add_item, written.statements, "none"), infer);
            CHECK_MESSAGE(error_codes(outcome) == written.codes, describe(outcome));
        }
    }
}

// ---------------------------------------------------------------------------
// §3, function and `entry` without `effects:`.

namespace {

const std::string greet_item = "fn greet() -> Unit\n{\n    print(text: \"hi\")\n}\n\n";

const std::string chain_items =
    "fn inner() -> Unit\n{\n    print(text: \"hi\")\n}\n\n"
    "fn outer() -> Unit\n{\n    inner()\n}\n\n";

// A recursive pair: `ping` reaches `print` only through `pong` and `pong` only through
// `ping`'s call, so the set of each is the fixpoint over the cycle.
const std::string ping_pong_items =
    "fn ping(n: Int64) -> Unit\n{\n    if n > 0 {\n        pong(n: n)\n    }\n}\n\n"
    "fn pong(n: Int64) -> Unit\n{\n    print(text: \"pong\")\n    ping(n: n - 1)\n}\n\n";

// A recursive pair with no effect at all: the least fixpoint is `none`.
const std::string even_odd_items =
    "fn even(n: Int64) -> Bool\n{\n    if n == 0 {\n        return true\n    }\n"
    "    return odd(n: n - 1)\n}\n\n"
    "fn odd(n: Int64) -> Bool\n{\n    if n == 0 {\n        return false\n    }\n"
    "    return even(n: n - 1)\n}\n\n";

const std::string contract_items =
    "fn pos(x: Int64) -> Bool\n{\n    print(text: \"x\")\n    return x > 0\n}\n\n"
    "fn guarded(x: Int64) -> Int64\nrequires: pos(x: x)\neffects: none\n{\n    return x\n}\n\n";

const std::string test_items =
    "fn spawn() -> Int64\n{\n    let words: List<String> = args()\n    return words.length()\n}\n\n"
    "test spawn {\n    case \"counts\":\n        expect spawn() == 0\n}\n\n";

// Every case omits at least one clause; under `off` that is AZ-E0102 on top of the codes
// the same program gives under `on` (which are what the table lists).
struct EffectCase {
    const char* name;
    std::string items;
    const char* statements;
    const char* effects;  // main's clause; null: omitted
    Codes on;
};

const std::vector<EffectCase>& effect_cases() {
    static const std::vector<EffectCase> table{
        {"a non-pub fn omits its clause", greet_item, "    greet()", "io.stdout", {}},
        {"an entry omits its clause", "", "    print(text: \"hi\")", nullptr, {}},
        {"a pure fn omits its clause",
         "fn twice(n: Int64) -> Int64\n{\n    return n + n\n}\n\n",
         "    let t: Int64 = twice(n: 2)", "none", {}},
        {"the inferred set reaches the caller", greet_item, "    greet()", "none", {"AZ-E0501"}},
        {"a written clause with an unused effect", greet_item, "    greet()",
         "io.stdout, io.stderr", {"AZ-E0502"}},
        {"a written clause with a duplicate effect", greet_item, "    greet()",
         "io.stdout, io.stdout", {"AZ-E0503"}},
        {"an inferred callee in requires", contract_items, "    let r: Int64 = guarded(x: 1)",
         "none", {"AZ-E0504"}},
        {"an inferred process effect in a test body", test_items, "    let n: Int64 = spawn()",
         "process", {"AZ-E0501"}},
        {"the set is transitive", chain_items, "    outer()", "io.stdout", {}},
        {"the set is transitive, caller declares less", chain_items, "    outer()", "none",
         {"AZ-E0501"}},
        {"a recursive pair shares its union", ping_pong_items, "    ping(n: 2)", "io.stdout", {}},
        {"a recursive pair, caller declares less", ping_pong_items, "    ping(n: 2)", "none",
         {"AZ-E0501"}},
        {"a recursive pair without effects stays none", even_odd_items,
         "    let b: Bool = even(n: 4)", "none", {}},
        {"a pub fn must keep its clause",
         "pub fn shout() -> Unit\n{\n    print(text: \"hi\")\n}\n\n", "    shout()", "io.stdout",
         {"AZ-E0102"}},
        {"a pub fn with a clause, an entry without",
         "pub fn shout() -> Unit\neffects: io.stdout\n{\n    print(text: \"hi\")\n}\n\n",
         "    shout()", nullptr, {}},
    };
    return table;
}

}  // namespace

TEST_CASE("infer: a missing effects clause is AZ-E0102 under off, and under on only on a pub fn") {
    for (const EffectCase& effect_case : effect_cases()) {
        INFO(effect_case.name);
        const std::string text = main_with(effect_case.items, effect_case.statements, effect_case.effects);
        const Outcome on = check(text, true);
        CHECK_MESSAGE(error_codes(on) == effect_case.on, describe(on));
        Codes expected_off = effect_case.on;
        if (std::find(expected_off.begin(), expected_off.end(), "AZ-E0102") == expected_off.end()) {
            expected_off.push_back("AZ-E0102");
        }
        std::sort(expected_off.begin(), expected_off.end());
        const Outcome off = check(text, false);
        CHECK_MESSAGE(error_codes(off) == expected_off, describe(off));
    }
}

TEST_CASE("infer: the recursive pair needs its fixpoint, not one pass over the functions") {
    // `ping` comes first in the file and reaches `print` only through `pong`: a single pass
    // in source order would give it `none` and let a caller declare `none`.
    const std::string items = ping_pong_items;
    const Outcome refused = check(main_with(items, "    ping(n: 2)", "none"), true);
    CHECK_MESSAGE(error_codes(refused) == Codes{"AZ-E0501"}, describe(refused));
    const Outcome accepted = check(main_with(items, "    ping(n: 2)", "io.stdout"), true);
    CHECK_MESSAGE(error_codes(accepted).empty(), describe(accepted));
}

TEST_CASE("infer: a written clause that agrees with the inferred set changes nothing") {
    const std::string written =
        "fn greet() -> Unit\neffects: io.stdout\n{\n    print(text: \"hi\")\n}\n\n";
    for (const bool infer : {false, true}) {
        const Outcome outcome = check(main_with(written, "    greet()", "io.stdout"), infer);
        CHECK_MESSAGE(error_codes(outcome).empty(), describe(outcome));
    }
}

// ---------------------------------------------------------------------------
// `run` prints the same with the short forms.

namespace {

struct Run {
    int code;
    std::string out;
    std::string err;
};

Run run_text(const std::string& path, const std::string& text, bool infer) {
    const azri::SourceFile source(path, text);
    std::ostringstream out;
    std::ostringstream err;
    const int code = azri::run_command(azri::Command::run, source,
                                       std::span<const std::string_view>{}, false, out, err,
                                       azri::RunHooks{}, options_for(infer));
    return Run{code, out.str(), err.str()};
}

std::string ping_pong_program(bool clauses) {
    const std::string clause = clauses ? "effects: io.stdout\n" : "";
    std::string items = ping_pong_items;
    if (clauses) {
        for (const std::string_view head : {"fn ping(n: Int64) -> Unit\n", "fn pong(n: Int64) -> Unit\n"}) {
            items.insert(items.find(head) + head.size(), clause);
        }
    }
    return canonical(main_with(items, "    ping(n: 2)", clauses ? "io.stdout" : nullptr));
}

}  // namespace

TEST_CASE("infer: a recursive pair without clauses runs like the one with them") {
    const Run written = run_text("main.azr", ping_pong_program(true), false);
    CHECK(written.code == 0);
    CHECK(written.out == "pong\npong\n");
    const Run omitted = run_text("main.azr", ping_pong_program(false), true);
    INFO(omitted.err);
    CHECK(omitted.code == written.code);
    CHECK(omitted.out == written.out);
    CHECK(omitted.err == written.err);
    // Under off the omitted form is refused before anything runs.
    const Run refused = run_text("main.azr", ping_pong_program(false), false);
    CHECK(refused.code == 3);
    CHECK(refused.out.empty());
    CHECK(refused.err.find("AZ-E0102") != std::string::npos);
}

TEST_CASE("infer: a short-form program runs under on and is refused under off") {
    const std::string text = canonical(
        "module Main\n\nentry main() -> ExitCode\n{\n    let mut total = 40\n"
        "    total = total + 2\n    print(text: total.to_string())\n    return ExitCode.Success\n}\n");
    const Run on = run_text("main.azr", text, true);
    INFO(on.err);
    CHECK(on.code == 0);
    CHECK(on.out == "42\n");
    const Run off = run_text("main.azr", text, false);
    CHECK(off.code == 3);
    CHECK(off.out.empty());
    CHECK(off.err.find("AZ-E0104") != std::string::npos);
    CHECK(off.err.find("AZ-E0102") != std::string::npos);
}

// ---------------------------------------------------------------------------
// The variable: one reading point, a usage error for an unknown value.

namespace {

struct Cli {
    int code;
    std::string out;
    std::string err;
};

Cli run_cli_with(const std::vector<std::string_view>& args, const char* infer_value) {
    std::ostringstream out;
    std::ostringstream err;
    const int code = azri::run_cli(std::span<const std::string_view>(args), out, err, infer_value);
    return Cli{code, out.str(), err.str()};
}

void write_file(const std::filesystem::path& path, const std::string& text) {
    std::ofstream file(path, std::ios::binary);
    REQUIRE(file.is_open());
    file << text;
}

const char* short_form_program =
    "module Main\n\nentry main() -> ExitCode\n{\n    let total = 7\n"
    "    print(text: total.to_string())\n    return ExitCode.Success\n}\n";

}  // namespace

TEST_CASE("infer: AZRI_INFER takes off or on, and any other value is a usage error") {
    std::string reason;
    const std::optional<azri::CheckOptions> unset = azri::infer_options(nullptr, reason);
    REQUIRE(unset.has_value());
    CHECK_FALSE(unset->infer);
    const std::optional<azri::CheckOptions> off = azri::infer_options("off", reason);
    REQUIRE(off.has_value());
    CHECK_FALSE(off->infer);
    const std::optional<azri::CheckOptions> on = azri::infer_options("on", reason);
    REQUIRE(on.has_value());
    CHECK(on->infer);
    for (const char* bad : {"ON", "On", "true", "1", "yes", "", " on", "on "}) {
        INFO(bad);
        std::string why;
        CHECK_FALSE(azri::infer_options(bad, why).has_value());
        CHECK(why.find("AZRI_INFER") != std::string::npos);
        CHECK(why.find(std::string("'") + bad + "'") != std::string::npos);
    }
}

TEST_CASE("infer: the CLI refuses an unknown AZRI_INFER with the usage exit code") {
    const azri_test::ScratchDir scratch("infer_variant_test");
    const std::string path = (scratch.path() / "main.azr").generic_string();
    write_file(scratch.path() / "main.azr", canonical(short_form_program));
    for (const char* command : {"check", "run", "test", "fmt"}) {
        INFO(command);
        const Cli bad = run_cli_with({command, path}, "maybe");
        CHECK(bad.code == 2);
        CHECK(bad.out.empty());
        CHECK(bad.err.find("AZRI_INFER") != std::string::npos);
        CHECK(bad.err.find("usage:") != std::string::npos);
    }
}

TEST_CASE("infer: check, run and test honour AZRI_INFER; unset and off are the same") {
    const azri_test::ScratchDir scratch("infer_variant_test");
    const std::string path = (scratch.path() / "main.azr").generic_string();
    write_file(scratch.path() / "main.azr", canonical(short_form_program));
    const Cli unset = run_cli_with({"check", path}, nullptr);
    const Cli off = run_cli_with({"check", path}, "off");
    CHECK(unset.code == 3);
    CHECK(unset.err.find("AZ-E0104") != std::string::npos);
    CHECK(unset.code == off.code);
    CHECK(unset.out == off.out);
    CHECK(unset.err == off.err);
    const Cli checked = run_cli_with({"check", path}, "on");
    INFO(checked.err);
    CHECK(checked.code == 0);
    CHECK(checked.err.empty());
    const Cli ran = run_cli_with({"run", path}, "on");
    INFO(ran.err);
    CHECK(ran.code == 0);
    CHECK(ran.out == "7\n");
    const Cli refused = run_cli_with({"run", path}, "off");
    CHECK(refused.code == 3);
    CHECK(refused.out.empty());
    // `test` checks first under the same rule; the file has no case, so zero executed is 1.
    const Cli tested = run_cli_with({"test", path}, "on");
    CHECK(tested.code == 1);
    CHECK(tested.err.empty());
    const Cli tested_off = run_cli_with({"test", path}, "off");
    CHECK(tested_off.code == 3);
}

TEST_CASE("infer: the MCP workspace checks and runs under the rule it is given") {
    const azri_test::ScratchDir scratch("infer_variant_test");
    write_file(scratch.path() / "main.azr", canonical(short_form_program));
    for (const bool infer : {false, true}) {
        INFO(infer);
        azri::Workspace workspace(scratch.path());
        workspace.set_check_options(options_for(infer));
        CHECK(workspace.check_options().infer == infer);
        const azri::Reply checked = workspace.check(std::string_view("main.azr"));
        CHECK_MESSAGE((checked.text.find("AZ-E0104") != std::string::npos) == !infer, checked.text);
        const azri::Reply ran = workspace.run("main.azr", std::span<const std::string_view>{});
        if (infer) {
            CHECK_MESSAGE(ran.text.rfind("exit 0", 0) == 0, ran.text);
            CHECK(ran.text.find('7') != std::string::npos);
        } else {
            CHECK_MESSAGE(ran.text.find("AZ-E0104") != std::string::npos, ran.text);
        }
    }
}

// ---------------------------------------------------------------------------
// The project programs of the bench, stripped mechanically.

namespace {

std::string read_text(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string out;
    for (const char c : text) {
        if (c != '\r') {
            out.push_back(c);
        }
    }
    return out;
}

// bench/ai/projects/*/main.azr, in path order (read only).
std::vector<std::filesystem::path> bench_programs() {
    std::vector<std::filesystem::path> found;
    const std::filesystem::path root =
        std::filesystem::path(AZRI_SOURCE_DIR) / "bench" / "ai" / "projects";
    std::error_code error;
    std::filesystem::directory_iterator it(root, error);
    for (; !error && it != std::filesystem::directory_iterator(); it.increment(error)) {
        const std::filesystem::path candidate = it->path() / "main.azr";
        std::error_code status_error;
        if (std::filesystem::is_regular_file(candidate, status_error)) {
            found.push_back(candidate);
        }
    }
    std::sort(found.begin(), found.end());
    return found;
}

// A `let` with a written type: the bytes [name_end, type_end) are `: T`.
struct LetSite {
    std::size_t name_end;
    std::size_t type_end;
    std::string type;
};

// What a program has that `on` makes optional.
struct Sites {
    std::vector<LetSite> lets;                                   // source order
    std::vector<std::pair<std::size_t, std::size_t>> clauses;    // the lines of non-pub clauses
};

void collect_stmts(const std::string& text, const std::vector<ast::StmtPtr>& stmts, Sites& out);

void collect_stmt(const std::string& text, const ast::Stmt& stmt, Sites& out) {
    if (const auto* let = std::get_if<ast::LetStmt>(&stmt.node)) {
        if (let->type) {
            const std::size_t begin = let->type->span.start;
            const std::size_t end = let->type->span.end;
            out.lets.push_back(LetSite{let->name_span.end, end, text.substr(begin, end - begin)});
        }
    } else if (const auto* branch = std::get_if<ast::IfStmt>(&stmt.node)) {
        collect_stmts(text, branch->then_block.stmts, out);
        if (branch->else_if) {
            collect_stmt(text, *branch->else_if, out);
        }
        if (branch->else_block) {
            collect_stmts(text, branch->else_block->stmts, out);
        }
    } else if (const auto* loop = std::get_if<ast::WhileStmt>(&stmt.node)) {
        collect_stmts(text, loop->body.stmts, out);
    } else if (const auto* each = std::get_if<ast::ForStmt>(&stmt.node)) {
        collect_stmts(text, each->body.stmts, out);
    } else if (const auto* match = std::get_if<ast::MatchStmt>(&stmt.node)) {
        for (const ast::MatchArm& arm : match->arms) {
            if (const auto* block = std::get_if<ast::Block>(&arm.body)) {
                collect_stmts(text, block->stmts, out);
            } else if (const auto* single = std::get_if<ast::StmtPtr>(&arm.body); single != nullptr && *single) {
                collect_stmt(text, **single, out);
            }
        }
    }
}

void collect_stmts(const std::string& text, const std::vector<ast::StmtPtr>& stmts, Sites& out) {
    for (const ast::StmtPtr& stmt : stmts) {
        if (stmt) {
            collect_stmt(text, *stmt, out);
        }
    }
}

// The whole line holding `at`, its LF included.
std::pair<std::size_t, std::size_t> line_of(const std::string& text, std::size_t at) {
    const std::size_t found = text.rfind('\n', at);
    const std::size_t begin = found == std::string::npos ? 0 : found + 1;
    const std::size_t end = text.find('\n', at);
    return {begin, end == std::string::npos ? text.size() : end + 1};
}

void collect_clause(const std::string& text, const ast::Item& item, const ast::Clauses& clauses,
                    Sites& out) {
    if (clauses.effects && !item.is_pub) {
        out.clauses.push_back(line_of(text, clauses.effects->span.start));
    }
}

Sites find_sites(const std::string& path, const std::string& text) {
    const azri::SourceFile source(path, text);
    azri::DiagnosticSink sink;
    const std::vector<azri::Token> tokens = azri::lex(source, sink);
    const ast::File tree = azri::parse(source, tokens, sink);
    REQUIRE_FALSE(sink.has_errors());
    Sites sites;
    for (const ast::Item& item : tree.items) {
        if (const auto* fn = std::get_if<ast::FnDecl>(&item.node)) {
            collect_clause(text, item, fn->clauses, sites);
            collect_stmts(text, fn->body.stmts, sites);
        } else if (const auto* entry = std::get_if<ast::EntryDecl>(&item.node)) {
            collect_clause(text, item, entry->clauses, sites);
            collect_stmts(text, entry->body.stmts, sites);
        } else if (const auto* test = std::get_if<ast::TestDecl>(&item.node)) {
            for (const ast::TestCase& test_case : test->cases) {
                collect_stmts(text, test_case.body, sites);
            }
        }
    }
    return sites;
}

void erase_ranges(std::string& text, std::vector<std::pair<std::size_t, std::size_t>> ranges) {
    std::sort(ranges.begin(), ranges.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& [begin, end] : ranges) {
        text.erase(begin, end - begin);
    }
}

// Whether the AZ-E0104 at `at` (the end of the let's name) has the one fix that writes
// back exactly `type`.
bool restores(const std::vector<azri::Diagnostic>& diagnostics, std::size_t at,
              const std::string& type) {
    return std::any_of(diagnostics.begin(), diagnostics.end(), [&](const azri::Diagnostic& d) {
        return d.code == "AZ-E0104" && static_cast<std::size_t>(d.span.end) == at && d.fix &&
               d.fix->edits.size() == 1 && d.fix->edits.front().replacement == ": " + type;
    });
}

struct Stripped {
    std::string text;
    std::size_t lets = 0;     // the let types deleted
    std::size_t clauses = 0;  // the effects clauses deleted
};

// Deletes every `let` type that today's AZ-E0104 fix restores, exactly, and every non-pub
// `effects:` clause. A let whose type the fix could not restore keeps it.
Stripped strip(const std::string& path, const std::string& original) {
    const Sites sites = find_sites(path, original);
    // Every let type deleted at once: the AZ-E0104 of each says whether it is restorable.
    std::string all = original;
    std::vector<std::pair<std::size_t, std::size_t>> ranges;
    for (const LetSite& site : sites.lets) {
        ranges.emplace_back(site.name_end, site.type_end);
    }
    erase_ranges(all, ranges);
    const std::vector<azri::Diagnostic> diagnostics =
        azri::check_source(azri::SourceFile(path, all), options_for(false)).diagnostics;
    std::vector<std::pair<std::size_t, std::size_t>> erase;
    Stripped out;
    std::size_t removed = 0;
    for (const LetSite& site : sites.lets) {
        if (restores(diagnostics, site.name_end - removed, site.type)) {
            erase.emplace_back(site.name_end, site.type_end);
            ++out.lets;
        }
        removed += site.type_end - site.name_end;
    }
    for (const auto& clause : sites.clauses) {
        erase.push_back(clause);
        ++out.clauses;
    }
    out.text = original;
    erase_ranges(out.text, erase);
    out.text = canonical(out.text);
    return out;
}

}  // namespace

TEST_CASE("infer: each bench project program, stripped, checks under on and runs the same") {
    const std::vector<std::filesystem::path> programs = bench_programs();
    REQUIRE_FALSE(programs.empty());
    std::size_t lets = 0;
    for (const std::filesystem::path& program : programs) {
        INFO(program.string());
        const std::string path = program.generic_string();
        const std::string original = read_text(program);
        REQUIRE_FALSE(original.empty());
        const Stripped stripped = strip(path, original);
        lets += stripped.lets;
        CHECK(stripped.clauses > 0);  // every program has an `entry main`, which is never pub
        CHECK(stripped.text.size() < original.size());
        // Under on the stripped program has no error, not even a layout one.
        const azri::SourceFile source(path, stripped.text);
        const azri::CheckResult on = azri::check_source(source, options_for(true));
        std::string problems;
        for (const azri::Diagnostic& diagnostic : on.diagnostics) {
            if (diagnostic.severity == azri::Severity::error) {
                problems += diagnostic.code + ": " + diagnostic.message + "; ";
            }
        }
        CHECK_MESSAGE(problems.empty(), problems);
        // Under off it is still refused: the clauses are missing.
        const azri::CheckResult off = azri::check_source(source, options_for(false));
        CHECK(off.has_errors());
        // `run` prints the same, with the same exit code, as the original under off.
        const Run before = run_text(path, original, false);
        const Run after = run_text(path, stripped.text, true);
        INFO(after.err);
        CHECK(after.code == before.code);
        CHECK(after.out == before.out);
        CHECK(after.err == before.err);
    }
    CHECK(lets > 0);  // at least one program had a let type the fix could restore
}
