#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "azri/diag.hpp"
#include "azri/outline.hpp"
#include "azri/skeleton.hpp"
#include "azri/source.hpp"
#include "azri/workspace_detail.hpp"

namespace azri {

using workspace_detail::analyze;
using workspace_detail::changed_items;
using workspace_detail::FileState;
using workspace_detail::refuse;

namespace {

// What follows `refused: <reason>`: the diagnostics behind it (rendered against the
// text they refer to), then one indented line per candidate template, as the CLI
// prints them.
std::string refusal_details(std::string_view file, const SkeletonOutcome& outcome) {
    std::string out;
    if (!outcome.diagnostics.empty()) {
        const SourceFile shown{std::string(file), outcome.diagnostic_text};
        out += render_text(shown, outcome.diagnostics);
    }
    for (const std::string& line : outcome.candidates) {
        out += "  " + line + "\n";
    }
    return out;
}

// The AZ-H0001 tasks of `state` that lie inside one of the new part functions, in
// the text form `check` prints them.
std::string new_holes(const FileState& state, const std::vector<std::string>& parts) {
    std::vector<Diagnostic> holes;
    for (const Diagnostic& diagnostic : state.checked.diagnostics) {
        if (diagnostic.severity != Severity::hole) {
            continue;
        }
        for (const std::string& part : parts) {
            const OutlineItem* item = find_item(state.items, "fn " + part);
            if (item != nullptr && diagnostic.span.start >= item->span.start &&
                diagnostic.span.end <= item->span.end) {
                holes.push_back(diagnostic);
                break;
            }
        }
    }
    return render_text(*state.source, std::move(holes));
}

}  // namespace

Reply Workspace::skeleton(std::string_view file, std::string_view function,
                          std::optional<std::string_view> template_name) {
    const Loaded loaded = load(file, true);
    if (loaded.refusal) {
        return refuse(loaded.prefix, *loaded.refusal);
    }
    const std::span<const Template> catalog = embedded_templates();
    if (template_name && find_template(catalog, *template_name) == nullptr) {
        return refuse(loaded.prefix, unknown_template_reason(*template_name));
    }
    const SkeletonOutcome outcome =
        insert_skeleton(*loaded.entry->source, function, template_name, catalog);
    if (!outcome.inserted) {
        return refuse(loaded.prefix, outcome.refusal, refusal_details(file, outcome));
    }
    const std::string name(file);
    const auto entry = std::make_shared<Entry>(analyze(name, outcome.text, check_options_));
    const std::string changed = changed_items(loaded.entry.get(), *entry);
    const Reply stored = store(name, loaded.prefix, entry);
    if (!stored.ok) {
        return stored;
    }
    std::string text = stored.text + "inserted template " + outcome.template_name + ": ";
    for (std::size_t index = 0; index < outcome.parts.size(); ++index) {
        text += (index > 0 ? ", " : "") + outcome.parts[index];
    }
    text += "\n" + changed + "file " + name + " " + entry->hash + "\n";
    return Reply{true, text + new_holes(*entry, outcome.parts)};
}

}  // namespace azri
