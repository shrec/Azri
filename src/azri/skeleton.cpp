#include "azri/skeleton.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/format.hpp"
#include "azri/lexer.hpp"
#include "azri/parser.hpp"
#include "azri/skeleton_detail.hpp"
#include "azri/source.hpp"
#include "azri/token.hpp"

namespace azri {

using namespace skeleton_detail;

namespace {

SkeletonOutcome refuse(std::string reason) {
    SkeletonOutcome outcome;
    outcome.refusal = std::move(reason);
    return outcome;
}

// A refusal because `text` (the file, or the result of the insertion) has errors.
SkeletonOutcome refuse_with(std::string reason, std::vector<Diagnostic> diagnostics,
                            std::string text) {
    SkeletonOutcome outcome = refuse(std::move(reason));
    outcome.diagnostics = std::move(diagnostics);
    outcome.diagnostic_text = std::move(text);
    return outcome;
}

// What the function's file declares: the top-level names, the user structs and
// enums `Item` may stand for, and the function itself.
struct FileFacts {
    std::set<std::string> declared;
    std::set<std::string> user_types;
    const ast::FnDecl* target = nullptr;
    const ast::Item* target_item = nullptr;
};

FileFacts read_facts(const ast::File& tree, std::string_view function) {
    FileFacts facts;
    for (const ast::Item& item : tree.items) {
        if (const auto* fn = std::get_if<ast::FnDecl>(&item.node)) {
            facts.declared.insert(fn->name.name);
            if (fn->name.name == function) {
                facts.target = fn;
                facts.target_item = &item;
            }
        } else if (const auto* entry = std::get_if<ast::EntryDecl>(&item.node)) {
            facts.declared.insert(entry->name.name);
        } else if (const auto* record = std::get_if<ast::StructDecl>(&item.node)) {
            facts.declared.insert(record->name.name);
            facts.user_types.insert(record->name.name);
        } else if (const auto* choice = std::get_if<ast::EnumDecl>(&item.node)) {
            facts.declared.insert(choice->name.name);
            facts.user_types.insert(choice->name.name);
        } else if (const auto* alias = std::get_if<ast::TypeDecl>(&item.node)) {
            facts.declared.insert(alias->name.name);
        }
    }
    return facts;
}

// The template an insertion uses, with the type `Item` stands for.
struct Choice {
    const ParsedTemplate* chosen = nullptr;
    std::string bound;
    std::optional<SkeletonOutcome> refusal;
};

Choice choose_template(const std::vector<ParsedTemplate>& templates, const ast::FnDecl& fn,
                       const FileFacts& facts, std::optional<std::string_view> template_name) {
    Choice choice;
    const std::string name = fn.name.name;
    if (template_name) {
        for (const ParsedTemplate& candidate : templates) {
            if (candidate.entry->name == *template_name) {
                choice.chosen = &candidate;
            }
        }
        if (choice.chosen == nullptr) {
            SkeletonOutcome outcome =
                refuse("no template named '" + std::string(*template_name) + "'");
            outcome.unknown_template = true;
            for (const ParsedTemplate& candidate : templates) {
                outcome.candidates.push_back(candidate.entry->name + ": " + shape_text(candidate));
            }
            choice.refusal = std::move(outcome);
            return choice;
        }
        const MatchResult match = match_template(*choice.chosen, fn, facts.user_types);
        if (!match.matches) {
            choice.refusal = refuse("template '" + choice.chosen->entry->name +
                                    "' does not match '" + name + "': " + match.why);
            return choice;
        }
        choice.bound = match.bound;
        return choice;
    }
    std::vector<const ParsedTemplate*> matching;
    std::vector<std::string> bounds;
    for (const ParsedTemplate& candidate : templates) {
        const MatchResult match = match_template(candidate, fn, facts.user_types);
        if (match.matches) {
            matching.push_back(&candidate);
            bounds.push_back(match.bound);
        }
    }
    if (matching.size() == 1) {
        choice.chosen = matching.front();
        choice.bound = bounds.front();
        return choice;
    }
    SkeletonOutcome outcome;
    if (matching.empty()) {
        outcome = refuse("no template matches '" + name + "'");
        for (const ParsedTemplate& candidate : templates) {
            outcome.candidates.push_back(candidate.entry->name + ": " + shape_text(candidate));
        }
    } else {
        outcome = refuse("several templates match '" + name + "'; name one with --template");
        for (const ParsedTemplate* candidate : matching) {
            outcome.candidates.push_back(candidate->entry->name + ": " + shape_text(*candidate));
        }
    }
    choice.refusal = std::move(outcome);
    return choice;
}

// The text of one inserted part: the template's header renamed, FN's effects and
// the body `hole`.
std::string part_text(const ParsedTemplate& tpl, std::size_t position, const Renames& renames,
                      const ast::FnDecl& target) {
    const ast::FnDecl& part = tpl.part_fn(position);
    return renamed_slice(tpl, part.header_span, renames) + "\neffects: " + effects_text(target) +
           "\n{\n    hole\n}";
}

}  // namespace

const Template* find_template(std::span<const Template> catalog, std::string_view name) {
    for (const Template& entry : catalog) {
        if (entry.name == name) {
            return &entry;
        }
    }
    return nullptr;
}

std::string describe_template(const Template& entry) {
    ParsedTemplate parsed(entry);
    analyze(parsed);
    if (!parsed.problem.empty()) {
        return entry.name + ": not a valid template (" + parsed.problem + ")";
    }
    return entry.name + ": " + shape_text(parsed);
}

std::string unknown_template_reason(std::string_view name) {
    return "unknown template '" + std::string(name) + "' (`azri skeleton --list` names the templates)";
}

std::vector<std::string> matching_templates(const SourceFile& file, const ast::FnDecl& fn,
                                            const std::set<std::string>& user_types,
                                            std::span<const Template> catalog) {
    std::vector<std::string> names;
    if (!body_is_hole(file, fn.body)) {
        return names;
    }
    for (const Template& entry : catalog) {
        ParsedTemplate parsed(entry);
        analyze(parsed);
        if (parsed.problem.empty() && match_template(parsed, fn, user_types).matches) {
            names.push_back(entry.name);
        }
    }
    return names;
}

SkeletonOutcome insert_skeleton(const SourceFile& file, std::string_view function,
                                std::optional<std::string_view> template_name,
                                std::span<const Template> catalog) {
    CheckResult checked = check_source(file);
    if (checked.has_errors()) {
        return refuse_with("the file has errors", std::move(checked.diagnostics),
                           std::string(file.text()));
    }
    const std::string fn_name(function);
    const FileFacts facts = read_facts(*checked.file, function);
    if (facts.target == nullptr) {
        return refuse("no fn named '" + fn_name + "' in the file");
    }
    const ast::FnDecl& target = *facts.target;
    if (!body_is_hole(file, target.body)) {
        return refuse("the body of '" + fn_name + "' is not exactly `hole`");
    }
    std::vector<ParsedTemplate> templates;
    templates.reserve(catalog.size());
    for (const Template& entry : catalog) {
        templates.emplace_back(entry);
        analyze(templates.back());
        if (!templates.back().problem.empty()) {
            return refuse("template '" + entry.name + "' is not a valid template: " +
                          templates.back().problem);
        }
    }
    Choice choice = choose_template(templates, target, facts, template_name);
    if (choice.refusal) {
        return std::move(*choice.refusal);
    }
    const ParsedTemplate& tpl = *choice.chosen;
    const ast::FnDecl& anchor = tpl.anchor_fn();

    Renames part_renames;
    if (!choice.bound.empty() && choice.bound != "Item") {
        part_renames["Item"] = choice.bound;
    }
    std::vector<std::string> new_names;
    for (std::size_t position = 0; position < tpl.parts.size(); ++position) {
        const std::string& old_name = tpl.part_fn(position).name.name;
        std::string new_name = fn_name + old_name.substr(anchor.name.name.size());
        if (facts.declared.contains(new_name)) {
            return refuse("the part name '" + new_name + "' is already declared");
        }
        part_renames[old_name] = new_name;
        new_names.push_back(std::move(new_name));
    }
    const std::set<std::string> locals = body_locals(anchor.body);
    for (const ast::Param& param : target.params) {
        if (locals.contains(param.name.name)) {
            return refuse("the parameter '" + param.name.name + "' of '" + fn_name +
                          "' is named like a local of the template's structure; rename it");
        }
    }
    Renames body_renames = part_renames;
    for (std::size_t index = 0; index < anchor.params.size(); ++index) {
        body_renames[anchor.params[index].name.name] = target.params[index].name.name;
    }

    // FN's `hole` body becomes the anchor body; the parts follow FN's item.
    const std::string_view text = file.text();
    const std::size_t body_start = target.body.span.start;
    const std::size_t body_end = target.body.span.end;
    const std::size_t item_end = std::max<std::size_t>(facts.target_item->span.end, body_end);
    std::string spliced(text.substr(0, body_start));
    spliced += renamed_slice(tpl, anchor.body.span, body_renames);
    spliced += text.substr(body_end, item_end - body_end);
    for (std::size_t position = 0; position < tpl.parts.size(); ++position) {
        spliced += "\n\n" + part_text(tpl, position, part_renames, target);
    }
    spliced += text.substr(item_end);

    const SourceFile spliced_file(file.path(), spliced);
    DiagnosticSink sink;
    const std::vector<Token> tokens = lex(spliced_file, sink);
    const ast::File tree = parse(spliced_file, tokens, sink);
    if (sink.has_errors()) {
        return refuse_with("the result does not parse", sink.all(), std::move(spliced));
    }
    std::string formatted = format_file(spliced_file, tree);
    const SourceFile result_file(file.path(), formatted);
    CheckResult result = check_source(result_file);
    if (result.has_errors()) {
        return refuse_with("the result does not check", std::move(result.diagnostics),
                           std::move(formatted));
    }
    SkeletonOutcome outcome;
    outcome.inserted = true;
    outcome.text = std::move(formatted);
    outcome.template_name = tpl.entry->name;
    outcome.parts = std::move(new_names);
    return outcome;
}

}  // namespace azri
