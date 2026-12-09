#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "azri/source.hpp"

namespace azri {

// `hole` is a typed hole task (AZ-H0001): reported by `check`, never an error.
enum class Severity { error, warning, panic, hole };

struct TextEdit {
    Span span;
    std::string replacement;
};

// Machine-applicable fix (reference §7.2): edits are sorted by start, do not
// overlap, refer to the original bytes and apply together or not at all.
struct Fix {
    std::string title;
    std::vector<TextEdit> edits;
};

struct Note {
    std::string message;
    Span span;
    // The file `span` is in when it is not the diagnostic's own: a frame of a
    // panic's call stack in another module of a program (modules M1-3). It
    // must outlive the rendering. `{}`: two-member initializers stay warning-free.
    const SourceFile* source{};
};

struct Diagnostic {
    std::string code;
    Severity severity;
    std::string message;
    Span span;
    std::vector<Note> notes;
    std::optional<Fix> fix;
};

class DiagnosticSink {
public:
    void report(Diagnostic diagnostic);
    const std::vector<Diagnostic>& all() const;
    bool has_errors() const;

private:
    std::vector<Diagnostic> diagnostics_;
};

// Reference §7.1 order (start, then code; ties keep report order) and cap (100
// printed, then `note: N more diagnostics not shown`), §7.3 text form.
std::string render_text(const SourceFile& file, std::vector<Diagnostic> diagnostics);

// Reference §7.3: one JSON object per line, same order and cap as render_text.
// Every output line is a JSON object, so the cap note is not printed here.
std::string render_json(const SourceFile& file, std::vector<Diagnostic> diagnostics);

// Reference §7.2: applies all edits against the original offsets, or returns
// `text` unchanged when the edits are unsorted, overlapping or out of range.
std::string apply_fix(std::string_view text, const Fix& fix);

// Toolchain reference §7.4 AZ-H0001: one typed hole, a task and never an error
// (severity `hole`). `scope` holds (name, type) in declaration order; `effects`
// the declared effects of the enclosing function in canonical order, empty for
// `none`; `templates` the names of the skeleton templates that fit a hole which is
// the whole body of a `fn` (catalog order), empty everywhere else.
struct HoleFacts {
    std::string expected;
    std::vector<std::pair<std::string, std::string>> scope;
    std::vector<std::string> effects;
    std::vector<std::string> templates{};  // `{}`: older three-member initializers stay warning-free
};

// The AZ-H0001 diagnostic of `facts` at `span`. Its `message` is the whole text
// form after the span (`expected T; in scope: a: T, ...; effects: ...`, then
// `; templates: a, b` when there are templates), so the text rendering prints one
// line; the facts also ride in `notes` (expected type, effects joined by LF, one
// `name LF type` note per name in scope, then, when there are templates, one note
// that starts with LF followed by the names joined by LF), which render_json turns
// into the `expected`, `scope`, `effects` and, when present, `templates` fields.
Diagnostic hole_diagnostic(Span span, const HoleFacts& facts);

// The facts of a Severity::hole diagnostic made by hole_diagnostic.
std::optional<HoleFacts> hole_facts(const Diagnostic& diagnostic);

}  // namespace azri
