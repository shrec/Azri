#include <algorithm>
#include <cstddef>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <doctest.h>

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/lexer.hpp"
#include "azri/parser.hpp"
#include "azri/resolve.hpp"
#include "azri/source.hpp"
#include "azri/typecheck.hpp"

// The type checker's program-level behaviour: examples/calculator.azr, the
// TypedProgram contract, type expressions (AZ-E0317), fields and methods
// (AZ-E0201) and reference §5.7 (AZ-E0206, AZ-E0701, AZ-E0703 to AZ-E0705,
// AZ-W0001).

namespace {

namespace ast = azri::ast;

using Codes = std::vector<std::string>;

// One pass over `text`: lex, parse, resolve, then check. `earlier` holds the
// lexer, parser and resolver diagnostics; `diagnostics` the checker's, without
// warnings unless `keep_warnings`. The programs point into `file`.
struct Run {
    ast::File file;
    azri::ResolvedProgram program;
    azri::TypedProgram typed;
    std::vector<azri::Diagnostic> earlier;
    std::vector<azri::Diagnostic> diagnostics;
};

Run run(const std::string& text, bool keep_warnings = false,
        const std::string& path = "test.azr") {
    const azri::SourceFile source(path, text);
    azri::DiagnosticSink early;
    const std::vector<azri::Token> tokens = azri::lex(source, early);
    Run result;
    result.file = azri::parse(source, tokens, early);
    result.program = azri::resolve(source, result.file, early);
    result.earlier = early.all();
    azri::DiagnosticSink sink;
    result.typed = azri::check_types(source, result.file, result.program, sink);
    for (const azri::Diagnostic& diagnostic : sink.all()) {
        if (keep_warnings || diagnostic.severity != azri::Severity::warning) {
            result.diagnostics.push_back(diagnostic);
        }
    }
    return result;
}

Codes codes_of(const std::vector<azri::Diagnostic>& diagnostics) {
    Codes out;
    for (const azri::Diagnostic& diagnostic : diagnostics) {
        out.push_back(diagnostic.code);
    }
    std::sort(out.begin(), out.end());
    return out;
}

// `module Test`, `items`, then `fn f(params) -> Unit` with `body`.
std::string in_function(const std::string& items, std::initializer_list<std::string_view> body,
                        std::string_view params = "") {
    std::string out = "module Test\n\n" + items;
    out += "fn f(";
    out += params;
    out += ") -> Unit\neffects: none\n{\n";
    for (const std::string_view line : body) {
        out += "    ";
        out += line;
        out += '\n';
    }
    out += "}\n";
    return out;
}

// Requires exactly one checker diagnostic, `code`, and returns it.
azri::Diagnostic only(const std::string& text, std::string_view code, bool keep_warnings = false) {
    const Run result = run(text, keep_warnings);
    CAPTURE(text);
    REQUIRE(result.earlier.empty());
    REQUIRE(codes_of(result.diagnostics) == Codes{std::string(code)});
    return result.diagnostics.front();
}

// Applies the fix and requires the whole pipeline to report nothing after it.
void fixed_clean(const std::string& text, const azri::Diagnostic& diagnostic,
                 bool keep_warnings = false) {
    REQUIRE(diagnostic.fix.has_value());
    const std::string fixed = azri::apply_fix(text, *diagnostic.fix);
    CAPTURE(fixed);
    CHECK(fixed != text);
    const Run result = run(fixed, keep_warnings);
    CHECK(result.earlier.empty());
    CHECK(codes_of(result.diagnostics).empty());
}

std::string read_example(const char* name) {
    std::ifstream in(std::string(AZRI_SOURCE_DIR "/examples/") + name, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

// Walks every expression and records which ones lack a type or, for a call,
// a signature. Converter references (the `map_error` argument) are not values.
struct Coverage {
    const azri::TypedProgram* typed = nullptr;
    std::size_t expressions = 0;
    std::size_t untyped = 0;
    std::size_t calls = 0;
    std::size_t unsigned_calls = 0;
};

void cover(const ast::ExprPtr& expr, Coverage& coverage);

void cover_args(const std::vector<ast::Arg>& args, Coverage& coverage) {
    for (const ast::Arg& arg : args) {
        cover(arg.value, coverage);
    }
}

void cover(const ast::ExprPtr& expr, Coverage& coverage) {
    if (!expr || coverage.typed->converters.count(expr.get()) != 0) {
        return;
    }
    ++coverage.expressions;
    if (coverage.typed->type_of(*expr) == nullptr) {
        ++coverage.untyped;
    }
    const ast::Expr& e = *expr;
    if (std::holds_alternative<ast::CallExpr>(e.node) ||
        std::holds_alternative<ast::MethodCallExpr>(e.node) ||
        std::holds_alternative<ast::StaticCallExpr>(e.node)) {
        ++coverage.calls;
        if (coverage.typed->call(e) == nullptr) {
            ++coverage.unsigned_calls;
        }
    }
    if (const auto* call = std::get_if<ast::CallExpr>(&e.node)) {
        cover_args(call->args, coverage);
    } else if (const auto* variant = std::get_if<ast::VariantExpr>(&e.node)) {
        cover(variant->payload, coverage);
    } else if (const auto* static_call = std::get_if<ast::StaticCallExpr>(&e.node)) {
        cover_args(static_call->args, coverage);
    } else if (const auto* literal = std::get_if<ast::StructLiteralExpr>(&e.node)) {
        for (const ast::FieldInit& field : literal->fields) {
            cover(field.value, coverage);
        }
    } else if (const auto* paren = std::get_if<ast::ParenExpr>(&e.node)) {
        cover(paren->inner, coverage);
    } else if (const auto* field = std::get_if<ast::FieldExpr>(&e.node)) {
        cover(field->base, coverage);
    } else if (const auto* method = std::get_if<ast::MethodCallExpr>(&e.node)) {
        cover(method->receiver, coverage);
        cover_args(method->args, coverage);
    } else if (const auto* index = std::get_if<ast::IndexExpr>(&e.node)) {
        cover(index->base, coverage);
        cover(index->index, coverage);
    } else if (const auto* unary = std::get_if<ast::UnaryExpr>(&e.node)) {
        cover(unary->operand, coverage);
    } else if (const auto* binary = std::get_if<ast::BinaryExpr>(&e.node)) {
        cover(binary->lhs, coverage);
        cover(binary->rhs, coverage);
    } else if (const auto* place = std::get_if<ast::PlaceOpExpr>(&e.node)) {
        cover(place->operand, coverage);
    } else if (const auto* attempt = std::get_if<ast::TryExpr>(&e.node)) {
        cover(attempt->operand, coverage);
    }
}

void cover_stmts(const std::vector<ast::StmtPtr>& stmts, Coverage& coverage);

void cover_stmt(const ast::Stmt& stmt, Coverage& coverage) {
    if (const auto* let = std::get_if<ast::LetStmt>(&stmt.node)) {
        cover(let->value, coverage);
    } else if (const auto* assign = std::get_if<ast::AssignStmt>(&stmt.node)) {
        cover(assign->target, coverage);
        cover(assign->value, coverage);
    } else if (const auto* branch = std::get_if<ast::IfStmt>(&stmt.node)) {
        cover(branch->condition, coverage);
        cover_stmts(branch->then_block.stmts, coverage);
        if (branch->else_if) {
            cover_stmt(*branch->else_if, coverage);
        }
        if (branch->else_block) {
            cover_stmts(branch->else_block->stmts, coverage);
        }
    } else if (const auto* loop = std::get_if<ast::WhileStmt>(&stmt.node)) {
        cover(loop->condition, coverage);
        cover_stmts(loop->body.stmts, coverage);
    } else if (const auto* each = std::get_if<ast::ForStmt>(&stmt.node)) {
        cover(each->collection, coverage);
        cover_stmts(each->body.stmts, coverage);
    } else if (const auto* match = std::get_if<ast::MatchStmt>(&stmt.node)) {
        cover(match->scrutinee, coverage);
        for (const ast::MatchArm& arm : match->arms) {
            if (const auto* block = std::get_if<ast::Block>(&arm.body)) {
                cover_stmts(block->stmts, coverage);
            } else if (const auto* single = std::get_if<ast::StmtPtr>(&arm.body)) {
                if (*single) {
                    cover_stmt(**single, coverage);
                }
            }
        }
    } else if (const auto* back = std::get_if<ast::ReturnStmt>(&stmt.node)) {
        cover(back->value, coverage);
    } else if (const auto* expectation = std::get_if<ast::ExpectStmt>(&stmt.node)) {
        cover(expectation->condition, coverage);
    } else if (const auto* plain = std::get_if<ast::ExprStmt>(&stmt.node)) {
        cover(plain->expr, coverage);
    }
}

void cover_stmts(const std::vector<ast::StmtPtr>& stmts, Coverage& coverage) {
    for (const ast::StmtPtr& stmt : stmts) {
        if (stmt) {
            cover_stmt(*stmt, coverage);
        }
    }
}

void cover_clauses(const ast::Clauses& clauses, Coverage& coverage) {
    for (const ast::ContractClause& clause : clauses.requires_clauses) {
        cover(clause.condition, coverage);
    }
    for (const ast::ContractClause& clause : clauses.ensures_clauses) {
        cover(clause.condition, coverage);
    }
}

Coverage cover_file(const ast::File& file, const azri::TypedProgram& typed) {
    Coverage coverage;
    coverage.typed = &typed;
    for (const ast::Item& item : file.items) {
        if (const auto* fn = std::get_if<ast::FnDecl>(&item.node)) {
            cover_clauses(fn->clauses, coverage);
            cover_stmts(fn->body.stmts, coverage);
        } else if (const auto* entry = std::get_if<ast::EntryDecl>(&item.node)) {
            cover_clauses(entry->clauses, coverage);
            cover_stmts(entry->body.stmts, coverage);
        } else if (const auto* test = std::get_if<ast::TestDecl>(&item.node)) {
            for (const ast::TestCase& test_case : test->cases) {
                cover_stmts(test_case.body, coverage);
            }
        }
    }
    return coverage;
}

}  // namespace

TEST_CASE("examples/calculator.azr type-checks with zero diagnostics") {
    const std::string text = read_example("calculator.azr");
    REQUIRE_FALSE(text.empty());
    const Run result = run(text, true, "calculator.azr");
    CHECK(result.earlier.empty());
    CHECK(codes_of(result.diagnostics).empty());
    const azri::TypedProgram& typed = result.typed;
    CHECK(typed.entry != nullptr);
    CHECK(typed.functions.size() == 13);
    // Every expression has a type and every call a signature.
    const Coverage coverage = cover_file(result.file, typed);
    CHECK(coverage.expressions > 0);
    CHECK(coverage.untyped == 0);
    CHECK(coverage.calls > 0);
    CHECK(coverage.unsigned_calls == 0);
    CHECK(typed.converters.size() == 2);
    // `text.length()` on a `Ref<String>` dereferences one level (§4.4).
    bool found_length = false;
    for (const auto& [expr, signature] : typed.calls) {
        if (signature.op == azri::BuiltinOp::string_length && signature.receiver_derefs) {
            found_length = true;
        }
    }
    CHECK(found_length);
    // Locals carry their types: `let length: Int64` and the `for` variable.
    for (std::size_t i = 0; i < result.program.locals.size(); ++i) {
        const azri::Local& local = result.program.locals[i];
        const azri::Type* type = typed.local_type(static_cast<std::uint32_t>(i));
        REQUIRE(type != nullptr);
        CAPTURE(local.name);
        CHECK(type->tag != azri::TypeTag::error);
        if (local.name == "input") {
            CHECK(azri::type_text(*type) == "Ref<String>");
        }
    }
}

TEST_CASE("the plan signature without a SourceFile still types calculator.azr") {
    const std::string text = read_example("calculator.azr");
    const azri::SourceFile source("calculator.azr", text);
    azri::DiagnosticSink early;
    const std::vector<azri::Token> tokens = azri::lex(source, early);
    const ast::File file = azri::parse(source, tokens, early);
    const azri::ResolvedProgram program = azri::resolve(source, file, early);
    azri::DiagnosticSink sink;
    const azri::TypedProgram typed = azri::check_types(file, program, sink);
    CHECK(sink.all().empty());
    CHECK(typed.entry != nullptr);
    CHECK(typed.constants.empty());
}

TEST_CASE("§4.2-§4.3: identity, capabilities and the canonical type spelling") {
    const Run result = run(in_function("type UserId = semantic UInt64\n\nstruct Pair { a: Int64, b: String }\n\n",
                                       {"let a: Result<Unit, IoError> = Ok(())",
                                        "let b: Option<Pair> = None", "let c: UserId = UserId.from(x: 5)"}));
    REQUIRE(result.earlier.empty());
    REQUIRE(codes_of(result.diagnostics).empty());
    const azri::TypedProgram& typed = result.typed;
    std::vector<azri::Type> types;
    for (const azri::Local& local : result.program.locals) {
        if (local.name == "a" || local.name == "b" || local.name == "c") {
            types.push_back(*typed.local_type(static_cast<std::uint32_t>(&local - result.program.locals.data())));
        }
    }
    REQUIRE(types.size() == 3);
    CHECK(azri::type_text(types[0]) == "Result<Unit, IoError>");
    CHECK(typed.is_copy(types[0]));
    CHECK(typed.has_equality(types[0]));
    CHECK(azri::type_text(types[1]) == "Option<Pair>");
    CHECK_FALSE(typed.is_copy(types[1]));  // String is not copy
    CHECK(typed.has_equality(types[1]));
    CHECK(azri::type_text(types[2]) == "UserId");
    CHECK(typed.is_copy(types[2]));
    CHECK_FALSE(azri::TypedProgram::is_orderable(types[2]));
    REQUIRE(typed.semantic_base(types[2]) != nullptr);
    CHECK(azri::type_text(*typed.semantic_base(types[2])) == "UInt64");
    CHECK_FALSE(azri::identical(types[2], *typed.semantic_base(types[2])));
}

TEST_CASE("AZ-E0317 unknown type, wrong argument count, broken argument rule") {
    only(in_function("", {"let a: Foo = 1"}), "AZ-E0317");
    only(in_function("", {"let a: Vector = Vector<Int64>.empty()"}), "AZ-E0317");
    only(in_function("", {"let a: Option<Own<Int64>> = None"}), "AZ-E0317");
    only(in_function("", {"let a: Result<Int64> = Ok(1)"}), "AZ-E0317");
}

TEST_CASE("AZ-E0201 unresolved field or method after a receiver, with the near fix") {
    const std::string field = in_function("struct Size { width: Int64, height: Int64 }\n\n",
                                          {"let s: Size = Size { width: 1, height: 2 }",
                                           "let w: Int64 = s.widht"});
    fixed_clean(field, only(field, "AZ-E0201"));
    const std::string method = in_function("", {"let s: String = \"abc\"", "let n: Int64 = s.lenght()"});
    fixed_clean(method, only(method, "AZ-E0201"));
    // A known method on a type without it is AZ-E0303, never AZ-E0201 (§4.5).
    only(in_function("", {"let n: Int64 = 1", "let m: Int64 = n.length()"}), "AZ-E0303");
}

TEST_CASE("AZ-E0206 test target is not a declared function") {
    const std::string text = "module Test\n\ntest missing {\n    case \"a\":\n        expect true\n}\n";
    const azri::Diagnostic diagnostic = only(text, "AZ-E0206");
    CHECK_FALSE(diagnostic.fix.has_value());
}

TEST_CASE("AZ-E0701 more than one entry; report_missing_entry for run") {
    const std::string entry =
        "entry main() -> ExitCode\neffects: none\n{\n    return ExitCode.Success\n}\n";
    const std::string text = "module Test\n\n" + entry + "\n" + entry;
    const azri::Diagnostic diagnostic = only(text, "AZ-E0701");
    CHECK(diagnostic.notes.size() == 1);
    const Run none = run(in_function("", {}));
    REQUIRE(none.earlier.empty());
    CHECK(none.typed.entry == nullptr);
    azri::DiagnosticSink sink;
    azri::report_missing_entry(none.file, none.typed, sink);
    CHECK(codes_of(sink.all()) == Codes{"AZ-E0701"});
    const Run one = run("module Test\n\n" + entry);
    azri::DiagnosticSink quiet;
    azri::report_missing_entry(one.file, one.typed, quiet);
    CHECK(quiet.all().empty());
}

TEST_CASE("AZ-E0703 test block without a case, or case without expect") {
    const std::string fn = "fn f() -> Unit\neffects: none\n{\n}\n\n";
    only("module Test\n\n" + fn + "test f {\n}\n", "AZ-E0703");
    only("module Test\n\n" + fn + "test f {\n    case \"a\":\n        let a: Int64 = 1\n}\n",
         "AZ-E0703");
    const Run nested = run("module Test\n\n" + fn +
                           "test f {\n    case \"a\":\n        if true {\n            expect true\n        }\n}\n");
    CHECK(nested.earlier.empty());
    CHECK(codes_of(nested.diagnostics).empty());
}

TEST_CASE("AZ-E0704 file longer than 800 lines") {
    std::string text = in_function("", {});
    for (int i = 0; i < 800; ++i) {
        text += "// filler\n";
    }
    only(text, "AZ-E0704");
    std::string exact = "module Test\n";
    for (int i = 1; i < 800; ++i) {
        exact += "// filler\n";
    }
    const Run fits = run(exact);
    CHECK(codes_of(fits.diagnostics).empty());
}

TEST_CASE("AZ-E0705 function or case body with more than 80 statements") {
    std::vector<std::string> lines;
    for (int i = 0; i < 81; ++i) {
        lines.push_back("let v" + std::to_string(i) + ": Int64 = 0");
    }
    std::string text = "module Test\n\nfn f() -> Unit\neffects: none\n{\n";
    for (const std::string& line : lines) {
        text += "    " + line + "\n";
    }
    text += "}\n";
    only(text, "AZ-E0705");
    lines.pop_back();
    std::string limit = "module Test\n\nfn f() -> Unit\neffects: none\n{\n";
    for (const std::string& line : lines) {
        limit += "    " + line + "\n";
    }
    limit += "}\n";
    CHECK(codes_of(run(limit).diagnostics).empty());
}

TEST_CASE("AZ-W0001 function unreachable from entry and tests; the fix deletes it") {
    const std::string text =
        "module Test\n\nfn helper() -> Unit\neffects: none\n{\n}\n\n"
        "entry main() -> ExitCode\neffects: none\n{\n    return ExitCode.Success\n}\n";
    const azri::Diagnostic diagnostic = only(text, "AZ-W0001", true);
    CHECK(diagnostic.severity == azri::Severity::warning);
    fixed_clean(text, diagnostic, true);
    // Reached through a call from a test, the function is not reported.
    const std::string tested =
        "module Test\n\nfn helper() -> Bool\neffects: none\n{\n    return true\n}\n\n"
        "test helper {\n    case \"a\":\n        expect helper()\n}\n";
    CHECK(codes_of(run(tested, true).diagnostics).empty());
}

TEST_CASE("§4.6 text operations have exactly the stated signatures and result types") {
    const std::string params = "s: String, p: String, v: Vector<String>";
    CHECK(codes_of(run(in_function(
                           "",
                           {"let parts: Vector<String> = s.split(separator: p)",
                            "let joined: String = v.join(separator: p)",
                            "let has: Bool = s.contains(part: p)",
                            "let starts: Bool = s.starts_with(prefix: p)",
                            "let ends: Bool = s.ends_with(suffix: p)",
                            "let at: Option<Int64> = s.find(part: p)", "let cut: String = s.trim()"},
                           params))
                       .diagnostics)
              .empty());
    // Result types: a Bool is not an Int64, a Vector is not a String.
    only(in_function("", {"let n: Int64 = s.contains(part: p)"}, params), "AZ-E0301");
    only(in_function("", {"let n: String = s.split(separator: p)"}, params), "AZ-E0301");
    only(in_function("", {"let n: Option<Int32> = s.find(part: p)"}, params), "AZ-E0301");
    // Arguments are named Strings, one each, none for `trim`.
    only(in_function("",
                     {"let n: Int64 = 1", "let parts: Vector<String> = s.split(separator: n)"},
                     params),
         "AZ-E0301");
    CHECK(codes_of(run(in_function(
                           "", {"let parts: Vector<String> = s.split(separator: p)"}, params))
                       .diagnostics)
              .empty());
    only(in_function("", {"let cut: String = s.trim(part: p)"}, params), "AZ-E0308");
    only(in_function("", {"let has: Bool = s.contains()"}, params), "AZ-E0308");
    // `join` exists on Vector<String> only; the text operations only on String.
    only(in_function("", {"let joined: String = v.join(separator: p)"},
                     "p: String, v: Vector<Int64>"),
         "AZ-E0303");
    only(in_function("", {"let cut: Int64 = n.trim()"}, "n: Int64"), "AZ-E0303");
}
