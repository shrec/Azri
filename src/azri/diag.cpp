#include "azri/diag.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace azri {

namespace {

constexpr std::size_t kMaxPrinted = 100;
// A fix edit whose replacement is longer prints as `<N bytes>` in text output.
constexpr std::size_t kMaxPrintedReplacement = 200;

std::string_view severity_name(Severity severity) {
    switch (severity) {
        case Severity::error:
            return "error";
        case Severity::warning:
            return "warning";
        case Severity::panic:
            return "panic";
        case Severity::hole:
            return "hole";
    }
    return "error";
}

// Reference §7.1: sorted by start, then code; stable so equal keys keep report order.
void sort_diagnostics(std::vector<Diagnostic>& diagnostics) {
    std::stable_sort(diagnostics.begin(), diagnostics.end(),
                     [](const Diagnostic& a, const Diagnostic& b) {
                         if (a.span.start != b.span.start) {
                             return a.span.start < b.span.start;
                         }
                         return a.code < b.code;
                     });
}

// Sorts, then drops everything past the cap; returns how many were dropped.
std::size_t sort_and_cap(std::vector<Diagnostic>& diagnostics) {
    sort_diagnostics(diagnostics);
    if (diagnostics.size() <= kMaxPrinted) {
        return 0;
    }
    const std::size_t hidden = diagnostics.size() - kMaxPrinted;
    diagnostics.erase(diagnostics.begin() + static_cast<std::ptrdiff_t>(kMaxPrinted),
                      diagnostics.end());
    return hidden;
}

// `path:line:column-end_line:end_column`
std::string span_text(const SourceFile& file, Span span) {
    const LineColumn first = file.location(span.start);
    const LineColumn last = file.location(span.end);
    std::string out = file.path();
    out += ':';
    out += std::to_string(first.line);
    out += ':';
    out += std::to_string(first.column);
    out += '-';
    out += std::to_string(last.line);
    out += ':';
    out += std::to_string(last.column);
    return out;
}

void append_json_string(std::string& out, std::string_view text) {
    static constexpr char kHex[] = "0123456789abcdef";
    out += '"';
    for (const char ch : text) {
        const auto byte = static_cast<unsigned char>(ch);
        if (ch == '"') {
            out += "\\\"";
        } else if (ch == '\\') {
            out += "\\\\";
        } else if (byte < 0x20) {
            out += "\\u00";
            out += kHex[byte >> 4];
            out += kHex[byte & 0x0F];
        } else {
            out += ch;
        }
    }
    out += '"';
}

// `    edit L:C-L:C: "<replacement>"`; a replacement over kMaxPrintedReplacement
// bytes (AZ-E0007 replaces the whole file) prints as `<N bytes>`.
void append_text_edit(std::string& out, const SourceFile& file, const TextEdit& edit) {
    const LineColumn first = file.location(edit.span.start);
    const LineColumn last = file.location(edit.span.end);
    out += "    edit ";
    out += std::to_string(first.line);
    out += ':';
    out += std::to_string(first.column);
    out += '-';
    out += std::to_string(last.line);
    out += ':';
    out += std::to_string(last.column);
    out += ": ";
    if (edit.replacement.size() > kMaxPrintedReplacement) {
        out += '<';
        out += std::to_string(edit.replacement.size());
        out += " bytes>";
    } else {
        append_json_string(out, edit.replacement);
    }
    out += '\n';
}

void append_text_diagnostic(std::string& out, const SourceFile& file,
                            const Diagnostic& diagnostic) {
    out += severity_name(diagnostic.severity);
    out += '[';
    out += diagnostic.code;
    out += "]: ";
    out += span_text(file, diagnostic.span);
    out += ": ";
    out += diagnostic.message;
    out += '\n';
    if (diagnostic.severity == Severity::hole) {
        return;  // one line: its notes carry the facts for the JSON form
    }
    for (const Note& note : diagnostic.notes) {
        out += "  note: ";
        out += span_text(note.source != nullptr ? *note.source : file, note.span);
        out += ": ";
        out += note.message;
        out += '\n';
    }
    if (diagnostic.fix) {
        out += "  fix: ";
        out += diagnostic.fix->title;
        out += '\n';
        for (const TextEdit& edit : diagnostic.fix->edits) {
            append_text_edit(out, file, edit);
        }
    }
}

void append_json_number(std::string& out, std::string_view key, std::uint32_t value) {
    out += '"';
    out += key;
    out += "\":";
    out += std::to_string(value);
}

void append_json_span(std::string& out, const SourceFile& file, Span span) {
    const LineColumn first = file.location(span.start);
    const LineColumn last = file.location(span.end);
    out += "{\"file\":";
    append_json_string(out, file.path());
    out += ',';
    append_json_number(out, "start", span.start);
    out += ',';
    append_json_number(out, "end", span.end);
    out += ',';
    append_json_number(out, "line", first.line);
    out += ',';
    append_json_number(out, "column", first.column);
    out += ',';
    append_json_number(out, "end_line", last.line);
    out += ',';
    append_json_number(out, "end_column", last.column);
    out += '}';
}

void append_json_notes(std::string& out, const SourceFile& file,
                       const std::vector<Note>& notes) {
    out += "\"notes\":[";
    for (std::size_t i = 0; i < notes.size(); ++i) {
        if (i > 0) {
            out += ',';
        }
        out += "{\"message\":";
        append_json_string(out, notes[i].message);
        out += ",\"span\":";
        append_json_span(out, notes[i].source != nullptr ? *notes[i].source : file,
                         notes[i].span);
        out += '}';
    }
    out += ']';
}

void append_json_fix(std::string& out, const SourceFile& file, const Fix& fix) {
    out += ",\"fix\":{\"title\":";
    append_json_string(out, fix.title);
    out += ",\"edits\":[";
    for (std::size_t i = 0; i < fix.edits.size(); ++i) {
        if (i > 0) {
            out += ',';
        }
        out += "{\"span\":";
        append_json_span(out, file, fix.edits[i].span);
        out += ",\"replacement\":";
        append_json_string(out, fix.edits[i].replacement);
        out += '}';
    }
    out += "]}";
}

// The hole members: `expected`, `scope` as name/type pairs, `effects` as names.
void append_json_hole(std::string& out, const HoleFacts& facts) {
    out += ",\"expected\":";
    append_json_string(out, facts.expected);
    out += ",\"scope\":[";
    for (std::size_t i = 0; i < facts.scope.size(); ++i) {
        if (i > 0) {
            out += ',';
        }
        out += "{\"name\":";
        append_json_string(out, facts.scope[i].first);
        out += ",\"type\":";
        append_json_string(out, facts.scope[i].second);
        out += '}';
    }
    out += "],\"effects\":[";
    for (std::size_t i = 0; i < facts.effects.size(); ++i) {
        if (i > 0) {
            out += ',';
        }
        append_json_string(out, facts.effects[i]);
    }
    out += ']';
    if (!facts.templates.empty()) {
        out += ",\"templates\":[";
        for (std::size_t i = 0; i < facts.templates.size(); ++i) {
            if (i > 0) {
                out += ',';
            }
            append_json_string(out, facts.templates[i]);
        }
        out += ']';
    }
}

// A diagnostic without a fix omits the "fix" member.
void append_json_diagnostic(std::string& out, const SourceFile& file,
                            const Diagnostic& diagnostic) {
    out += "{\"code\":";
    append_json_string(out, diagnostic.code);
    out += ",\"severity\":";
    append_json_string(out, severity_name(diagnostic.severity));
    out += ",\"message\":";
    append_json_string(out, diagnostic.message);
    out += ",\"span\":";
    append_json_span(out, file, diagnostic.span);
    out += ',';
    if (const std::optional<HoleFacts> hole = hole_facts(diagnostic)) {
        out += "\"notes\":[]";
        append_json_hole(out, *hole);
    } else {
        append_json_notes(out, file, diagnostic.notes);
    }
    if (diagnostic.fix) {
        append_json_fix(out, file, *diagnostic.fix);
    }
    out += "}\n";
}

}  // namespace

