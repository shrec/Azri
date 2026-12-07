#include "azri/ast.hpp"

namespace azri::ast {

bool is_place(const Expr& expr) {
    if (std::holds_alternative<NameExpr>(expr.node)) {
        return true;
    }
    if (const auto* field = std::get_if<FieldExpr>(&expr.node)) {
        return field->base != nullptr && is_place(*field->base);
    }
    if (const auto* index = std::get_if<IndexExpr>(&expr.node)) {
        return index->base != nullptr && is_place(*index->base);
    }
    return false;
}

// Reference §3.1.
OperatorFamily family(BinaryOp op) {
    switch (op) {
    case BinaryOp::mul:
    case BinaryOp::div:
    case BinaryOp::rem:
    case BinaryOp::add:
    case BinaryOp::sub:
        return OperatorFamily::arithmetic;
    case BinaryOp::shl:
    case BinaryOp::shr:
        return OperatorFamily::shift;
    case BinaryOp::bit_and:
    case BinaryOp::bit_xor:
    case BinaryOp::bit_or:
        return OperatorFamily::bitwise;
    case BinaryOp::eq:
    case BinaryOp::ne:
    case BinaryOp::lt:
    case BinaryOp::le:
    case BinaryOp::gt:
    case BinaryOp::ge:
        return OperatorFamily::comparison;
    case BinaryOp::logical_and:
    case BinaryOp::logical_or:
        return OperatorFamily::logic;
    }
    return OperatorFamily::arithmetic;
}

OperatorFamily family(UnaryOp op) {
    switch (op) {
    case UnaryOp::negate:
        return OperatorFamily::arithmetic;
    case UnaryOp::logical_not:
        return OperatorFamily::logic;
    case UnaryOp::bitwise_not:
        return OperatorFamily::bitwise;
    }
    return OperatorFamily::arithmetic;
}

std::string_view spelling(BinaryOp op) {
    switch (op) {
    case BinaryOp::mul: return "*";
    case BinaryOp::div: return "/";
    case BinaryOp::rem: return "%";
    case BinaryOp::add: return "+";
    case BinaryOp::sub: return "-";
    case BinaryOp::shl: return "<<";
    case BinaryOp::shr: return ">>";
    case BinaryOp::bit_and: return "&";
    case BinaryOp::bit_xor: return "^";
    case BinaryOp::bit_or: return "|";
    case BinaryOp::eq: return "==";
    case BinaryOp::ne: return "!=";
    case BinaryOp::lt: return "<";
    case BinaryOp::le: return "<=";
    case BinaryOp::gt: return ">";
    case BinaryOp::ge: return ">=";
    case BinaryOp::logical_and: return "&&";
    case BinaryOp::logical_or: return "||";
    }
    return "";
}

std::string_view spelling(UnaryOp op) {
    switch (op) {
    case UnaryOp::negate: return "-";
    case UnaryOp::logical_not: return "!";
    case UnaryOp::bitwise_not: return "~";
    }
    return "";
}

std::string_view spelling(PlaceOpKind kind) {
    switch (kind) {
    case PlaceOpKind::ref: return "ref";
    case PlaceOpKind::mut: return "mut";
    case PlaceOpKind::move: return "move";
    }
    return "";
}

}  // namespace azri::ast
