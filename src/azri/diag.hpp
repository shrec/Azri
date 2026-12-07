#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "azri/source.hpp"

namespace azri {

enum class Severity { error, warning, panic };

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

}  // namespace azri
