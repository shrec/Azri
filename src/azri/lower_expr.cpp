#include <cstdint>
#include <string>
#include <variant>

#include "azri/lower.hpp"
#include "azri/lower_internal.hpp"
#include "azri/wide_int.hpp"

// Values and places (reference §2, §4.4, §6.1, §6.2). A place read by value is
// copied; `ref`/`mut` push its address, and handles dereference one level
// exactly where the TypedProgram says so.
namespace azri::lower_detail {

using ir::Op;

namespace {

Op binary_op(ast::BinaryOp op) {
    switch (op) {
        case ast::BinaryOp::mul: return Op::mul;
        case ast::BinaryOp::div: return Op::div;
        case ast::BinaryOp::rem: return Op::rem;
        case ast::BinaryOp::add: return Op::add;
        case ast::BinaryOp::sub: return Op::sub;
        case ast::BinaryOp::shl: return Op::shl;
        case ast::BinaryOp::shr: return Op::shr;
        case ast::BinaryOp::bit_and: return Op::bit_and;
        case ast::BinaryOp::bit_xor: return Op::bit_xor;
        case ast::BinaryOp::bit_or: return Op::bit_or;
        case ast::BinaryOp::eq: return Op::eq;
        case ast::BinaryOp::ne: return Op::ne;
        case ast::BinaryOp::lt: return Op::lt;
        case ast::BinaryOp::le: return Op::le;
        case ast::BinaryOp::gt: return Op::gt;
        case ast::BinaryOp::ge: return Op::ge;
        case ast::BinaryOp::logical_and: return Op::and_then;
        case ast::BinaryOp::logical_or: return Op::or_else;
    }
    internal_error("an unknown binary operator");
}

Op unary_op(ast::UnaryOp op) {
    switch (op) {
        case ast::UnaryOp::negate: return Op::neg;
        case ast::UnaryOp::logical_not: return Op::logic_not;
        case ast::UnaryOp::bitwise_not: return Op::bit_not;
    }
    internal_error("an unknown unary operator");
}

const FieldAccess& field_access(const TypedProgram& typed, const ast::Expr& expr) {
    const auto found = typed.fields.find(&expr);
    if (found == typed.fields.end()) {
        internal_error("a field access without its checked field");
    }
    return found->second;
}

}  // namespace

void FunctionLowerer::value(const ast::Expr& expr) {
    std::visit([&](const auto& node) { expr_node(node, expr); }, expr.node);
}

// A program with a hole is refused before lowering (AZ-E0111), so a hole here
// is a broken precondition.
void FunctionLowerer::expr_node(const ast::HoleExpr&, const ast::Expr&) {
    internal_error("a hole reached lowering");
}

void FunctionLowerer::address(const ast::Expr& place) {
    if (std::holds_alternative<ast::NameExpr>(place.node)) {
        emit(ir::make_operand(Op::addr_local, local_slot(place)));
        return;
    }
    if (const auto* field = std::get_if<ast::FieldExpr>(&place.node)) {
        const FieldAccess& access = field_access(cx_.typed, place);
        address(*field->base);
        if (access.derefs || access.referent) {
            emit(ir::make(Op::deref));
        }
        if (!access.referent) {
            emit(ir::make_operand(Op::addr_field, access.index));
        }
        return;
    }
    if (const auto* index = std::get_if<ast::IndexExpr>(&place.node)) {
        address(*index->base);
        if (cx_.typed.index_derefs.contains(&place)) {
            emit(ir::make(Op::deref));
        }
        value(*index->index);
        emit(ir::make(Op::addr_index, place.span));
        return;
    }
    internal_error("the address of an expression that is not a place");
}

bool FunctionLowerer::base(const ast::Expr& expr, bool derefs, bool need_address) {
    if (cx_.typed.byte_indexes.contains(&expr)) {  // STD-2: a byte is read, never addressed
        value(expr);
        if (need_address) {
            spill(expr);
            return true;
        }
        return false;
    }
    if (ast::is_place(expr)) {
        address(expr);
        if (derefs) {
            emit(ir::make(Op::deref));
        }
        return true;
    }
    value(expr);
    if (derefs) {
        // A Ref or Mut value already is the referent's address; an Own or
        // Shared temporary needs a slot to dereference.
        if (!is_reference(cx_.type_of(expr))) {
            spill(expr);
            emit(ir::make(Op::deref));
        }
        return true;
    }
    if (need_address) {
        spill(expr);
        return true;
    }
    return false;
}

void FunctionLowerer::spill(const ast::Expr& expr) {
    const std::uint32_t slot = hidden("temporary", cx_.ir_type(cx_.type_of(expr)));
    emit(ir::make_operand(Op::store_local, slot));
    emit(ir::make_operand(Op::addr_local, slot));
}

// An INT or FLOAT literal, or a negative INT constant (§1.4). An Int256 or UInt256
// constant goes into the ir as its decimal text, exact in a compiled image; the VM
// builds its cell once, when it decodes the function (vm_wide.cpp bind_wide_constants).
void FunctionLowerer::constant(const ast::Expr& expr) {
    const auto found = cx_.typed.constants.find(&expr);
    if (found == cx_.typed.constants.end()) {
        internal_error("a numeric literal without its constant (check_types needs the SourceFile)");
    }
    const Constant& known = found->second;
    const ir::Num num = num_of(cx_.type_of(expr));
    switch (num) {
        case ir::Num::int32:
        case ir::Num::int64:
            emit(ir::push_int(num, static_cast<std::int64_t>(known.bits)));
            return;
        case ir::Num::uint64:
            emit(ir::push_uint(known.bits));
            return;
        case ir::Num::int256: {
            const wide::Int256 value{{known.wide[0], known.wide[1], known.wide[2], known.wide[3]}};
            emit(ir::push_wide(num, std::string(wide::to_string(value).view())));
            return;
        }
        case ir::Num::uint256: {
            const wide::UInt256 value{{known.wide[0], known.wide[1], known.wide[2], known.wide[3]}};
            emit(ir::push_wide(num, std::string(wide::to_string(value).view())));
            return;
        }
        case ir::Num::float64:
            emit(ir::push_float(known.real));
            return;
    }
}

void FunctionLowerer::expr_node(const ast::IntLiteral&, const ast::Expr& expr) {
    constant(expr);
}

void FunctionLowerer::expr_node(const ast::FloatLiteral&, const ast::Expr& expr) {
    constant(expr);
}

void FunctionLowerer::expr_node(const ast::StringLiteral&, const ast::Expr& expr) {
    emit(ir::push_string(decode_string_literal(cx_.source.slice(expr.span))));
}

void FunctionLowerer::expr_node(const ast::BoolLiteral& node, const ast::Expr&) {
    emit(ir::push_bool(node.value));
}

void FunctionLowerer::expr_node(const ast::UnitLiteral&, const ast::Expr&) {
    emit(ir::make(Op::push_unit));
}

void FunctionLowerer::expr_node(const ast::NameExpr&, const ast::Expr& expr) {
    emit(ir::make_operand(Op::load_local, local_slot(expr)));
}

void FunctionLowerer::expr_node(const ast::ResultExpr&, const ast::Expr&) {
    emit(ir::make_operand(Op::load_local, result_slot()));
}

void FunctionLowerer::expr_node(const ast::VariantExpr& node, const ast::Expr& expr) {
    const VariantBinding* binding = cx_.resolved.variant(expr);
    if (binding == nullptr) {
        internal_error("a variant without a resolved declaration");
    }
    if (node.payload) {
        value(*node.payload);
    }
    emit(ir::make_variant(variant_tag(*binding), node.payload != nullptr));
}

// Fields are written in declaration order (AZ-E0109) and evaluated so.
void FunctionLowerer::expr_node(const ast::StructLiteralExpr& node, const ast::Expr&) {
    for (const ast::FieldInit& field : node.fields) {
        value(*field.value);
    }
    emit(ir::make_operand(Op::make_struct, static_cast<std::uint32_t>(node.fields.size())));
}

void FunctionLowerer::expr_node(const ast::ParenExpr& node, const ast::Expr&) {
    value(*node.inner);
}

void FunctionLowerer::expr_node(const ast::FieldExpr& node, const ast::Expr& expr) {
    if (ast::is_place(expr)) {
        address(expr);
        emit(ir::make(Op::load));
        return;
    }
    const FieldAccess& access = field_access(cx_.typed, expr);
    base(*node.base, access.derefs || access.referent, access.referent);
    if (access.referent) {
        emit(ir::make(Op::load));  // `.value`: the referent itself (§4.4)
        return;
    }
    emit(ir::make_operand(Op::get_field, access.index));
}

void FunctionLowerer::expr_node(const ast::IndexExpr& node, const ast::Expr& expr) {
    if (cx_.typed.byte_indexes.contains(&expr)) {
        // STD-2: `b[i]` of a Bytes reads the byte (AZ-P0003 out of range); no address.
        base(*node.base, cx_.typed.index_derefs.contains(&expr), false);
        value(*node.index);
        emit(ir::make_builtin(ir::Builtin::string_byte_at, expr.span));
        return;
    }
    if (ast::is_place(expr)) {
        address(expr);
        emit(ir::make(Op::load));
        return;
    }
    base(*node.base, cx_.typed.index_derefs.contains(&expr), false);
    value(*node.index);
    emit(ir::make(Op::get_index, expr.span));
}

void FunctionLowerer::expr_node(const ast::UnaryExpr& node, const ast::Expr& expr) {
    if (cx_.typed.constants.contains(&expr)) {
        constant(expr);  // `-` and a bare INT literal: one constant
        return;
    }
    value(*node.operand);
    emit(ir::make(unary_op(node.op), expr.span));
}

// Operands left to right; `&&` and `||` short-circuit (§6.1).
void FunctionLowerer::expr_node(const ast::BinaryExpr& node, const ast::Expr& expr) {
    const Op op = binary_op(node.op);
    value(*node.lhs);
    if (op == Op::and_then || op == Op::or_else) {
        const std::uint32_t skip = emit(ir::make(op));
        value(*node.rhs);
        patch(skip, next());
        return;
    }
    value(*node.rhs);
    emit(ir::make(op, expr.span));
}

// `move x` takes the whole local; `ref`/`mut` push the place's address, and on
// a Ref or Mut variable reborrow the address it holds (§5.6).
void FunctionLowerer::expr_node(const ast::PlaceOpExpr& node, const ast::Expr&) {
    if (node.kind == ast::PlaceOpKind::move) {
        emit(ir::make_operand(Op::move_local, local_slot(*node.operand)));
        return;
    }
    if (is_reference(cx_.type_of(*node.operand))) {
        value(*node.operand);
        return;
    }
    address(*node.operand);
}

}  // namespace azri::lower_detail
