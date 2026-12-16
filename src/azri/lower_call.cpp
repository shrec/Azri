#include <cstdint>
#include <utility>
#include <vector>

#include "azri/lower_internal.hpp"

// Calls (reference §6.1: arguments in written order, which the checker made
// the declaration order; the receiver before its arguments), the built-ins of
// §4.6, `try` and `map_error` (§5.2).
namespace azri::lower_detail {

using ir::Builtin;
using ir::Op;

namespace {

// The STD-1 built-ins (reference §4.6): Float64 math and formatting, code points, the
// process and io.fs ones. Each needs nothing beyond its operands.
Builtin stdlib_builtin(BuiltinOp op) {
    switch (op) {
        case BuiltinOp::float_sqrt: return Builtin::float_sqrt;
        case BuiltinOp::float_floor: return Builtin::float_floor;
        case BuiltinOp::float_ceil: return Builtin::float_ceil;
        case BuiltinOp::float_trunc: return Builtin::float_trunc;
        case BuiltinOp::float_round: return Builtin::float_round;
        case BuiltinOp::float_abs: return Builtin::float_abs;
        case BuiltinOp::float_exp: return Builtin::float_exp;
        case BuiltinOp::float_ln: return Builtin::float_ln;
        case BuiltinOp::float_log10: return Builtin::float_log10;
        case BuiltinOp::float_log2: return Builtin::float_log2;
        case BuiltinOp::float_sin: return Builtin::float_sin;
        case BuiltinOp::float_cos: return Builtin::float_cos;
        case BuiltinOp::float_tan: return Builtin::float_tan;
        case BuiltinOp::float_asin: return Builtin::float_asin;
        case BuiltinOp::float_acos: return Builtin::float_acos;
        case BuiltinOp::float_atan: return Builtin::float_atan;
        case BuiltinOp::float_pow: return Builtin::float_pow;
        case BuiltinOp::float_atan2: return Builtin::float_atan2;
        case BuiltinOp::float_rem: return Builtin::float_rem;
        case BuiltinOp::float_is_nan: return Builtin::float_is_nan;
        case BuiltinOp::float_is_infinite: return Builtin::float_is_infinite;
        case BuiltinOp::float_is_finite: return Builtin::float_is_finite;
        case BuiltinOp::float_to_string_fixed: return Builtin::float_to_string_fixed;
        case BuiltinOp::float_to_string_exponent: return Builtin::float_to_string_exponent;
        case BuiltinOp::float_to_string_general: return Builtin::float_to_string_general;
        case BuiltinOp::float_to_bits: return Builtin::float_to_bits;  // STD-4
        case BuiltinOp::float_from_bits: return Builtin::float_from_bits;
        case BuiltinOp::from_code_point: return Builtin::from_code_point;
        case BuiltinOp::string_code_points: return Builtin::string_code_points;
        case BuiltinOp::env_var: return Builtin::env_var;
        case BuiltinOp::now_unix_millis: return Builtin::now_unix_millis;
        case BuiltinOp::monotonic_nanos: return Builtin::monotonic_nanos;
        case BuiltinOp::file_exists: return Builtin::file_exists;
        case BuiltinOp::remove_file: return Builtin::remove_file;
        case BuiltinOp::rename_file: return Builtin::rename_file;
        case BuiltinOp::append_text_file: return Builtin::append_text_file;
        case BuiltinOp::create_dir: return Builtin::create_dir;
        case BuiltinOp::list_dir: return Builtin::list_dir;
        // STD-2. `s.to_bytes()` is a copy of s's cell; the byte writes are the text ones,
        // which never validate.
        case BuiltinOp::bytes_push: return Builtin::bytes_push;
        case BuiltinOp::bytes_from_list: return Builtin::bytes_from_list;
        case BuiltinOp::bytes_to_list: return Builtin::bytes_to_list;
        case BuiltinOp::bytes_to_utf8: return Builtin::bytes_to_utf8;
        case BuiltinOp::string_to_bytes: return Builtin::string_clone;
        case BuiltinOp::read_file_bytes: return Builtin::read_file_bytes;
        case BuiltinOp::write_file_bytes: return Builtin::write_text_file;
        case BuiltinOp::append_file_bytes: return Builtin::append_text_file;
        case BuiltinOp::read_stdin_bytes: return Builtin::read_stdin_bytes;
        case BuiltinOp::write_stdout: return Builtin::write_stdout;
        case BuiltinOp::write_stderr: return Builtin::write_stderr;
        default: break;
    }
    internal_error("a built-in operation without a plain instruction");
}

// The built-ins whose instruction needs nothing beyond its operands.
Builtin plain_builtin(BuiltinOp op) {
    switch (op) {
        case BuiltinOp::to_string: return Builtin::to_string;
        case BuiltinOp::int64_from: return Builtin::int64_from_int32;
        case BuiltinOp::float64_from: return Builtin::float64_from_int32;
        case BuiltinOp::round_from: return Builtin::round_from;
        case BuiltinOp::checked_add: return Builtin::checked_add;
        case BuiltinOp::checked_sub: return Builtin::checked_sub;
        case BuiltinOp::checked_mul: return Builtin::checked_mul;
        case BuiltinOp::checked_div: return Builtin::checked_div;
        case BuiltinOp::checked_rem: return Builtin::checked_rem;
        case BuiltinOp::checked_neg: return Builtin::checked_neg;
        case BuiltinOp::wrapping_add: return Builtin::wrapping_add;
        case BuiltinOp::wrapping_sub: return Builtin::wrapping_sub;
        case BuiltinOp::wrapping_mul: return Builtin::wrapping_mul;
        case BuiltinOp::wrapping_neg: return Builtin::wrapping_neg;
        case BuiltinOp::is_ascii_digit: return Builtin::is_ascii_digit;
        case BuiltinOp::is_ascii_letter: return Builtin::is_ascii_letter;
        case BuiltinOp::is_ascii_space: return Builtin::is_ascii_space;
        case BuiltinOp::string_length: return Builtin::string_length;
        case BuiltinOp::string_slice: return Builtin::string_slice;
        case BuiltinOp::string_byte_at: return Builtin::string_byte_at;
        case BuiltinOp::string_concat: return Builtin::string_concat;
        case BuiltinOp::string_clone: return Builtin::string_clone;
        case BuiltinOp::string_to_float64: return Builtin::string_to_float64;
        case BuiltinOp::string_split: return Builtin::string_split;
        case BuiltinOp::string_contains: return Builtin::string_contains;
        case BuiltinOp::string_starts_with: return Builtin::string_starts_with;
        case BuiltinOp::string_ends_with: return Builtin::string_ends_with;
        case BuiltinOp::string_find: return Builtin::string_find;
        case BuiltinOp::string_trim: return Builtin::string_trim;
        case BuiltinOp::vector_empty: return Builtin::vector_empty;
        case BuiltinOp::vector_length: return Builtin::vector_length;
        case BuiltinOp::vector_push: return Builtin::vector_push;
        case BuiltinOp::vector_pop: return Builtin::vector_pop;
        case BuiltinOp::vector_join: return Builtin::vector_join;
        case BuiltinOp::vector_insert: return Builtin::vector_insert;
        case BuiltinOp::vector_remove_at: return Builtin::vector_remove_at;
        case BuiltinOp::vector_clear: return Builtin::vector_clear;
        case BuiltinOp::vector_contains: return Builtin::vector_contains;
        case BuiltinOp::vector_index_of: return Builtin::vector_index_of;
        case BuiltinOp::dictionary_empty: return Builtin::dictionary_empty;
        case BuiltinOp::dictionary_length: return Builtin::dictionary_length;
        case BuiltinOp::dictionary_add: return Builtin::dictionary_add;
        case BuiltinOp::dictionary_contains_key: return Builtin::dictionary_contains_key;
        case BuiltinOp::dictionary_remove: return Builtin::dictionary_remove;
        case BuiltinOp::dictionary_keys: return Builtin::dictionary_keys;
        case BuiltinOp::dictionary_clear: return Builtin::dictionary_clear;
        case BuiltinOp::is_some: return Builtin::is_some;
        case BuiltinOp::is_none: return Builtin::is_none;
        case BuiltinOp::is_ok: return Builtin::is_ok;
        case BuiltinOp::is_error: return Builtin::is_error;
        case BuiltinOp::ok_or: return Builtin::ok_or;
        case BuiltinOp::shared_clone: return Builtin::shared_clone;
        case BuiltinOp::collection_clone: return Builtin::collection_clone;  // STD-5
        case BuiltinOp::print: return Builtin::print;
        case BuiltinOp::print_error: return Builtin::print_error;
        case BuiltinOp::read_text_file: return Builtin::read_text_file;
        case BuiltinOp::write_text_file: return Builtin::write_text_file;
        case BuiltinOp::args: return Builtin::args;
        case BuiltinOp::panic: return Builtin::panic;
        case BuiltinOp::exit: return Builtin::exit;
        case BuiltinOp::read_stdin: return Builtin::read_stdin;
        default: return stdlib_builtin(op);
    }
    internal_error("a built-in operation without a plain instruction");
}

bool wide_type(const Type& type) {
    return type.tag == TypeTag::int256 || type.tag == TypeTag::uint256;
}

// ir::kWideOperands or 0 for a numeric built-in (to_string to wrapping_neg): whether an
// operand or the result is an Int256 or UInt256, read off the checker's types once so
// that the VM never tests an operand's kind for it (INT-2). checked_*, wrapping_*,
// round_from, checked_from and wrapping_from carry the operand's own type as their first
// parameter, to_string as its receiver.
std::uint32_t wide_operands(const Signature& signature) {
    bool wide = false;
    switch (signature.op) {
        case BuiltinOp::to_string:
            wide = wide_type(signature.receiver);
            break;
        case BuiltinOp::checked_from:
        case BuiltinOp::round_from:
        case BuiltinOp::wrapping_from:
        case BuiltinOp::checked_add:
        case BuiltinOp::checked_sub:
        case BuiltinOp::checked_mul:
        case BuiltinOp::checked_div:
        case BuiltinOp::checked_rem:
        case BuiltinOp::checked_neg:
        case BuiltinOp::wrapping_add:
        case BuiltinOp::wrapping_sub:
        case BuiltinOp::wrapping_mul:
        case BuiltinOp::wrapping_neg:
            wide = !signature.params.empty() && wide_type(signature.params.front().type);
            break;
        default:
            break;
    }
    if (signature.op == BuiltinOp::checked_from) {
        wide = wide || wide_type(signature.result.args.at(0));  // Option<target>
    }
    if (signature.op == BuiltinOp::wrapping_from) {
        wide = wide || wide_type(signature.result);  // STD-4: the target I itself
    }
    return wide ? ir::kWideOperands : 0;
}

}  // namespace

void FunctionLowerer::arguments(const std::vector<ast::Arg>& args) {
    for (const ast::Arg& arg : args) {
        value(*arg.value);
    }
}

void FunctionLowerer::expr_node(const ast::CallExpr& node, const ast::Expr& expr) {
    const Signature& signature = cx_.call_of(expr);
    arguments(node.args);
    if (signature.function != nullptr) {
        emit(ir::make_operand(Op::call, cx_.function_index(signature.function), expr.span));
        return;
    }
    builtin(signature, expr);
}

void FunctionLowerer::expr_node(const ast::StaticCallExpr& node, const ast::Expr& expr) {
    const Signature& signature = cx_.call_of(expr);
    arguments(node.args);
    switch (signature.op) {
        case BuiltinOp::semantic_from:
            return;  // `S.from(x)` has the representation of x
        case BuiltinOp::own_create:
        case BuiltinOp::shared_create:
            emit(ir::make_operand(Op::make_struct, static_cast<std::uint32_t>(node.args.size())));
            emit(ir::make(Op::make_box));
            return;
        default:
            builtin(signature, expr);
            return;
    }
}

void FunctionLowerer::expr_node(const ast::MethodCallExpr& node, const ast::Expr& expr) {
    const Signature& signature = cx_.call_of(expr);
    receiver(*node.receiver, signature);
    if (signature.op == BuiltinOp::map_error) {
        map_error(node, expr);
        return;
    }
    arguments(node.args);
    if (signature.op != BuiltinOp::semantic_raw) {  // `s.raw()` has the representation of s
        builtin(signature, expr);
    }
}

// A consumed receiver (`ok_or`, `map_error`) and `raw()` are values; a
// mutating one is an address; any other is read through its address when it
// is a place (built-ins read through an address).
void FunctionLowerer::receiver(const ast::Expr& receiver, const Signature& signature) {
    if (signature.consumes_receiver || signature.op == BuiltinOp::semantic_raw) {
        if (signature.receiver_derefs) {
            base(receiver, true, false);
            emit(ir::make(Op::load));
        } else {
            value(receiver);
        }
        return;
    }
    base(receiver, signature.receiver_derefs, signature.mutating);
}

// [Result] -> Ok stays; Error(e) becomes Error(converter(e)).
void FunctionLowerer::map_error(const ast::MethodCallExpr& node, const ast::Expr& expr) {
    if (node.args.size() != 1) {
        internal_error("map_error without exactly one converter");
    }
    const ast::Expr& argument = *node.args.front().value;
    const auto found = cx_.typed.converters.find(&argument);
    if (found == cx_.typed.converters.end()) {
        internal_error("a map_error converter that did not check");
    }
    const Converter& converter = found->second;
    const std::uint32_t branch = emit(ir::make(Op::branch_tag, expr.span));
    const std::uint32_t failure = emit(ir::make(Op::unwrap_payload));
    if (converter.function != nullptr) {
        emit(ir::make_operand(Op::call, cx_.function_index(converter.function), argument.span));
    } else if (converter.enum_item != nullptr) {
        emit(ir::make_variant(converter.variant, true));
    } else {
        internal_error("a map_error converter without a function or a variant");
    }
    emit(ir::make_variant(ir::kErrorTag, true));
    std::vector<std::uint32_t> targets(2);
    targets[ir::kOkTag] = next();
    targets[ir::kErrorTag] = failure;
    set_targets(branch, std::move(targets));
}

// `try e`: Ok(v)/Some(v) continue with v; Error(err)/None is returned as is,
// since it has the same representation in the function's result type.
void FunctionLowerer::expr_node(const ast::TryExpr& node, const ast::Expr& expr) {
    value(*node.operand);
    const TypeTag tag = cx_.type_of(*node.operand).tag;
    if (tag != TypeTag::result && tag != TypeTag::option) {
        internal_error("try on a value that is not a Result or an Option");
    }
    const bool is_result = tag == TypeTag::result;
    const std::uint32_t branch = emit(ir::make(Op::branch_tag, expr.span));
    const std::uint32_t success = emit(ir::make(Op::unwrap_payload));
    const std::uint32_t skip = emit(ir::make(Op::jump));
    const std::uint32_t failure = next();
    emit_return();
    patch(skip, next());
    std::vector<std::uint32_t> targets(2);
    targets[is_result ? ir::kOkTag : ir::kSomeTag] = success;
    targets[is_result ? ir::kErrorTag : ir::kNoneTag] = failure;
    set_targets(branch, std::move(targets));
}

void FunctionLowerer::builtin(const Signature& signature, const ast::Expr& expr) {
    switch (signature.op) {
        case BuiltinOp::checked_from: {
            ir::Instruction instruction = ir::make_builtin(
                Builtin::checked_from, num_of(signature.result.args.at(0)), expr.span);
            instruction.b = wide_operands(signature);
            emit(std::move(instruction));
            return;
        }
        case BuiltinOp::wrapping_from: {  // STD-4: num is the target I, the result's type
            ir::Instruction instruction =
                ir::make_builtin(Builtin::wrapping_from, num_of(signature.result), expr.span);
            instruction.b = wide_operands(signature);
            emit(std::move(instruction));
            return;
        }
        case BuiltinOp::string_to_int32:
            emit(ir::make_builtin(Builtin::string_to_int, ir::Num::int32, expr.span));
            return;
        case BuiltinOp::string_to_int64:
            emit(ir::make_builtin(Builtin::string_to_int, ir::Num::int64, expr.span));
            return;
        case BuiltinOp::string_to_uint64:
            emit(ir::make_builtin(Builtin::string_to_int, ir::Num::uint64, expr.span));
            return;
        case BuiltinOp::string_to_int256:
            emit(ir::make_builtin(Builtin::string_to_int, ir::Num::int256, expr.span));
            return;
        case BuiltinOp::string_to_uint256:
            emit(ir::make_builtin(Builtin::string_to_int, ir::Num::uint256, expr.span));
            return;
        case BuiltinOp::wide_from:  // Int256.from, UInt256.from: num is the result's
            emit(ir::make_builtin(Builtin::wide_from, num_of(signature.result), expr.span));
            return;
        case BuiltinOp::enum_name: {
            ir::Instruction instruction = ir::make_builtin(Builtin::enum_name, expr.span);
            instruction.a = cx_.enum_decl(signature.receiver);
            emit(std::move(instruction));
            return;
        }
        case BuiltinOp::bytes_empty:  // STD-2: `Bytes.empty()` is the empty string value
            emit(ir::push_string(std::string()));
            return;
        case BuiltinOp::run_process:  // STD-3: program, args and input as one operand
            emit(ir::make_operand(Op::make_struct, 3));
            emit(ir::make_builtin(Builtin::run_process, expr.span));
            return;
        default: {
            ir::Instruction instruction = ir::make_builtin(plain_builtin(signature.op), expr.span);
            instruction.b = wide_operands(signature);
            if (signature.op == BuiltinOp::string_slice &&
                signature.receiver.tag == TypeTag::bytes) {
                instruction.b = ir::kRawBytes;  // STD-2: a Bytes has no UTF-8 boundaries
            }
            emit(std::move(instruction));
            return;
        }
    }
}

}  // namespace azri::lower_detail