void DiagnosticSink::report(Diagnostic diagnostic) {
    diagnostics_.push_back(std::move(diagnostic));
}

const std::vector<Diagnostic>& DiagnosticSink::all() const {
    return diagnostics_;
}

bool DiagnosticSink::has_errors() const {
    return std::any_of(diagnostics_.begin(), diagnostics_.end(),
                       [](const Diagnostic& d) { return d.severity == Severity::error; });
}

std::string render_text(const SourceFile& file, std::vector<Diagnostic> diagnostics) {
    const std::size_t hidden = sort_and_cap(diagnostics);
    std::string out;
    for (const Diagnostic& diagnostic : diagnostics) {
        append_text_diagnostic(out, file, diagnostic);
    }
    if (hidden > 0) {
        out += "note: ";
        out += std::to_string(hidden);
        out += " more diagnostics not shown\n";
    }
    return out;
}

std::string render_json(const SourceFile& file, std::vector<Diagnostic> diagnostics) {
    sort_and_cap(diagnostics);
    std::string out;
    for (const Diagnostic& diagnostic : diagnostics) {
        append_json_diagnostic(out, file, diagnostic);
    }
    return out;
}

std::string apply_fix(std::string_view text, const Fix& fix) {
    std::size_t previous_end = 0;
    for (const TextEdit& edit : fix.edits) {
        if (edit.span.start > edit.span.end || edit.span.end > text.size() ||
            edit.span.start < previous_end) {
            return std::string(text);
        }
        previous_end = edit.span.end;
    }
    std::string out;
    std::size_t cursor = 0;
    for (const TextEdit& edit : fix.edits) {
        out.append(text.substr(cursor, edit.span.start - cursor));
        out += edit.replacement;
        cursor = edit.span.end;
    }
    out.append(text.substr(cursor));
    return out;
}

