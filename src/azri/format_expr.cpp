// Expression and type printing for the canonical layout (reference §1.8 L8).

#include <cstddef>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "azri/format.hpp"

namespace azri::format_detail {

namespace {

class ExprPrinter {
public:
    explicit ExprPrinter(const SourceFile& file) : file_(file) {}

    std::string print(const ast::Expr& expr) const {
        return std::visit([&](const auto& node) { return print_node(expr, node); }, expr.node);
    }

private:
    std::string sub(const ast::ExprPtr& expr) const { return expr ? print(*expr) : std::string(); }

    std::string literal(const ast::Expr& expr) const {
        return std::string(file_.slice(expr.span));
    }

    std::string args(const std::vector<ast::Arg>& list) const {
        std::string out = "(";
        for (std::size_t i = 0; i < list.size(); ++i) {
            if (i > 0) {
                out += ", ";
            }
            if (list[i].name) {
                out += list[i].name->name;
                out += ": ";
            }
            out += sub(list[i].value);
        }
        out += ')';
        return out;
    }

    std::string print_node(const ast::Expr& expr, const ast::IntLiteral&) const {
        return literal(expr);
    }
    std::string print_node(const ast::Expr& expr, const ast::FloatLiteral&) const {
        return literal(expr);
    }
    std::string print_node(const ast::Expr& expr, const ast::StringLiteral&) const {
        return literal(expr);
    }
    std::string print_node(const ast::Expr&, const ast::BoolLiteral& node) const {
        return node.value ? "true" : "false";
    }
    std::string print_node(const ast::Expr&, const ast::UnitLiteral&) const { return "()"; }
    std::string print_node(const ast::Expr&, const ast::NameExpr& node) const {
        return node.name.name;
    }
    std::string print_node(const ast::Expr&, const ast::ResultExpr&) const { return "result"; }
    std::string print_node(const ast::Expr&, const ast::HoleExpr&) const { return "hole"; }

    std::string print_node(const ast::Expr&, const ast::CallExpr& node) const {
        return node.callee.name + args(node.args);
    }

    std::string print_node(const ast::Expr&, const ast::VariantExpr& node) const {
        std::string out;
        if (node.enum_type) {
            out += format_type(*node.enum_type);
            out += '.';
        }
        out += node.variant.name;
        if (node.payload) {
            out += '(' + sub(node.payload) + ')';
        }
        return out;
    }

    std::string print_node(const ast::Expr&, const ast::StaticCallExpr& node) const {
        return format_type(node.type) + "." + node.method.name + args(node.args);
    }

    std::string print_node(const ast::Expr&, const ast::StructLiteralExpr& node) const {
        if (node.fields.empty()) {
            return node.type_name.name + " {}";
        }
        std::string out = node.type_name.name + " { ";
        for (std::size_t i = 0; i < node.fields.size(); ++i) {
            if (i > 0) {
                out += ", ";
            }
            out += node.fields[i].name.name + ": " + sub(node.fields[i].value);
        }
        out += " }";
        return out;
    }

    std::string print_node(const ast::Expr&, const ast::ParenExpr& node) const {
        return '(' + sub(node.inner) + ')';
    }

    std::string print_node(const ast::Expr&, const ast::FieldExpr& node) const {
        return sub(node.base) + "." + node.field.name;
    }

    std::string print_node(const ast::Expr&, const ast::MethodCallExpr& node) const {
        return sub(node.receiver) + "." + node.method.name + args(node.args);
    }

    std::string print_node(const ast::Expr&, const ast::IndexExpr& node) const {
        return sub(node.base) + "[" + sub(node.index) + "]";
    }

    // §1.8: a prefix `-` whose operand starts with another prefix `-` gets one
    // parenthesis pair, so the output never contains `--`.
    std::string print_node(const ast::Expr&, const ast::UnaryExpr& node) const {
        const std::string operand = sub(node.operand);
        const std::string op(ast::spelling(node.op));
        if (node.op == ast::UnaryOp::negate && !operand.empty() && operand.front() == '-') {
            return op + "(" + operand + ")";
        }
        return op + operand;
    }

    std::string print_node(const ast::Expr&, const ast::BinaryExpr& node) const {
        return sub(node.lhs) + " " + std::string(ast::spelling(node.op)) + " " + sub(node.rhs);
    }

    std::string print_node(const ast::Expr&, const ast::PlaceOpExpr& node) const {
        return std::string(ast::spelling(node.kind)) + " " + sub(node.operand);
    }

    std::string print_node(const ast::Expr&, const ast::TryExpr& node) const {
        return "try " + sub(node.operand);
    }

    const SourceFile& file_;
};

}  // namespace

std::string format_type(const ast::TypeExpr& type) {
    std::string out = type.name.name;
    if (!type.args.empty()) {
        out += '<';
        for (std::size_t i = 0; i < type.args.size(); ++i) {
            if (i > 0) {
                out += ", ";
            }
            out += format_type(type.args[i]);
        }
        out += '>';
    }
    return out;
}

std::string format_expr(const SourceFile& file, const ast::Expr& expr) {
    return ExprPrinter(file).print(expr);
}

}  // namespace azri::format_detail
