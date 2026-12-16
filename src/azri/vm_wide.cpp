#include <algorithm>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "azri/vm.hpp"
#include "azri/vm_decode.hpp"
#include "azri/wide_int.hpp"

// Int256 and UInt256 in the VM (INT-2): the operators, built-ins and constants of
// reference §4.6 and §6.2 on Values of kind int256 and uint256, each one WideCell of
// four limbs (vm_value.hpp). The arithmetic is src/azri/wide_int.hpp's; this file maps
// its Status to the §6.2 panics (overflow AZ-P0001, divide_by_zero AZ-P0002,
// shift_range AZ-P0008), decides where a result goes (the left operand's own cell when
// no other value shares it, else a recycled cell) and converts to and from the other
// numeric kinds. The run loops never compute these kinds inline: their Int64 kernels
// and fast_arith decline every kind but the 64-bit numbers and Float64, and the
// generic helpers they fall back to (apply_binary, apply_unary, op_into_local,
// builtin_in_place, values_equal, values_less) call in here.
namespace azri::vm_detail {

namespace {

namespace w = azri::wide;
using Kind = Value::Kind;
using ir::Builtin;
using ir::Num;
using ir::Op;

// A result's limbs and how its operation ended. For a failed add, sub, mul or neg the
// limbs are the result modulo 2^256, which wrapping_* keeps (wide_int.hpp).
struct Computed {
    w::Status status = w::Status::ok;
    std::uint64_t limb[4]{};
};

template <typename T>
Computed pack(w::Result<T> result) {
    Computed out;
    out.status = result.status;
    std::copy_n(result.value.limb, 4, out.limb);
    return out;
}

template <typename T>
Computed exact(T value) {
    return pack(w::Result<T>{w::Status::ok, value});
}

w::UInt256 unsigned_of(const Value& value) {
    const std::uint64_t* limbs = value.limbs();
    return w::UInt256{{limbs[0], limbs[1], limbs[2], limbs[3]}};
}

w::Int256 signed_of(const Value& value) {
    const std::uint64_t* limbs = value.limbs();
    return w::Int256{{limbs[0], limbs[1], limbs[2], limbs[3]}};
}

void require_pair(const Value& left, const Value& right) {
    if (left.kind() != right.kind() || !is_wide(left.kind())) {
        fault("Int256 or UInt256 operands of one type expected");
    }
}

[[noreturn]] void raise_status(w::Status status, Span span) {
    if (status == w::Status::divide_by_zero) {
        raise_panic("AZ-P0002", span);
    }
    raise_panic(status == w::Status::shift_range ? "AZ-P0008" : "AZ-P0001", span);
}

Computed signed_arith(Op op, w::Int256 a, w::Int256 b) {
    switch (op) {
        case Op::add:
            return pack(w::add(a, b));
        case Op::sub:
            return pack(w::sub(a, b));
        case Op::mul:
            return pack(w::mul(a, b));
        case Op::div:
            return pack(w::div(a, b));
        case Op::rem:
            return pack(w::rem(a, b));
        default:
            fault("not an Int256 operator");
    }
}

// A shift amount is a UInt256 (§4.6); one of 2^64 or more is past 255 as well.
std::uint64_t shift_amount(w::UInt256 amount) {
    return w::to_uint64(amount).value_or(256);
}

Computed unsigned_arith(Op op, w::UInt256 a, w::UInt256 b) {
    switch (op) {
        case Op::add:
            return pack(w::add(a, b));
        case Op::sub:
            return pack(w::sub(a, b));
        case Op::mul:
            return pack(w::mul(a, b));
        case Op::div:
            return pack(w::div(a, b));
        case Op::rem:
            return pack(w::rem(a, b));
        case Op::bit_and:
            return exact(w::bit_and(a, b));
        case Op::bit_or:
            return exact(w::bit_or(a, b));
        case Op::bit_xor:
            return exact(w::bit_xor(a, b));
        case Op::shl:
            return pack(w::shl(a, shift_amount(b)));
        case Op::shr:
            return pack(w::shr(a, shift_amount(b)));
        default:
            fault("not a UInt256 operator");
    }
}

// `&`, `|` and `^` of two Int256 work on their limbs, the two's complement bits, exactly as
// on a UInt256's (LANG-2); every other Int256 operator is signed_arith's, shifts none.
Computed arith(Op op, const Value& left, const Value& right) {
    require_pair(left, right);
    const bool bits = op == Op::bit_and || op == Op::bit_or || op == Op::bit_xor;
    return left.kind() == Kind::int256 && !bits
               ? signed_arith(op, signed_of(left), signed_of(right))
               : unsigned_arith(op, unsigned_of(left), unsigned_of(right));
}

// -x: an Int256 overflows only at MIN; a UInt256 is 0 - x, which overflows unless x is
// 0, as UInt64's checked_neg and wrapping_neg do.
Computed negate(const Value& operand) {
    if (operand.kind() == Kind::int256) {
        return pack(w::neg(signed_of(operand)));
    }
    if (operand.kind() == Kind::uint256) {
        return pack(w::sub(w::UInt256{}, unsigned_of(operand)));
    }
    fault("Int256 or UInt256 operand expected");
}

// The result as a value of `kind`: written into `into`'s cell when `into` is of that
// kind and owns its cell alone (VM-12, in place), else into a recycled cell.
Value settle_into(Value into, Kind kind, const Computed& result) {
    if (into.kind() == kind) {
        if (std::uint64_t* own = into.limbs_alone()) {
            std::copy_n(result.limb, 4, own);
            return into;
        }
    }
    return make_wide(kind, result.limb);
}

// An integer of any width as its sign and magnitude.
struct Integer {
    bool negative = false;
    w::UInt256 magnitude;
};

// The integer part of a finite Float64 under 2^256 in magnitude; none for NaN, an
// infinity or a larger one. Above 2^64 its 53 significant bits are shifted into
// place, which is exact: the value is an integer there.
std::optional<Integer> float_integer(double value) {
    if (!std::isfinite(value)) {
        return std::nullopt;
    }
    const double whole = std::trunc(value);
    const double size = std::fabs(whole);
    if (size >= 0x1p256) {
        return std::nullopt;
    }
    if (size < 0x1p64) {
        return Integer{whole < 0.0, w::UInt256::from_uint64(static_cast<std::uint64_t>(size))};
    }
    int exponent = 0;
    const double fraction = std::frexp(size, &exponent);  // size = fraction * 2^exponent
    const auto top = static_cast<std::uint64_t>(std::ldexp(fraction, 64));
    const w::UInt256 magnitude =
        w::shl(w::UInt256::from_uint64(top), static_cast<std::uint64_t>(exponent - 64)).value;
    return Integer{whole < 0.0, magnitude};
}

std::optional<Integer> integer_of(const Value& value) {
    switch (value.kind()) {
        case Kind::int32:
        case Kind::int64: {
            const auto bits = static_cast<std::uint64_t>(value.integer());
            const bool negative = value.integer() < 0;
            return Integer{negative, w::UInt256::from_uint64(negative ? 0 - bits : bits)};
        }
        case Kind::uint64:
            return Integer{false, w::UInt256::from_uint64(value.natural())};
        case Kind::int256: {
            const w::Int256 v = signed_of(value);
            return Integer{w::detail::is_negative(v), w::detail::magnitude(v)};
        }
        case Kind::uint256:
            return Integer{false, unsigned_of(value)};
        case Kind::float64:
            return float_integer(value.real());
        default:
            fault("checked_from converts an integer or Float64");
    }
}

// Some(x as `target`) when x is in its range, else None (I.checked_from, §4.6).
Value fit(Num target, const Integer& x) {
    const w::UInt256& m = x.magnitude;
    const std::optional<std::uint64_t> small = w::to_uint64(m);
    switch (target) {
        case Num::int32:
        case Num::int64: {
            const std::uint64_t high = target == Num::int32 ? 0x7FFF'FFFFULL : 0x7FFF'FFFF'FFFF'FFFFULL;
            if (!small || *small > high + (x.negative ? 1U : 0U)) {
                return make_none();
            }
            const std::uint64_t bits = x.negative ? 0 - *small : *small;
            return make_some(make_signed(target, static_cast<std::int64_t>(bits)));
        }
        case Num::uint64:
            return small && !x.negative ? make_some(make_unsigned(*small)) : make_none();
        case Num::int256: {
            const bool exactly_min = x.negative && m.limb[3] == w::kSignBit &&
                                     (m.limb[0] | m.limb[1] | m.limb[2]) == 0;
            if ((m.limb[3] >> 63) != 0 && !exactly_min) {
                return make_none();
            }
            const w::UInt256 bits = x.negative ? w::detail::negate(m) : m;
            return make_some(make_wide(Kind::int256, bits.limb));
        }
        case Num::uint256:
            return x.negative ? make_none() : make_some(make_wide(Kind::uint256, m.limb));
        case Num::float64:
            break;
    }
    fault("checked_from targets an integer type");
}

// Int256.from(x) from Int32, Int64 or UInt64, UInt256.from(x) from UInt64: lossless.
Value widen(Num target, const Value& value) {
    const bool signed_source = value.kind() == Kind::int32 || value.kind() == Kind::int64;
    if (target == Num::int256 && signed_source) {
        const w::Int256 wide = w::Int256::from_int64(value.integer());
        return make_wide(Kind::int256, wide.limb);
    }
    if (ir::is_wide(target) && value.kind() == Kind::uint64) {
        const Kind kind = target == Num::int256 ? Kind::int256 : Kind::uint256;
        const w::UInt256 wide = w::UInt256::from_uint64(value.natural());
        return make_wide(kind, wide.limb);
    }
    fault("Int256.from takes Int32, Int64 or UInt64; UInt256.from takes UInt64");
}

// I.wrapping_from(x) with an Int256 or UInt256 source or target (STD-4): x's two's
// complement bits, sign-extended to 256 when x is signed, cut to the low bits of
// `target` and read as `target`. Never panics.
Value wrap(Num target, const Value& value) {
    std::uint64_t limbs[4]{};
    switch (value.kind()) {
        case Kind::int32:
        case Kind::int64: {
            const std::uint64_t fill = value.integer() < 0 ? ~std::uint64_t{0} : 0;
            limbs[0] = static_cast<std::uint64_t>(value.integer());
            limbs[1] = fill;
            limbs[2] = fill;
            limbs[3] = fill;
            break;
        }
        case Kind::uint64:
            limbs[0] = value.natural();
            break;
        case Kind::int256:
        case Kind::uint256:
            std::copy_n(value.limbs(), 4, limbs);
            break;
        default:
            fault("wrapping_from converts an integer");
    }
    switch (target) {
        case Num::int32:
            return make_signed(Num::int32,
                               static_cast<std::int32_t>(static_cast<std::uint32_t>(limbs[0])));
        case Num::int64:
            return make_signed(Num::int64, static_cast<std::int64_t>(limbs[0]));
        case Num::uint64:
            return make_unsigned(limbs[0]);
        case Num::int256:
            return make_wide(Kind::int256, limbs);
        case Num::uint256:
            return make_wide(Kind::uint256, limbs);
        case Num::float64:
            break;
    }
    fault("wrapping_from targets an integer type");
}

Value text_of(const Value& value) {
    const w::Decimal text = value.kind() == Kind::int256 ? w::to_string(signed_of(value))
                                                         : w::to_string(unsigned_of(value));
    return make_text(text.view());
}

std::optional<Op> arithmetic_of(Builtin builtin) {
    switch (builtin) {
        case Builtin::checked_add:
        case Builtin::wrapping_add:
            return Op::add;
        case Builtin::checked_sub:
        case Builtin::wrapping_sub:
            return Op::sub;
        case Builtin::checked_mul:
        case Builtin::wrapping_mul:
            return Op::mul;
        case Builtin::checked_div:
            return Op::div;
        case Builtin::checked_rem:
            return Op::rem;
        default:
            return std::nullopt;
    }
}

bool is_wrapping(Builtin builtin) {
    return builtin == Builtin::wrapping_add || builtin == Builtin::wrapping_sub ||
           builtin == Builtin::wrapping_mul || builtin == Builtin::wrapping_neg;
}

// checked_*: Some(result) or None on any failure; wrapping_*: the result modulo 2^256.
Value checked_or_wrapped(Builtin builtin, Kind kind, const Computed& result) {
    if (is_wrapping(builtin)) {
        return make_wide(kind, result.limb);
    }
    return result.status == w::Status::ok ? make_some(make_wide(kind, result.limb)) : make_none();
}

// The constant Value of a push_int of an Int256 or UInt256: its decimal text, read once.
Value constant_of(const ir::Instruction& push) {
    if (push.num == Num::int256) {
        if (const std::optional<w::Int256> value = w::parse_int256(push.text)) {
            return make_wide(Kind::int256, value->limb);
        }
    } else if (const std::optional<w::UInt256> value = w::parse_uint256(push.text)) {
        return make_wide(Kind::uint256, value->limb);
    }
    fault("an Int256 or UInt256 constant without its decimal text");
}

}  // namespace

Value wide_binary(const ir::Instruction& instruction, Value left, const Value& right) {
    const Computed result = arith(instruction.op, left, right);
    if (result.status != w::Status::ok) {
        raise_status(result.status, instruction.span);
    }
    const Kind kind = left.kind();
    return settle_into(std::move(left), kind, result);
}

Value wide_unary(const ir::Instruction& instruction, Value operand) {
    const Kind kind = operand.kind();
    Computed result;
    if (instruction.op == Op::neg) {
        result = negate(operand);
    } else if (instruction.op == Op::bit_not) {  // an Int256's limbs are its two's complement
        result = exact(w::bit_not(unsigned_of(operand)));
    } else {
        fault("not an Int256 or UInt256 unary operator");
    }
    if (result.status != w::Status::ok) {
        raise_status(result.status, instruction.span);
    }
    return settle_into(std::move(operand), kind, result);
}

bool wide_into(const ir::Instruction& instruction, Value& target, const Value& left,
               const Value& right) {
    if (!is_wide(left.kind())) {
        return false;
    }
    const Computed result = arith(instruction.op, left, right);
    if (result.status != w::Status::ok) {
        raise_status(result.status, instruction.span);
    }
    const Kind kind = left.kind();
    target = settle_into(std::move(target), kind, result);
    return true;
}

Value wide_builtin(const ir::Instruction& instruction, const Value* operands) {
    const Value& first = view(operands[0]);
    switch (instruction.builtin) {
        case Builtin::to_string:
            if (is_wide(first.kind())) {
                return text_of(first);
            }
            break;
        case Builtin::wide_from:
            return widen(instruction.num, first);
        case Builtin::checked_from: {
            const std::optional<Integer> value = integer_of(first);
            return value ? fit(instruction.num, *value) : make_none();
        }
        case Builtin::wrapping_from:  // STD-4: num is the target I
            return wrap(instruction.num, first);
        case Builtin::round_from:  // nearest, ties to even (wide_int.cpp to_double)
            if (first.kind() == Kind::int256) {
                return make_float(w::to_double(signed_of(first)));
            }
            if (first.kind() == Kind::uint256) {
                return make_float(w::to_double(unsigned_of(first)));
            }
            break;
        case Builtin::checked_neg:
        case Builtin::wrapping_neg:
            return checked_or_wrapped(instruction.builtin, first.kind(), negate(first));
        default:
            if (const std::optional<Op> op = arithmetic_of(instruction.builtin)) {
                const Computed result = arith(*op, first, view(operands[1]));
                return checked_or_wrapped(instruction.builtin, first.kind(), result);
            }
            break;
    }
    fault("not an Int256 or UInt256 built-in");
}

Value parse_wide(Num target, const std::string& text) {
    if (target == Num::int256) {
        const std::optional<w::Int256> value = w::parse_int256(text);
        return value ? make_some(make_wide(Kind::int256, value->limb)) : make_none();
    }
    if (target == Num::uint256) {
        const std::optional<w::UInt256> value = w::parse_uint256(text);
        return value ? make_some(make_wide(Kind::uint256, value->limb)) : make_none();
    }
    fault("not an Int256 or UInt256 parse");
}

bool wide_equal(const Value& left, const Value& right) {
    require_pair(left, right);
    return unsigned_of(left) == unsigned_of(right);
}

bool wide_less(const Value& left, const Value& right) {
    require_pair(left, right);
    if (left.kind() == Kind::int256) {
        return w::compare(signed_of(left), signed_of(right)) < 0;
    }
    return w::compare(unsigned_of(left), unsigned_of(right)) < 0;
}

std::uint64_t wide_hash(const Value& key) {
    return w::hash(unsigned_of(key));
}

void bind_wide_constants(const ir::Function& function, std::vector<Decoded>& code,
                         std::deque<Value>& pool) {
    for (std::size_t pc = 0; pc < function.code.size() && pc < code.size(); ++pc) {
        const ir::Instruction& in = function.code[pc];
        if (in.op != Op::push_int || !ir::is_wide(in.num)) {
            continue;
        }
        pool.push_back(constant_of(in));
        code[pc].code = kPushWide;
        code[pc].imm = static_cast<std::int64_t>(reinterpret_cast<std::intptr_t>(&pool.back()));
    }
}

}  // namespace azri::vm_detail
