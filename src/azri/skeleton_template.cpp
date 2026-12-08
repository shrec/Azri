#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/format.hpp"
#include "azri/lexer.hpp"
#include "azri/parser.hpp"
#include "azri/skeleton_detail.hpp"
#include "azri/source.hpp"
#include "azri/token.hpp"

namespace azri::skeleton_detail {

namespace {

constexpr std::string_view placeholder = "Item";
constexpr std::string_view blank = " \t\r\n";

// Whether `actual` is the type `shape` stands for. The placeholder `Item` takes
// one user type without arguments and keeps it in `bound`.
bool same_type(const ast::TypeExpr& shape, const ast::TypeExpr& actual, bool has_item,
               const std::set<std::string>& user_types, std::optional<std::string>& bound) {
    if (has_item && shape.args.empty() && shape.name.name == placeholder) {
        if (!actual.args.empty() || !user_types.contains(actual.name.name)) {
            return false;
        }
        if (bound && *bound != actual.name.name) {
            return false;
        }
        bound = actual.name.name;
        return true;
    }
    if (shape.name.name != actual.name.name || shape.args.size() != actual.args.size()) {
        return false;
    }
    for (std::size_t index = 0; index < shape.args.size(); ++index) {
        if (!same_type(shape.args[index], actual.args[index], has_item, user_types, bound)) {
            return false;
        }
    }
    return true;
}

void add_locals(const ast::Block& block, std::set<std::string>& names);

void add_statement_locals(const ast::Stmt& stmt, std::set<std::string>& names) {
    if (const auto* declaration = std::get_if<ast::LetStmt>(&stmt.node)) {
        if (declaration->name) {
            names.insert(declaration->name->name);
        }
    } else if (const auto* branch = std::get_if<ast::IfStmt>(&stmt.node)) {
        add_locals(branch->then_block, names);
        if (branch->else_if) {
            add_statement_locals(*branch->else_if, names);
        }
        if (branch->else_block) {
            add_locals(*branch->else_block, names);
        }
    } else if (const auto* repeat = std::get_if<ast::WhileStmt>(&stmt.node)) {
        add_locals(repeat->body, names);
    } else if (const auto* each = std::get_if<ast::ForStmt>(&stmt.node)) {
        names.insert(each->variable.name);
        add_locals(each->body, names);
    } else if (const auto* choice = std::get_if<ast::MatchStmt>(&stmt.node)) {
        for (const ast::MatchArm& arm : choice->arms) {
            if (arm.pattern.binder && arm.pattern.binder->name) {
                names.insert(arm.pattern.binder->name->name);
            }
            if (const auto* block = std::get_if<ast::Block>(&arm.body)) {
                add_locals(*block, names);
            } else {
                const ast::StmtPtr& inner = std::get<ast::StmtPtr>(arm.body);
                if (inner) {
                    add_statement_locals(*inner, names);
                }
            }
        }
    }
}

void add_locals(const ast::Block& block, std::set<std::string>& names) {
    for (const ast::StmtPtr& stmt : block.stmts) {
        add_statement_locals(*stmt, names);
    }
}

}  // namespace

const ast::FnDecl& ParsedTemplate::anchor_fn() const {
    return std::get<ast::FnDecl>(tree.items[anchor].node);
}

const ast::FnDecl& ParsedTemplate::part_fn(std::size_t position) const {
    return std::get<ast::FnDecl>(tree.items[parts[position]].node);
}

bool body_is_hole(const SourceFile& source, const ast::Block& body) {
    std::string_view text = source.slice(body.span);
    if (text.size() < 2 || text.front() != '{' || text.back() != '}') {
        return false;
    }
    text = text.substr(1, text.size() - 2);
    const std::size_t first = text.find_first_not_of(blank);
    if (first == std::string_view::npos) {
        return false;
    }
    const std::size_t last = text.find_last_not_of(blank);
    return text.substr(first, last - first + 1) == "hole";
}

std::set<std::string> body_locals(const ast::Block& body) {
    std::set<std::string> names;
    add_locals(body, names);
    return names;
}

void analyze(ParsedTemplate& parsed) {
    DiagnosticSink sink;
    parsed.tokens = lex(parsed.source, sink);
    parsed.tree = parse(parsed.source, parsed.tokens, sink);
    // A catalog entry's name need not be its module's file stem (a test catalog
    // names its own entries), so the module-name rule AZ-E0106 is not an error here.
    const bool broken = std::any_of(sink.all().begin(), sink.all().end(), [](const Diagnostic& d) {
        return d.severity == Severity::error && d.code != "AZ-E0106";
    });
    if (broken) {
        parsed.problem = "it does not parse";
        return;
    }
    bool found_anchor = false;
    std::string anchor_name;
    for (std::size_t index = 0; index < parsed.tree.items.size(); ++index) {
        const ast::Item& item = parsed.tree.items[index];
        if (const auto* record = std::get_if<ast::StructDecl>(&item.node)) {
            if (record->name.name == placeholder) {
                parsed.has_item = true;
            }
        } else if (const auto* fn = std::get_if<ast::FnDecl>(&item.node)) {
            if (!found_anchor) {
                found_anchor = true;
                parsed.anchor = index;
                anchor_name = fn->name.name;
            } else if (!fn->name.name.starts_with(anchor_name + "_")) {
                parsed.problem = "part '" + fn->name.name + "' is not named " + anchor_name + "_<suffix>";
                return;
            } else if (!body_is_hole(parsed.source, fn->body)) {
                parsed.problem = "the body of part '" + fn->name.name + "' is not exactly `hole`";
                return;
            } else {
                parsed.parts.push_back(index);
            }
        }
    }
    if (!found_anchor) {
        parsed.problem = "it has no fn";
    }
}

std::vector<std::string> effect_names(const ast::FnDecl& fn) {
    std::vector<std::string> names;
    if (fn.clauses.effects) {
        for (const ast::EffectRef& effect : fn.clauses.effects->effects) {
            if (effect.name != "none") {
                names.push_back(effect.name);
            }
        }
    }
    return names;
}

std::string join_text(const std::vector<std::string>& items, const std::string& separator) {
    std::string text;
    for (std::size_t index = 0; index < items.size(); ++index) {
        if (index > 0) {
            text += separator;
        }
        text += items[index];
    }
    return text;
}

std::string effects_text(const ast::FnDecl& fn) {
    const std::vector<std::string> names = effect_names(fn);
    return names.empty() ? std::string("none") : join_text(names, ", ");
}

std::string shape_text(const ParsedTemplate& parsed) {
    const ast::FnDecl& anchor = parsed.anchor_fn();
    std::vector<std::string> types;
    for (const ast::Param& param : anchor.params) {
        types.push_back(format_detail::format_type(param.type));
    }
    return "(" + join_text(types, ", ") + ") -> " + format_detail::format_type(anchor.return_type) +
           "; effects: " + effects_text(anchor);
}

MatchResult match_template(const ParsedTemplate& parsed, const ast::FnDecl& fn,
                           const std::set<std::string>& user_types) {
    MatchResult result;
    const ast::FnDecl& anchor = parsed.anchor_fn();
    std::optional<std::string> bound;
    bool same = anchor.params.size() == fn.params.size();
    for (std::size_t index = 0; same && index < anchor.params.size(); ++index) {
        same = same_type(anchor.params[index].type, fn.params[index].type, parsed.has_item,
                         user_types, bound);
    }
    if (same) {
        same = same_type(anchor.return_type, fn.return_type, parsed.has_item, user_types, bound);
    }
    if (!same) {
        result.why = "its parameter types or return type differ from " + shape_text(parsed);
        return result;
    }
    const std::vector<std::string> declared = effect_names(fn);
    std::vector<std::string> missing;
    for (const std::string& effect : effect_names(anchor)) {
        if (std::find(declared.begin(), declared.end(), effect) == declared.end()) {
            missing.push_back(effect);
        }
    }
    if (!missing.empty()) {
        result.why = "the function does not declare " + join_text(missing, ", ");
        return result;
    }
    result.matches = true;
    result.bound = bound.value_or("");
    return result;
}

std::string renamed_slice(const ParsedTemplate& parsed, Span range, const Renames& renames) {
    std::string text;
    std::uint32_t cursor = range.start;
    const std::vector<Token>& tokens = parsed.tokens;
    for (std::size_t index = 0; index < tokens.size(); ++index) {
        const Token& token = tokens[index];
        if (token.kind != TokenKind::identifier || token.span.start < range.start ||
            token.span.end > range.end) {
            continue;
        }
        const bool after_dot = index > 0 && tokens[index - 1].kind == TokenKind::dot;
        const bool before_colon =
            index + 1 < tokens.size() && tokens[index + 1].kind == TokenKind::colon;
        if (after_dot || before_colon) {
            continue;
        }
        const auto found = renames.find(std::string(parsed.source.slice(token.span)));
        if (found == renames.end()) {
            continue;
        }
        text += parsed.source.slice(Span{cursor, token.span.start});
        text += found->second;
        cursor = token.span.end;
    }
    text += parsed.source.slice(Span{cursor, range.end});
    return text;
}

}  // namespace azri::skeleton_detail