namespace {

std::string hole_message(const HoleFacts& facts) {
    std::string out = "expected " + facts.expected + "; in scope: ";
    if (facts.scope.empty()) {
        out += "none";
    }
    for (std::size_t i = 0; i < facts.scope.size(); ++i) {
        out += i > 0 ? ", " : "";
        out += facts.scope[i].first;
        out += ": ";
        out += facts.scope[i].second;
    }
    out += "; effects: ";
    if (facts.effects.empty()) {
        out += "none";
    }
    for (std::size_t i = 0; i < facts.effects.size(); ++i) {
        out += i > 0 ? ", " : "";
        out += facts.effects[i];
    }
    for (std::size_t i = 0; i < facts.templates.size(); ++i) {
        out += i > 0 ? ", " : "; templates: ";
        out += facts.templates[i];
    }
    return out;
}

}  // namespace

Diagnostic hole_diagnostic(Span span, const HoleFacts& facts) {
    Diagnostic diagnostic;
    diagnostic.code = "AZ-H0001";
    diagnostic.severity = Severity::hole;
    diagnostic.message = hole_message(facts);
    diagnostic.span = span;
    std::string effects;
    for (std::size_t i = 0; i < facts.effects.size(); ++i) {
        effects += i > 0 ? "\n" : "";
        effects += facts.effects[i];
    }
    diagnostic.notes.push_back(Note{facts.expected, span});
    diagnostic.notes.push_back(Note{effects, span});
    for (const auto& entry : facts.scope) {
        diagnostic.notes.push_back(Note{entry.first + "\n" + entry.second, span});
    }
    if (!facts.templates.empty()) {
        // A scope note always has a name before its LF, so a note that starts with
        // LF is the template list.
        std::string templates;
        for (const std::string& name : facts.templates) {
            templates += "\n" + name;
        }
        diagnostic.notes.push_back(Note{templates, span});
    }
    return diagnostic;
}

std::optional<HoleFacts> hole_facts(const Diagnostic& diagnostic) {
    if (diagnostic.severity != Severity::hole || diagnostic.notes.size() < 2) {
        return std::nullopt;
    }
    HoleFacts facts;
    facts.expected = diagnostic.notes[0].message;
    const std::string& effects = diagnostic.notes[1].message;
    std::size_t start = 0;
    while (start < effects.size()) {
        std::size_t end = effects.find('\n', start);
        if (end == std::string::npos) {
            end = effects.size();
        }
        facts.effects.push_back(effects.substr(start, end - start));
        start = end + 1;
    }
    for (std::size_t i = 2; i < diagnostic.notes.size(); ++i) {
        const std::string& entry = diagnostic.notes[i].message;
        const std::size_t split = entry.find('\n');
        if (split == std::string::npos) {
            return std::nullopt;
        }
        if (split == 0) {
            std::size_t from = 1;
            while (from <= entry.size()) {
                std::size_t end = entry.find('\n', from);
                if (end == std::string::npos) {
                    end = entry.size();
                }
                facts.templates.push_back(entry.substr(from, end - from));
                from = end + 1;
            }
            continue;
        }
        facts.scope.emplace_back(entry.substr(0, split), entry.substr(split + 1));
    }
    return facts;
}

}  // namespace azri
