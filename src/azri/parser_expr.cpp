// Expressions (reference §2) and the operator-chain rules of §3.

#include <algorithm>
#include <utility>

#include "azri/parser_internal.hpp"

namespace azri::parser_detail {

namespace {

using ast::BinaryOp;
using ast::OperatorFamily;

template <typename Node>
ast::ExprPtr make_expr(Span span, Node node) {
    auto expr = std::make_unique<ast::Expr>();
    expr->span = span;
    expr->node = std::move(node);
    return expr;
}

ast::ExprPtr make_unary(ast::UnaryOp op, Span op_span, ast::ExprPtr operand) {
    const Span span{op_span.start, operand->span.end};
    return make_expr(span, ast::UnaryExpr{op, op_span, std::move(operand)});
}

std::optional<BinaryOp> binary_op(TokenKind kind) {
    switch (kind) {
    case TokenKind::star: return BinaryOp::mul;
    case TokenKind::slash: return BinaryOp::div;
    case TokenKind::percent: return BinaryOp::rem;
    case TokenKind::plus: return BinaryOp::add;
    case TokenKind::minus: return BinaryOp::sub;
    case TokenKind::shl: return BinaryOp::shl;
    case TokenKind::shr: return BinaryOp::shr;
    case TokenKind::amp: return BinaryOp::bit_and;
    case TokenKind::caret: return BinaryOp::bit_xor;
    case TokenKind::pipe: return BinaryOp::bit_or;
    case TokenKind::eq_eq: return BinaryOp::eq;
    case TokenKind::bang_eq: return BinaryOp::ne;
    case TokenKind::lt: return BinaryOp::lt;
    case TokenKind::le: return BinaryOp::le;
    case TokenKind::gt: return BinaryOp::gt;
    case TokenKind::ge: return BinaryOp::ge;
    case TokenKind::amp_amp: return BinaryOp::logical_and;
    case TokenKind::pipe_pipe: return BinaryOp::logical_or;
    default: return std::nullopt;
    }
}

// §3.3 fix construction order, tightest first: multiplicative, additive,
// shift, `&`, `^`, `|`, comparison, `&&`, `||` (prefix binds tighter still).
int binding_level(BinaryOp op) {
    switch (ast::family(op)) {
    case OperatorFamily::arithmetic:
        return op == BinaryOp::add || op == BinaryOp::sub ? 2 : 1;
    case OperatorFamily::shift:
        return 3;
    case OperatorFamily::bitwise:
        return op == BinaryOp::bit_and ? 4 : (op == BinaryOp::bit_xor ? 5 : 6);
    case OperatorFamily::comparison:
        return 7;
    case OperatorFamily::logic:
        return op == BinaryOp::logical_and ? 8 : 9;
    }
    return 9;
}

bool is_multiplicative(BinaryOp op) {
    return binding_level(op) == 1;
}

// Whether `child`, written without parentheses as the left operand of
// `parent`, is rejected by §3.2 (the tree is left-associative, so a binary
// child of equal or tighter level is always the left one).
bool rejected_under(BinaryOp child, BinaryOp parent) {
    const OperatorFamily family = ast::family(parent);
    if (ast::family(child) != family) {
        return true;
    }
    switch (family) {
    case OperatorFamily::arithmetic:
        return is_multiplicative(parent) && (child == BinaryOp::div || child == BinaryOp::rem);
    case OperatorFamily::shift:
    case OperatorFamily::comparison:
        return true;
    case OperatorFamily::bitwise:
    case OperatorFamily::logic:
        return child != parent;
    }
    return true;
}

// §3.2 rule 7: an operand prefixed by `!` or `~` under another family's
// binary operator. Unary `-` is exempt.
bool prefix_rejected(const ast::Expr& operand, OperatorFamily family) {
    const ast::Expr* expr = &operand;
    while (const auto* unary = std::get_if<ast::UnaryExpr>(&expr->node)) {
        if (unary->op != ast::UnaryOp::negate && ast::family(unary->op) != family) {
            return true;
        }
        expr = unary->operand.get();
    }
    return false;
}

// The one code of a chain (§3.2, §3.3); when several hold, the lowest wins
// (§2). Empty when the chain is accepted.
std::string_view chain_code(const std::vector<ast::ExprPtr>& operands, const std::vector<ChainOp>& ops) {
    const OperatorFamily family = ast::family(ops.front().op);
    for (const ChainOp& op : ops) {
        if (ast::family(op.op) != family) {
            return "AZ-E0401";
        }
    }
    bool after_divide = false;
    for (const ChainOp& op : ops) {
        if (family == OperatorFamily::arithmetic) {
            if (!is_multiplicative(op.op)) {
                after_divide = false;
                continue;
            }
            if (after_divide) {
                return "AZ-E0402";
            }
            after_divide = op.op == BinaryOp::div || op.op == BinaryOp::rem;
        } else if (family == OperatorFamily::shift || family == OperatorFamily::comparison) {
            if (ops.size() > 1) {
                return "AZ-E0403";
            }
        } else if (op.op != ops.front().op) {
            return "AZ-E0404";
        }
    }
    for (const ast::ExprPtr& operand : operands) {
        if (prefix_rejected(*operand, family)) {
            return "AZ-E0405";
        }
    }
    return {};
}

std::string chain_message(std::string_view code) {
    if (code == "AZ-E0401") {
        return "operators of different families mixed without parentheses";
    }
    if (code == "AZ-E0402") {
        return "`*`, `/` or `%` after `/` or `%` without parentheses";
    }
    if (code == "AZ-E0403") {
        return "chained comparison or shift operators";
    }
    if (code == "AZ-E0404") {
        return "different bitwise or logic operators mixed";
    }
    return "`!` or `~` operand inside another family's operator";
}

struct Insertion {
    std::uint32_t offset = 0;
    char paren = '(';
};

// Records the parentheses `child` needs as a direct operand of `parent`.
void mark_child(const ast::Expr& child, BinaryOp parent, std::vector<Insertion>& insertions) {
    bool wrap = false;
    if (const auto* binary = std::get_if<ast::BinaryExpr>(&child.node)) {
        wrap = rejected_under(binary->op, parent);
    } else {
        wrap = prefix_rejected(child, ast::family(parent));
    }
    if (wrap) {
        insertions.push_back(Insertion{child.span.start, '('});
        insertions.push_back(Insertion{child.span.end, ')'});
    }
}

// Builds the chain by the conventional binding order, left-associative, with an
// operator stack (no recursion, so a long chain cannot exhaust the stack).
// Operands of a chain are never BinaryExpr nodes, so every BinaryExpr child
// seen here was built from this chain.
ast::ExprPtr build_tree(std::vector<ast::ExprPtr> operands, const std::vector<ChainOp>& ops,
                        std::vector<Insertion>& insertions) {
    std::vector<ast::ExprPtr> output;
    std::vector<ChainOp> pending;
    auto reduce = [&] {
        const ChainOp op = pending.back();
        pending.pop_back();
        ast::ExprPtr rhs = std::move(output.back());
        output.pop_back();
        ast::ExprPtr lhs = std::move(output.back());
        output.pop_back();
        mark_child(*lhs, op.op, insertions);
        mark_child(*rhs, op.op, insertions);
        const Span span{lhs->span.start, rhs->span.end};
        output.push_back(make_expr(span, ast::BinaryExpr{op.op, op.span, std::move(lhs), std::move(rhs)}));
    };
    output.push_back(std::move(operands.front()));
    for (std::size_t i = 0; i < ops.size(); ++i) {
        while (!pending.empty() && binding_level(pending.back().op) <= binding_level(ops[i].op)) {
            reduce();
        }
        pending.push_back(ops[i]);
        output.push_back(std::move(operands[i + 1]));
    }
    while (!pending.empty()) {
        reduce();
    }
    return std::move(output.back());
}

Fix parenthesize_fix(std::vector<Insertion> insertions) {
    std::stable_sort(insertions.begin(), insertions.end(), [](const Insertion& a, const Insertion& b) {
        if (a.offset != b.offset) {
            return a.offset < b.offset;
        }
        return a.paren == ')' && b.paren == '(';
    });
    Fix fix;
    fix.title = "add parentheses";
    for (const Insertion& insertion : insertions) {
        if (!fix.edits.empty() && fix.edits.back().span.start == insertion.offset) {
            fix.edits.back().replacement += insertion.paren;
        } else {
            fix.edits.push_back(
                TextEdit{Span{insertion.offset, insertion.offset}, std::string(1, insertion.paren)});
        }
    }
    return fix;
}

bool is_place_op_keyword(TokenKind kind) {
    return kind == TokenKind::kw_ref || kind == TokenKind::kw_mut || kind == TokenKind::kw_move;
}

// Whether a chain operand is a `try`, possibly under prefix or place
// operators. Every such operand already reported AZ-E0105.
bool reported_try(const ast::Expr& operand) {
    const ast::Expr* expr = &operand;
    while (true) {
        if (std::holds_alternative<ast::TryExpr>(expr->node)) {
            return true;
        }
        if (const auto* unary = std::get_if<ast::UnaryExpr>(&expr->node)) {
            expr = unary->operand.get();
        } else if (const auto* place = std::get_if<ast::PlaceOpExpr>(&expr->node)) {
            expr = place->operand.get();
        } else {
            return false;
        }
    }
}

// Whether two comparison operators share one comparison run: only `&&` and
// `||` bind looser than comparison and so separate runs (§3.3).
bool has_chained_comparison(const std::vector<ChainOp>& ops) {
    bool seen = false;
    for (const ChainOp& op : ops) {
        const OperatorFamily family = ast::family(op.op);
        if (family == OperatorFamily::comparison) {
            if (seen) {
                return true;
            }
            seen = true;
        } else if (family == OperatorFamily::logic) {
            seen = false;
        }
    }
    return false;
}

}  // namespace

// `value = expr | "try" postfix`. A `try` followed by a binary operator is an
// operand, not the whole value: AZ-E0105.
ast::ExprPtr Parser::parse_value() {
    if (!at(TokenKind::kw_try)) {
        return parse_expr();
    }
    ast::ExprPtr expr = parse_try(true);
    if (binary_op(kind()) || at(TokenKind::minus_minus)) {
        report("AZ-E0105", "`try` outside the allowed positions", expr->span);
        return parse_chain(std::move(expr));
    }
    return expr;
}

ast::ExprPtr Parser::parse_expr() {
    return parse_chain(parse_operand());
}

// `expr = operand { binop operand }`; the structure comes from finish_chain.
ast::ExprPtr Parser::parse_chain(ast::ExprPtr first) {
    std::vector<ast::ExprPtr> operands;
    std::vector<ChainOp> ops;
    operands.push_back(std::move(first));
    while (true) {
        if (const std::optional<BinaryOp> op = binary_op(kind())) {
            const Span span = advance().span;
            operands.push_back(parse_operand());
            ops.push_back(ChainOp{*op, span});
            continue;
        }
        if (!at(TokenKind::minus_minus)) {
            break;
        }
        // §1.6: `a--b` reads as `a - -b` after its AZ-E0101.
        const Token token = peek();
        report_minus_minus(token);
        advance();
        if (!starts_operand_unit(0)) {
            break;
        }
        ops.push_back(ChainOp{BinaryOp::sub, Span{token.span.start, token.span.start + 1}});
        operands.push_back(make_unary(ast::UnaryOp::negate, Span{token.span.start + 1, token.span.end},
                                      parse_operand()));
    }
    return finish_chain(std::move(operands), std::move(ops));
}

ast::ExprPtr Parser::finish_chain(std::vector<ast::ExprPtr> operands, std::vector<ChainOp> ops) {
    if (ops.empty()) {
        return std::move(operands.front());
    }
    const Span span{operands.front()->span.start, operands.back()->span.end};
    // A `try` operand already reported AZ-E0105, the lower code, so the chain
    // reports nothing more (§2: exactly one code per expression).
    const bool try_reported = std::any_of(operands.begin(), operands.end(), [](const ast::ExprPtr& operand) {
        return reported_try(*operand);
    });
    const std::string_view code = try_reported ? std::string_view{} : chain_code(operands, ops);
    std::vector<Insertion> insertions;
    ast::ExprPtr tree = build_tree(std::move(operands), ops, insertions);
    if (!code.empty()) {
        // Parenthesizing a chained comparison does not give its meaning, so no
        // chain code offers a fix then (§7.2).
        std::optional<Fix> fix;
        if (!has_chained_comparison(ops)) {
            fix = parenthesize_fix(std::move(insertions));
        }
        report(code, chain_message(code), span, std::move(fix));
    }
    return tree;
}

// `operand = { "-" | "!" | "~" } postfix | ( "ref" | "mut" | "move" ) place`.
// Prefix operators apply after the whole postfix chain (§3.2 rule 6).
ast::ExprPtr Parser::parse_operand() {
    if (is_place_op_keyword(kind())) {
        return parse_place_op();
    }
    if (at(TokenKind::kw_try)) {
        return parse_try(false);
    }
    std::vector<std::pair<ast::UnaryOp, Span>> prefixes;
    while (true) {
        const Token token = peek();
        if (token.kind == TokenKind::minus) {
            prefixes.emplace_back(ast::UnaryOp::negate, token.span);
        } else if (token.kind == TokenKind::bang) {
            prefixes.emplace_back(ast::UnaryOp::logical_not, token.span);
        } else if (token.kind == TokenKind::tilde) {
            prefixes.emplace_back(ast::UnaryOp::bitwise_not, token.span);
        } else if (token.kind == TokenKind::minus_minus) {
            report_minus_minus(token);
            if (!starts_operand_unit(1)) {
                advance();
                fail_silently();
            }
            const std::uint32_t start = token.span.start;
            prefixes.emplace_back(ast::UnaryOp::negate, Span{start, start + 1});
            prefixes.emplace_back(ast::UnaryOp::negate, Span{start + 1, start + 2});
        } else {
            break;
        }
        advance();
    }
    ast::ExprPtr operand = !prefixes.empty() && at(TokenKind::kw_try) ? parse_try(false) : parse_postfix();
    for (auto it = prefixes.rbegin(); it != prefixes.rend(); ++it) {
        operand = make_unary(it->first, it->second, std::move(operand));
    }
    return operand;
}

// `( "ref" | "mut" | "move" ) place`; any other operand is AZ-E0611.
ast::ExprPtr Parser::parse_place_op() {
    const Token keyword = advance();
    const ast::PlaceOpKind op_kind = keyword.kind == TokenKind::kw_ref   ? ast::PlaceOpKind::ref
                                     : keyword.kind == TokenKind::kw_mut ? ast::PlaceOpKind::mut
                                                                         : ast::PlaceOpKind::move;
    const TokenKind next = kind();
    const bool prefixed = next == TokenKind::minus || next == TokenKind::bang || next == TokenKind::tilde ||
                          next == TokenKind::minus_minus || next == TokenKind::kw_try ||
                          is_place_op_keyword(next);
    ast::ExprPtr operand = prefixed ? parse_operand() : parse_postfix();
    const Span span = span_from(keyword.span.start);
    // A `try` operand already has AZ-E0105, the lower code (§2).
    if (!ast::is_place(*operand) && !std::holds_alternative<ast::TryExpr>(operand->node)) {
        report("AZ-E0611",
               "`" + std::string(ast::spelling(op_kind)) +
                   "` applied to a non-place; expected a variable, field or index",
               span);
    }
    return make_expr(span, ast::PlaceOpExpr{op_kind, keyword.span, std::move(operand)});
}

// `"try" postfix`; `allowed` is true only for the whole value of §2.
ast::ExprPtr Parser::parse_try(bool allowed) {
    const Token keyword = advance();
    ast::ExprPtr operand = parse_postfix();
    const Span span = span_from(keyword.span.start);
    if (!allowed) {
        report("AZ-E0105", "`try` outside the allowed positions", span);
    }
    return make_expr(span, ast::TryExpr{std::move(operand)});
}

// `postfix = primary { "." ValueName [ args ] | "[" expr "]" }`.
ast::ExprPtr Parser::parse_postfix() {
    const std::uint32_t start = start_offset();
    ast::ExprPtr expr = parse_primary();
    while (true) {
        if (accept(TokenKind::dot)) {
            ast::Identifier name = expect_name("a field or method name");
            if (at(TokenKind::lparen)) {
                std::vector<ast::Arg> args = parse_args();
                expr = make_expr(span_from(start),
                                 ast::MethodCallExpr{std::move(expr), std::move(name), std::move(args)});
            } else {
                expr = make_expr(span_from(start), ast::FieldExpr{std::move(expr), std::move(name)});
            }
        } else if (accept(TokenKind::lbracket)) {
            const FlagScope scope(no_struct_literal_, false);
            ast::ExprPtr index = parse_expr();
            expect(TokenKind::rbracket, "`]`");
            expr = make_expr(span_from(start), ast::IndexExpr{std::move(expr), std::move(index)});
        } else {
            return expr;
        }
    }
}

ast::ExprPtr Parser::parse_primary() {
    const Token token = peek();
    const std::uint32_t start = token.span.start;
    switch (token.kind) {
    case TokenKind::int_literal:
        advance();
        return make_expr(token.span, ast::IntLiteral{});
    case TokenKind::float_literal:
        advance();
        return make_expr(token.span, ast::FloatLiteral{});
    case TokenKind::string_literal:
        advance();
        return make_expr(token.span, ast::StringLiteral{});
    case TokenKind::kw_true:
    case TokenKind::kw_false:
        advance();
        return make_expr(token.span, ast::BoolLiteral{token.kind == TokenKind::kw_true});
    case TokenKind::kw_hole:
        advance();
        // §5.2: a contract is a runtime check, never a task to fill in.
        if (in_contract_) {
            report("AZ-E0112", "`hole` in a `requires:` or `ensures:` clause", token.span);
        }
        return make_expr(token.span, ast::HoleExpr{});
    case TokenKind::lparen: {
        advance();
        if (accept(TokenKind::rparen)) {
            return make_expr(span_from(start), ast::UnitLiteral{});
        }
        const FlagScope scope(no_struct_literal_, false);
        ast::ExprPtr inner = parse_expr();
        expect(TokenKind::rparen, "`)`");
        return make_expr(span_from(start), ast::ParenExpr{std::move(inner)});
    }
    default:
        // An IDENT, a reserved word or a contextual word (§1.3) is a name here.
        if (is_name_token(token.kind)) {
            // §1.3: in a `requires:` or `ensures:` expression `result` is the return value.
            if (in_contract_ && kind(1) != TokenKind::lparen && text(token.span) == "result") {
                advance();
                return make_expr(token.span, ast::ResultExpr{});
            }
            return starts_with_capital(text(token.span)) ? parse_type_led(start) : parse_value_led(start);
        }
        // DIAG-1: a keyword where an expression starts is most often a word used as a name.
        if (is_keyword(token.kind)) {
            report_unexpected(token, "an expression; `" + std::string(text(token.span)) +
                                         "` is a keyword, not a name");
            fail_silently();
        }
        fail_unexpected("an expression");
    }
}

// `ValueName [ args ]`: a variable, a converter reference or a call.
ast::ExprPtr Parser::parse_value_led(std::uint32_t start) {
    ast::Identifier name = expect_name("an expression");
    if (!at(TokenKind::lparen)) {
        return make_expr(span_from(start), ast::NameExpr{std::move(name)});
    }
    std::vector<ast::Arg> args = parse_args();
    return make_expr(span_from(start), ast::CallExpr{std::move(name), std::move(args)});
}

// The primaries that start with a TypeName: `type_ref "." TypeName [ "(" expr
// ")" ]`, `type_ref "." ValueName args`, `Some(e)`/`Ok(e)`/`Error(e)`/`None`
// (and unqualified user variants, AZ-E0205 later), and struct literals. In
// expression position `TypeName <` always opens type arguments. `Module.name`
// of a used module (M1) is one qualified value name: a call or a converter
// reference; `Module.Type` is a qualified type_ref (parse_type).
ast::ExprPtr Parser::parse_type_led(std::uint32_t start) {
    auto payload = [this] {
        advance();
        const FlagScope scope(no_struct_literal_, false);
        ast::ExprPtr inner = parse_expr();
        expect(TokenKind::rparen, "`)`");
        return inner;
    };
    if (at_qualified(0, false)) {
        ast::Identifier name = take_qualified();
        if (!at(TokenKind::lparen)) {
            return make_expr(span_from(start), ast::NameExpr{std::move(name)});
        }
        std::vector<ast::Arg> args = parse_args();
        return make_expr(span_from(start), ast::CallExpr{std::move(name), std::move(args)});
    }
    ast::TypeExpr type = parse_type();
    if (accept(TokenKind::dot)) {
        ast::Identifier member = expect_name("a variant or function name");
        if (starts_with_capital(member.name)) {
            ast::VariantExpr variant;
            variant.enum_type = std::move(type);
            variant.variant = std::move(member);
            if (at(TokenKind::lparen)) {
                variant.payload = payload();
            }
            return make_expr(span_from(start), std::move(variant));
        }
        if (!at(TokenKind::lparen)) {
            fail_unexpected("`(`");
        }
        std::vector<ast::Arg> args = parse_args();
        return make_expr(span_from(start),
                         ast::StaticCallExpr{std::move(type), std::move(member), std::move(args)});
    }
    if (!type.args.empty()) {
        fail_unexpected("`.`");
    }
    if (at(TokenKind::lbrace) && !no_struct_literal_) {
        return parse_struct_literal(std::move(type.name), start);
    }
    ast::VariantExpr variant;
    variant.variant = std::move(type.name);
    if (at(TokenKind::lparen)) {
        variant.payload = payload();
    }
    return make_expr(span_from(start), std::move(variant));
}

ast::ExprPtr Parser::parse_struct_literal(ast::Identifier type_name, std::uint32_t start) {
    advance();
    const FlagScope scope(no_struct_literal_, false);
    ast::StructLiteralExpr literal;
    literal.type_name = std::move(type_name);
    if (!at(TokenKind::rbrace)) {
        do {
            ast::FieldInit field;
            const std::uint32_t field_start = start_offset();
            field.name = expect_name("a field name");
            expect(TokenKind::colon, "`:`");
            field.value = parse_expr();
            field.span = span_from(field_start);
            literal.fields.push_back(std::move(field));
        } while (accept(TokenKind::comma));
    }
    expect(TokenKind::rbrace, "`,` or `}`");
    return make_expr(span_from(start), std::move(literal));
}

// `args = "(" [ arg { "," arg } ] ")"`, `arg = [ ValueName ":" ] expr`.
std::vector<ast::Arg> Parser::parse_args() {
    expect(TokenKind::lparen, "`(`");
    const FlagScope scope(no_struct_literal_, false);
    std::vector<ast::Arg> args;
    if (!at(TokenKind::rparen)) {
        do {
            ast::Arg arg;
            const std::uint32_t start = start_offset();
            if ((at_name() || is_keyword(kind())) && kind(1) == TokenKind::colon) {
                arg.name = expect_name("an argument name");
                advance();
            }
            arg.value = parse_expr();
            arg.span = span_from(start);
            args.push_back(std::move(arg));
        } while (accept(TokenKind::comma));
    }
    expect(TokenKind::rparen, "`,` or `)`");
    return args;
}

// One `{ "-" | "!" | "~" } postfix` unit can start at token `ahead` (§1.6).
bool Parser::starts_operand_unit(std::size_t ahead) const {
    switch (kind(ahead)) {
    case TokenKind::minus:
    case TokenKind::bang:
    case TokenKind::tilde:
    case TokenKind::minus_minus:
    case TokenKind::int_literal:
    case TokenKind::float_literal:
    case TokenKind::string_literal:
    case TokenKind::kw_true:
    case TokenKind::kw_false:
    case TokenKind::kw_hole:
    case TokenKind::lparen:
        return true;
    default:
        return is_name_token(kind(ahead));
    }
}

// §1.6: `--` is AZ-E0101. When an operand follows, the fix replaces the token
// with `- -`; otherwise there is no fix. A space is added before it when it
// directly follows an operand and after it when a `-` follows, so the result
// never lexes as `--` again: `a--b` becomes `a - -b`, `---x` becomes `- - -x`.
void Parser::report_minus_minus(const Token& token) {
    std::optional<Fix> fix;
    if (starts_operand_unit(1)) {
        const std::string_view source = file_.text();
        const std::uint32_t start = token.span.start;
        const std::uint32_t end = token.span.end;
        const char before = start > 0 ? source[start - 1] : ' ';
        const bool after_operand = (before >= 'a' && before <= 'z') || (before >= 'A' && before <= 'Z') ||
                                   (before >= '0' && before <= '9') || before == '_' || before == ')' ||
                                   before == ']' || before == '"';
        const bool minus_follows = end < source.size() && source[end] == '-';
        std::string replacement = after_operand ? " - -" : "- -";
        if (minus_follows) {
            replacement += ' ';
        }
        fix = Fix{"replace `--` with `- -`", {TextEdit{token.span, std::move(replacement)}}};
    }
    report_unexpected(token, "`-` (`--` is not an operator)", std::move(fix));
}

}  // namespace azri::parser_detail
