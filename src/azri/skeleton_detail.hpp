#pragma once

#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "azri/ast.hpp"
#include "azri/skeleton.hpp"
#include "azri/source.hpp"
#include "azri/token.hpp"

// Matching and renaming of one template, shared by skeleton.cpp and
// skeleton_template.cpp. Not a public API.
namespace azri::skeleton_detail {

// A template read as an AZRI module: its tokens (for renaming by token), its tree
// and the roles of its items. `problem` is non-empty when it is not a template:
// it does not parse, has no `fn`, or has a part not named `<anchor>_<suffix>` or
// whose body is not exactly `hole`.
struct ParsedTemplate {
    explicit ParsedTemplate(const Template& entry_in)
        : entry(&entry_in), source(entry_in.name + ".azr", entry_in.source) {}

    const Template* entry;
    SourceFile source;
    std::vector<Token> tokens;
    ast::File tree;
    std::size_t anchor = 0;            // index into tree.items
    std::vector<std::size_t> parts;    // indices into tree.items, in source order
    bool has_item = false;             // declares the placeholder `struct Item`
    std::string problem;

    const ast::FnDecl& anchor_fn() const;
    const ast::FnDecl& part_fn(std::size_t position) const;
};

void analyze(ParsedTemplate& parsed);

// The declared effect names of `fn` without `none`, as written.
std::vector<std::string> effect_names(const ast::FnDecl& fn);

// `none`, or the effect names joined by `, `.
std::string effects_text(const ast::FnDecl& fn);

// `a, b, c`.
std::string join_text(const std::vector<std::string>& items, const std::string& separator);

// The anchor's shape as `(String) -> ExitCode; effects: io.fs`.
std::string shape_text(const ParsedTemplate& parsed);

struct MatchResult {
    bool matches = false;
    std::string bound;  // the user type `Item` stands for; empty when none
    std::string why;    // when not matching
};

// Whether `fn` (a function of the user's file) has the anchor's shape: parameter
// types in order and return type equal with `Item` bound to one of `user_types`
// throughout, and every effect of the anchor declared. Names are ignored.
MatchResult match_template(const ParsedTemplate& parsed, const ast::FnDecl& fn,
                           const std::set<std::string>& user_types);

// Whether the text inside the braces of `body` is exactly `hole` (whitespace around
// it allowed, no comment).
bool body_is_hole(const SourceFile& source, const ast::Block& body);

// The names a block declares: `let` names, `for` variables and `match` binders,
// nested blocks included.
std::set<std::string> body_locals(const ast::Block& body);

using Renames = std::map<std::string, std::string>;

// The bytes of `range` in the template with each identifier token that is a key of
// `renames` replaced, one lookup per token. A token after `.` (a field or method)
// or before `:` (an argument or field label) is never replaced.
std::string renamed_slice(const ParsedTemplate& parsed, Span range, const Renames& renames);

}  // namespace azri::skeleton_detail
