#pragma once

#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/source.hpp"

// `azri skeleton` (toolchain reference §8.1, design 2026-12-08 §4): the insertion
// of a template's structure into a function whose body is `hole`. The library
// takes the catalog as a parameter; the command passes embedded_templates().
namespace azri {

// One template: `name` is its file name without `.azr`, `source` its bytes. The
// first `fn` of the module is the anchor (signature = shape, body = structure);
// every other `fn` is a part named `<anchor>_<suffix>` whose body is `hole`; an
// optional `struct Item` is the placeholder for one user struct or enum.
struct Template {
    std::string name;
    std::string source;
};

// Every templates/*.azr of the source tree, embedded at build time (CMake), in
// name order. Defined by the generated azri_templates.cpp.
const std::vector<Template>& embedded_templates();

struct SkeletonOutcome {
    bool inserted = false;
    // Inserted: the new, formatted file text, the template and the new part names
    // in template order.
    std::string text;
    std::string template_name;
    std::vector<std::string> parts;
    // Refused: the cause on one line, and the template lines (`describe_template`)
    // it lists, if any.
    std::string refusal;
    std::vector<std::string> candidates;
    // True when the refusal is a `template_name` that is not in the catalog.
    bool unknown_template = false;
    // The error diagnostics behind a refusal ("FILE has errors", "the result does
    // not check"), with the text they refer to; empty otherwise.
    std::vector<Diagnostic> diagnostics;
    std::string diagnostic_text;
};

// Inserts a template into the `fn` named `function` of `file`. Refuses, changing
// nothing, when FILE has an error, the function is missing or its body is not
// exactly `hole`, no template or several match (or `template_name` does not), a
// part name is already declared, a parameter of the function is named like a
// local of the anchor body, or the result has an error. Never throws on bad input.
SkeletonOutcome insert_skeleton(const SourceFile& file, std::string_view function,
                                std::optional<std::string_view> template_name,
                                std::span<const Template> catalog);

// The template named `name`, or nullptr.
const Template* find_template(std::span<const Template> catalog, std::string_view name);

// The refusal text for a template name that is not in the catalog, shared by
// `azri skeleton` (usage error) and the MCP tool `skeleton`.
std::string unknown_template_reason(std::string_view name);

// `name: (String) -> ExitCode; effects: io.stderr, io.fs`: the shape of the
// anchor, parameter types in order, return type and effects (`none` when empty).
// A template that does not parse reads `name: not a valid template (<why>)`.
std::string describe_template(const Template& entry);

// The names, in catalog order, of the templates whose shape `fn` matches by the
// rules of insert_skeleton, when the body of `fn` is exactly `hole` in `file`;
// empty otherwise. `user_types` are the structs and enums the file declares. The
// AZ-H0001 task of such a hole lists them.
std::vector<std::string> matching_templates(const SourceFile& file, const ast::FnDecl& fn,
                                            const std::set<std::string>& user_types,
                                            std::span<const Template> catalog);

}  // namespace azri
