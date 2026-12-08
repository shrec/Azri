#include "azri/driver.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "azri/format.hpp"
#include "azri/holes.hpp"
#include "azri/lexer.hpp"
#include "azri/ownership.hpp"
#include "azri/parser.hpp"
#include "azri/token.hpp"
#include "azri/typecheck.hpp"

namespace azri {

namespace {

// The last stage (reference §1.8, §8.1): the file bytes must equal the
// formatter output. The one fix replaces the whole file.
void check_layout(const SourceFile& source, const ast::File& file, DiagnosticSink& sink) {
    const std::string formatted = format_file(source, file);
    if (formatted == source.text()) {
        return;
    }
    const Span whole{0, static_cast<std::uint32_t>(source.text().size())};
    sink.report(Diagnostic{"AZ-E0007",
                           Severity::error,
                           "layout differs from the canonical formatter output",
                           whole,
                           {},
                           Fix{"replace the file with the formatter output",
                               {TextEdit{whole, formatted}}}});
}

enum class Mode { check, run, test };

CheckResult run_stages(const SourceFile& source, Mode mode, const CheckOptions& options) {
    CheckResult result;
    DiagnosticSink sink;

    // Stage 1: lex and parse. The tree lives on the heap from the start, so
    // every later stage keys its maps by the addresses it keeps.
    const std::vector<Token> tokens = lex(source, sink);
    auto file = std::make_unique<ast::File>(parse(source, tokens, sink));

    std::unique_ptr<ResolvedProgram> resolved;
    std::unique_ptr<TypedProgram> typed;
    if (!sink.has_errors()) {
        resolved = std::make_unique<ResolvedProgram>(resolve(source, *file, sink));
    }
    if (resolved && !sink.has_errors()) {
        typed = std::make_unique<TypedProgram>(
            check_types(source, *file, *resolved, sink, options));
        if (mode == Mode::run) {
            report_missing_entry(*file, *typed, sink);
        }
    }
    if (typed && !sink.has_errors()) {
        check_ownership(source, *file, *resolved, *typed, sink);
    }
    // Layout never causes a false error elsewhere, and running it first would
    // hide real errors, so it runs last.
    if (typed && !sink.has_errors()) {
        check_layout(source, *file, sink);
    }
    // Holes are tasks for `check` (AZ-H0001) and errors for `run` and `test`
    // (AZ-E0111); like layout they are reported for an otherwise clean program.
    if (typed && !sink.has_errors()) {
        if (mode == Mode::check) {
            report_holes(*resolved, *typed, sink, &source);
        } else {
            refuse_holes(*resolved, *typed, sink);
        }
    }

    result.diagnostics = sink.all();
    if (!sink.has_errors()) {
        result.file = std::move(file);
        result.resolved = std::move(resolved);
        result.typed = std::move(typed);
    }
    return result;
}

}  // namespace

bool CheckResult::has_errors() const {
    return std::any_of(diagnostics.begin(), diagnostics.end(), [](const Diagnostic& diagnostic) {
        return diagnostic.severity == Severity::error;
    });
}

CheckResult check_source(const SourceFile& source, const CheckOptions& options) {
    return run_stages(source, Mode::check, options);
}

CheckResult check_source_for_run(const SourceFile& source, const CheckOptions& options) {
    return run_stages(source, Mode::run, options);
}

CheckResult check_source_for_test(const SourceFile& source, const CheckOptions& options) {
    return run_stages(source, Mode::test, options);
}

}  // namespace azri
