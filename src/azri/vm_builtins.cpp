#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <system_error>
#include <utility>

#include "azri/vm.hpp"

// Arithmetic (reference §6.2) and the value-level built-in operations of
// reference §4.6. Host built-ins (streams, files, args, panic) live in vm.cpp.
namespace azri::vm_detail {

namespace {

using Kind = Value::Kind;
using ir::Builtin;
using ir::Num;
using ir::Op;

constexpr std::string_view kOverflow = "AZ-P0001";
constexpr std::string_view kZeroDivisor = "AZ-P0002";
constexpr std::string_view kOutOfBounds = "AZ-P0003";
constexpr std::string_view kSliceBounds = "AZ-P0007";
constexpr std::string_view kShiftRange = "AZ-P0008";

// How an integer operation ended; checked_* maps every failure to None.
enum class Status { ok, overflow, zero_divisor, shift_range };

struct Outcome {
    Status status;
    Value value;
};

Outcome success(Value value) {
    return Outcome{Status::ok, std::move(value)};
}

Outcome failure(Status status) {
    return Outcome{status, Value{}};
}

struct Range {
    std::int64_t low;
    std::int64_t high;
};

Range signed_range(Kind kind) {
    if (kind == Kind::int32) {
        return Range{std::numeric_limits<std::int32_t>::min(),
                     std::numeric_limits<std::int32_t>::max()};
    }
    return Range{std::numeric_limits<std::int64_t>::min(),
                 std::numeric_limits<std::int64_t>::max()};
}

Num signed_num(Kind kind) {
    return kind == Kind::int32 ? Num::int32 : Num::int64;
}

bool is_signed(Kind kind) {
    return kind == Kind::int32 || kind == Kind::int64;
}

bool is_integer(Kind kind) {
    return is_signed(kind) || kind == Kind::uint64;
}

// Whether a * b lies in `range`; the operands lie in it too, so no step overflows.
bool multiply_fits(std::int64_t a, std::int64_t b, Range range) {
    if (a == 0 || b == 0) {
        return true;
    }
    if (a > 0) {
        return !(b > 0 ? a > range.high / b : b < range.low / a);
    }
    return !(b > 0 ? a < range.low / b : b < range.high / a);
}

Outcome signed_exact(Op op, Kind kind, std::int64_t a, std::int64_t b) {
    const Range range = signed_range(kind);
    bool fits = false;
    std::int64_t result = 0;
    switch (op) {
        case Op::add:
            fits = !((b > 0 && a > range.high - b) || (b < 0 && a < range.low - b));
            result = fits ? a + b : 0;
            break;
        case Op::sub:
            fits = !((b < 0 && a > range.high + b) || (b > 0 && a < range.low + b));
            result = fits ? a - b : 0;
            break;
        case Op::mul:
            fits = multiply_fits(a, b, range);
            result = fits ? a * b : 0;
            break;
        case Op::div:
        case Op::rem:
            if (b == 0) {
                return failure(Status::zero_divisor);
            }
            fits = !(a == range.low && b == -1);
            result = !fits ? 0 : (op == Op::div ? a / b : a % b);
            break;
        default:
            fault("not an integer arithmetic operator");
    }
    if (!fits) {
        return failure(Status::overflow);
    }
    return success(make_signed(signed_num(kind), result));
}

Outcome unsigned_exact(Op op, std::uint64_t a, std::uint64_t b) {
    switch (op) {
        case Op::add:
            return a + b < a ? failure(Status::overflow) : success(make_unsigned(a + b));
        case Op::sub:
            return b > a ? failure(Status::overflow) : success(make_unsigned(a - b));
        case Op::mul:
            if (a != 0 && (a * b) / a != b) {
                return failure(Status::overflow);
            }
            return success(make_unsigned(a * b));
        case Op::div:
        case Op::rem:
            if (b == 0) {
                return failure(Status::zero_divisor);
            }
            return success(make_unsigned(op == Op::div ? a / b : a % b));
        default:
            fault("not an integer arithmetic operator");
    }
}

void require_same_integer(const Value& left, const Value& right) {
    if (left.kind() != right.kind() || !is_integer(left.kind())) {
        fault("integer operands of one type expected");
    }
}

// The plain operator result, or why it panics (§6.2).
Outcome exact_binary(Op op, const Value& left, const Value& right) {
    require_same_integer(left, right);
    if (left.kind() == Kind::uint64) {
        return unsigned_exact(op, left.natural(), right.natural());
    }
    return signed_exact(op, left.kind(), left.integer(), right.integer());
}

Outcome negate_exact(const Value& operand) {
    if (operand.kind() == Kind::uint64) {
        return operand.natural() == 0 ? success(make_unsigned(0)) : failure(Status::overflow);
    }
    if (!is_signed(operand.kind())) {
        fault("integer operand expected");
    }
    if (operand.integer() == signed_range(operand.kind()).low) {
        return failure(Status::overflow);
    }
    return success(make_signed(signed_num(operand.kind()), -operand.integer()));
}

std::uint64_t bits_of(const Value& value) {
    return value.kind() == Kind::uint64 ? value.natural()
                                        : static_cast<std::uint64_t>(value.integer());
}

// The value of `kind` whose two's complement bits are the low bits of `bits`.
Value from_bits(Kind kind, std::uint64_t bits) {
    if (kind == Kind::int32) {
        return make_signed(Num::int32,
                           static_cast<std::int32_t>(static_cast<std::uint32_t>(bits)));
    }
    if (kind == Kind::int64) {
        return make_signed(Num::int64, static_cast<std::int64_t>(bits));
    }
    return make_unsigned(bits);
}

// wrapping_*: modulo 2^bits (§6.2).
Value wrapping_binary(Op op, const Value& left, const Value& right) {
    require_same_integer(left, right);
    const std::uint64_t a = bits_of(left);
    const std::uint64_t b = bits_of(right);
    switch (op) {
        case Op::add:
            return from_bits(left.kind(), a + b);
        case Op::sub:
            return from_bits(left.kind(), a - b);
        case Op::mul:
            return from_bits(left.kind(), a * b);
        default:
            fault("not a wrapping operator");
    }
}

Outcome bitwise(Op op, const Value& left, const Value& right) {
    if (left.kind() != Kind::uint64 || right.kind() != Kind::uint64) {
        fault("bitwise and shift operands must be UInt64");
    }
    const std::uint64_t a = left.natural();
    const std::uint64_t b = right.natural();
    switch (op) {
        case Op::bit_and:
            return success(make_unsigned(a & b));
        case Op::bit_or:
            return success(make_unsigned(a | b));
        case Op::bit_xor:
            return success(make_unsigned(a ^ b));
        case Op::shl:
        case Op::shr:
            if (b >= 64) {
                return failure(Status::shift_range);
            }
            return success(make_unsigned(op == Op::shl ? a << b : a >> b));
        default:
            fault("not a bitwise operator");
    }
}

// IEEE 754 binary64, never panics (§6.2).
Value float_binary(Op op, double a, double b) {
    switch (op) {
        case Op::add:
            return make_float(a + b);
        case Op::sub:
            return make_float(a - b);
        case Op::mul:
            return make_float(a * b);
        case Op::div:
            return make_float(a / b);
        default:
            fault("operator not defined on Float64");
    }
}

// The plain operator's value, or its §6.2 panic.
Value settle(Outcome outcome, Span span) {
    if (outcome.status == Status::ok) {
        return std::move(outcome.value);
    }
    if (outcome.status == Status::zero_divisor) {
        raise_panic(kZeroDivisor, span);
    }
    raise_panic(outcome.status == Status::shift_range ? kShiftRange : kOverflow, span);
}

std::string to_text(const Value& value) {
    switch (value.kind()) {
        case Kind::int32:
        case Kind::int64:
            return std::to_string(value.integer());
        case Kind::uint64:
            return std::to_string(value.natural());
        case Kind::float64:
            return float_to_string(value.real());
        case Kind::boolean:
            return value.flag() ? "true" : "false";
        default:
            fault("to_string on a value without it");
    }
}

Value float_to_integer(Num target, double value) {
    if (!std::isfinite(value)) {
        return make_none();
    }
    const double whole = std::trunc(value);
    switch (target) {
        case Num::int32:
            if (whole < -2147483648.0 || whole > 2147483647.0) {
                return make_none();
            }
            return make_some(make_signed(Num::int32, static_cast<std::int64_t>(whole)));
        case Num::int64:
            if (whole < -9223372036854775808.0 || whole >= 9223372036854775808.0) {
                return make_none();
            }
            return make_some(make_signed(Num::int64, static_cast<std::int64_t>(whole)));
        case Num::uint64:
            if (whole < 0.0 || whole >= 18446744073709551616.0) {
                return make_none();
            }
            return make_some(make_unsigned(static_cast<std::uint64_t>(whole)));
        case Num::int256:   // wide_builtin (vm_wide.cpp) runs every wide checked_from
        case Num::uint256:
        case Num::float64:
            break;
    }
    fault("checked_from targets an integer type");
}

// I.checked_from(x): None when x is out of range of I (§4.6).
Value checked_from(Num target, const Value& value) {
    if (value.kind() == Kind::float64) {
        return float_to_integer(target, value.real());
    }
    if (!is_integer(value.kind()) || target == Num::float64) {
        fault("checked_from converts an integer or Float64 to an integer type");
    }
    const bool negative = value.kind() != Kind::uint64 && value.integer() < 0;
    const std::uint64_t magnitude = bits_of(value);
    if (target == Num::uint64) {
        return negative ? make_none() : make_some(make_unsigned(magnitude));
    }
    const Range range = signed_range(target == Num::int32 ? Kind::int32 : Kind::int64);
    if (negative) {
        return value.integer() < range.low ? make_none()
                                           : make_some(make_signed(target, value.integer()));
    }
    if (magnitude > static_cast<std::uint64_t>(range.high)) {
        return make_none();
    }
    return make_some(make_signed(target, static_cast<std::int64_t>(magnitude)));
}

Value conversion_builtin(const ir::Instruction& in, const Value& operand) {
    const Value& value = view(operand);
    switch (in.builtin) {
        case Builtin::to_string:
            return make_string(to_text(value));
        case Builtin::int64_from_int32:
            return make_signed(Num::int64, value.integer());
        case Builtin::float64_from_int32:
            return make_float(static_cast<double>(value.integer()));
        case Builtin::checked_from:
            return checked_from(in.num, value);
        case Builtin::round_from:
            if (value.kind() == Kind::uint64) {
                return make_float(static_cast<double>(value.natural()));
            }
            return make_float(static_cast<double>(value.integer()));
        default:
            fault("unknown conversion built-in");
    }
}

Op arithmetic_of(Builtin builtin) {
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
            fault("not an arithmetic built-in");
    }
}

Value option_of(Outcome outcome) {
    return outcome.status == Status::ok ? make_some(std::move(outcome.value)) : make_none();
}

// Every operand is read where it lies (vm.hpp builtin_in_place), none is changed. One
// the lowering marked ir::kWideOperands (an Int256 or UInt256 operand or result) is
// vm_wide.cpp's (INT-2): decided before the run, one test of an instruction field.
Value numeric_builtin(const ir::Instruction& in, const Value* operands) {
    if (in.b == ir::kWideOperands) [[unlikely]] {
        return wide_builtin(in, operands);
    }
    switch (in.builtin) {
        case Builtin::checked_add:
        case Builtin::checked_sub:
        case Builtin::checked_mul:
        case Builtin::checked_div:
        case Builtin::checked_rem:
            return option_of(exact_binary(arithmetic_of(in.builtin), view(operands[0]),
                                          view(operands[1])));
        case Builtin::wrapping_add:
        case Builtin::wrapping_sub:
        case Builtin::wrapping_mul:
            return wrapping_binary(arithmetic_of(in.builtin), view(operands[0]),
                                   view(operands[1]));
        case Builtin::checked_neg:
            return option_of(negate_exact(view(operands[0])));
        case Builtin::wrapping_neg: {
            const Value& value = view(operands[0]);
            require_same_integer(value, value);
            return from_bits(value.kind(), std::uint64_t{0} - bits_of(value));
        }
        case Builtin::is_ascii_digit:
        case Builtin::is_ascii_letter:
        case Builtin::is_ascii_space: {
            const std::int64_t byte = view(operands[0]).integer();
            if (in.builtin == Builtin::is_ascii_digit) {
                return make_bool(byte >= 48 && byte <= 57);
            }
            if (in.builtin == Builtin::is_ascii_letter) {
                return make_bool((byte >= 65 && byte <= 90) || (byte >= 97 && byte <= 122));
            }
            return make_bool(byte == 32 || byte == 9 || byte == 13 || byte == 10);
        }
        default:
            return conversion_builtin(in, operands[0]);
    }
}

bool is_char_boundary(const std::string& text, std::int64_t index) {
    if (index == static_cast<std::int64_t>(text.size())) {
        return true;
    }
    const auto byte = static_cast<unsigned char>(text[static_cast<std::size_t>(index)]);
    return (byte & 0xC0U) != 0x80U;
}

// s.slice(start, end), bounds checked first (no UTF-8 boundary for a Bytes, ir::kRawBytes);
// a receiver this instruction owns alone (Value::text_alone) is cut in place, else copied.
Value slice(Value receiver, std::int64_t start, std::int64_t end, const ir::Instruction& in) {
    const std::string& text = view(receiver).text();
    const auto length = static_cast<std::int64_t>(text.size());
    const bool raw = in.b == ir::kRawBytes;
    if (start < 0 || start > end || end > length ||
        (!raw && (!is_char_boundary(text, start) || !is_char_boundary(text, end)))) {
        raise_panic(kSliceBounds, in.span);
    }
    const auto from = static_cast<std::size_t>(start);
    const auto count = static_cast<std::size_t>(end - start);
    if (count == 0) {
        return make_text({});
    }
    if (std::string* own = receiver.text_alone()) {
        own->erase(from + count);
        own->erase(0, from);
        return receiver;
    }
    return make_text(std::string_view(text).substr(from, count));
}

Value byte_at(const std::string& text, std::int64_t index, Span span) {
    if (index < 0 || index >= static_cast<std::int64_t>(text.size())) {
        raise_panic(kOutOfBounds, span);
    }
    const auto byte = static_cast<unsigned char>(text[static_cast<std::size_t>(index)]);
    return make_signed(Num::int64, byte);
}

// Whether the whole text matches -?[0-9]+ and fits T (no `-` for unsigned T).
template <typename T>
bool parse_whole(const std::string& text, T& value) {
    const char* last = text.data() + text.size();
    const auto [end, error] = std::from_chars(text.data(), last, value);
    return error == std::errc{} && end == last;
}

Value parse_integer(Num target, const std::string& text) {
    switch (target) {
        case Num::int32: {
            std::int32_t value = 0;
            return parse_whole(text, value) ? make_some(make_signed(Num::int32, value))
                                            : make_none();
        }
        case Num::int64: {
            std::int64_t value = 0;
            return parse_whole(text, value) ? make_some(make_signed(Num::int64, value))
                                            : make_none();
        }
        case Num::uint64: {
            std::uint64_t value = 0;
            return parse_whole(text, value) ? make_some(make_unsigned(value)) : make_none();
        }
        case Num::int256:
        case Num::uint256:
            return parse_wide(target, text);  // vm_wide.cpp
        case Num::float64:
            break;
    }
    fault("string_to_int targets an integer type");
}

bool skip_digits(std::string_view text, std::size_t& index) {
    const std::size_t start = index;
    while (index < text.size() && text[index] >= '0' && text[index] <= '9') {
        ++index;
    }
    return index > start;
}

// -?[0-9]+(\.[0-9]+)?([eE][+-]?[0-9]+)?
bool is_float_text(std::string_view text) {
    std::size_t index = 0;
    if (index < text.size() && text[index] == '-') {
        ++index;
    }
    if (!skip_digits(text, index)) {
        return false;
    }
    if (index < text.size() && text[index] == '.') {
        ++index;
        if (!skip_digits(text, index)) {
            return false;
        }
    }
    if (index < text.size() && (text[index] == 'e' || text[index] == 'E')) {
        ++index;
        if (index < text.size() && (text[index] == '+' || text[index] == '-')) {
            ++index;
        }
        if (!skip_digits(text, index)) {
            return false;
        }
    }
    return index == text.size();
}

// The value is rounded to nearest binary64, so a too large magnitude gives an
// infinity (§6.2). The process never calls setlocale, so strtod reads `.`.
Value parse_float(const std::string& text) {
    if (!is_float_text(text)) {
        return make_none();
    }
    return make_some(make_float(std::strtod(text.c_str(), nullptr)));
}

// s.concat(other). A receiver this instruction owns alone (Value::text_alone: a
// popped string value, never an address, whose cell no other value shares) is
// appended to in place, without allocating once its buffer has room: the result
// of the previous concat in a.concat(b).concat(c). `other` cannot share that cell
// (it would hold a second reference), so its text stays valid while it is
// appended, s.concat(s) included. A shared receiver or an address keeps its text:
// the result is one new cell of the joined length, as before, or the other side's
// cell, shared, when one side is empty.
Value concat(Value receiver, const Value& other) {
    const std::string& tail = view(other).text();
    if (std::string* own = receiver.text_alone()) {
        own->append(tail);
        return receiver;
    }
    const Value& head = view(receiver);
    if (tail.empty()) {
        return head;
    }
    if (head.text().empty()) {
        return view(other);
    }
    return make_text(head.text(), tail);
}

// slice and concat move their receiver out of its slot (in place where it is
// unshared); the others read their operands where they lie.
Value string_builtin(const ir::Instruction& in, Value* operands) {
    switch (in.builtin) {
        case Builtin::string_slice:
            return slice(std::move(operands[0]), operands[1].integer(), operands[2].integer(),
                         in);
        case Builtin::string_byte_at:
            return byte_at(view(operands[0]).text(), operands[1].integer(), in.span);
        case Builtin::string_concat:
            return concat(std::move(operands[0]), operands[1]);
        default:
            break;
    }
    const Value& operand = operands[0];
    const std::string& text = view(operand).text();
    switch (in.builtin) {
        case Builtin::string_length:
            return make_signed(Num::int64, static_cast<std::int64_t>(text.size()));
        case Builtin::string_clone:
            return view(operand);  // copy on write: the clone shares the cell
        case Builtin::string_to_int:
            return parse_integer(in.num, text);
        case Builtin::string_to_float64:
            return parse_float(text);
        default:
            fault("unknown string built-in");
    }
}

// The vector a mutating built-in changes, through its address (the write path).
Value& vector_place(const Value& address) {
    if (address.kind() != Kind::address || address.target() == nullptr ||
        address.target()->kind() != Kind::vector) {
        fault("a mutating vector built-in needs the address of a vector");
    }
    return *address.target();
}

std::string_view variant_name(const ir::Module& module, std::uint32_t decl, std::uint32_t tag) {
    const ir::EnumDecl& declaration = module.enums[decl];
    if (tag >= declaration.variants.size()) {
        fault("enum value tag out of range");
    }
    return declaration.variants[tag];
}

Value container_builtin(const ir::Instruction& in, Value* operands, const ir::Module& module) {
    switch (in.builtin) {
        case Builtin::vector_empty:
            return make_vector({});
        case Builtin::vector_push:
            vector_place(operands[0]).items_mut().push_back(std::move(operands[1]));
            return make_unit();
        case Builtin::vector_pop: {
            Value& vector = vector_place(operands[0]);
            if (vector.items().empty()) {
                return make_none();
            }
            std::vector<Value>& items = vector.items_mut();
            Value last = std::move(items.back());
            items.pop_back();
            return make_some(std::move(last));
        }
        case Builtin::ok_or: {
            Value option = std::move(operands[0]);  // out of its slot: no count change
            if (option.kind() == Kind::address) {
                option = Value(view(option));  // an address receiver is read through
            }
            if (option.tag() == ir::kSomeTag) {
                // Some(x) becomes Ok(x) in place: the tag is the Value's, the
                // payload stays in its cell (shared or not), nothing allocates.
                option.set_tag(ir::kOkTag);
                return option;
            }
            return make_single(ir::kErrorTag, std::move(operands[1]));
        }
        default:
            break;
    }
    const Value& value = view(operands[0]);
    switch (in.builtin) {
        case Builtin::vector_length:
            return make_signed(Num::int64, static_cast<std::int64_t>(value.items().size()));
        case Builtin::is_some:
            return make_bool(value.tag() == ir::kSomeTag);
        case Builtin::is_none:
            return make_bool(value.tag() == ir::kNoneTag);
        case Builtin::is_ok:
            return make_bool(value.tag() == ir::kOkTag);
        case Builtin::is_error:
            return make_bool(value.tag() == ir::kErrorTag);
        case Builtin::enum_name:
            return make_text(variant_name(module, in.a, value.tag()));
        case Builtin::shared_clone:
            return value;  // copying the handle adds one reference
        default:
            fault("unknown container built-in");
    }
}

}  // namespace

// Reference §6.3 fixes the AZ-P0002 text; the other texts repeat the §7.5
// meaning, which the reference does not state as message text.
std::string_view panic_message(std::string_view code) {
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 14> kMessages{{
        {"AZ-P0001", "integer overflow"},
        {"AZ-P0002", "division by zero"},
        {"AZ-P0003", "vector index or string byte index out of bounds"},
        {"AZ-P0004", "requires violated"},
        {"AZ-P0005", "ensures violated"},
        {"AZ-P0006", "explicit panic"},
        {"AZ-P0007", "invalid string slice bounds"},
        {"AZ-P0008", "shift amount of 64 or more"},
        {"AZ-P0009", "call depth limit exceeded"},
        {"AZ-P0010", "step limit exceeded"},
        {"AZ-P0011", "empty separator in split"},
        {"AZ-P0012", "dictionary add of a key that is present"},
        {"AZ-P0013", "dictionary read of a key that is absent"},
        {"AZ-P0014", "exit code outside 0..255"},
    }};
    for (const auto& [known, message] : kMessages) {
        if (known == code) {
            return message;
        }
    }
    fault("unknown panic code");
}

void raise_panic(std::string_view code, Span span) {
    throw Panic{std::string(code), std::string(panic_message(code)), span};
}

void fault(std::string_view problem) {
    throw std::logic_error("azri vm: malformed IR: " + std::string(problem));
}

const Value& view(const Value& value) {
    if (value.kind() == Kind::address && value.target() != nullptr) {
        return *value.target();
    }
    return value;
}

// apply_binary on `left` as the caller holds it: copied (one more reference) only for
// an Int256 or UInt256, whose result wide_binary writes into left's cell when that is
// unshared, moved when the caller handed it over; any other kind is read in place.
template <typename Left>
Value binary_of(const ir::Instruction& instruction, Left&& left, const Value& right) {
    if (is_wide(left.kind())) {
        return wide_binary(instruction, Value(std::forward<Left>(left)), right);  // vm_wide.cpp
    }
    if (left.kind() != right.kind()) {
        fault("operands of different types");
    }
    switch (instruction.op) {
        case Op::add:
        case Op::sub:
        case Op::mul:
        case Op::div:
        case Op::rem:
            if (left.kind() == Kind::float64) {
                return float_binary(instruction.op, left.real(), right.real());
            }
            return settle(exact_binary(instruction.op, left, right), instruction.span);
        case Op::bit_and:
        case Op::bit_or:
        case Op::bit_xor:
        case Op::shl:
        case Op::shr:
            return settle(bitwise(instruction.op, left, right), instruction.span);
        default:
            fault("not a binary operator");
    }
}

Value apply_binary(const ir::Instruction& instruction, const Value& left, const Value& right) {
    return binary_of(instruction, left, right);
}

Value apply_binary(const ir::Instruction& instruction, Value&& left, const Value& right) {
    return binary_of(instruction, std::move(left), right);
}

Value apply_unary(const ir::Instruction& instruction, Value&& operand) {
    if (is_wide(operand.kind())) {
        return wide_unary(instruction, std::move(operand));  // vm_wide.cpp
    }
    switch (instruction.op) {
        case Op::neg:
            if (operand.kind() == Kind::float64) {
                return make_float(-operand.real());
            }
            return settle(negate_exact(operand), instruction.span);
        case Op::bit_not:
            if (operand.kind() != Kind::uint64) {
                fault("~ needs UInt64");
            }
            return make_unsigned(~operand.natural());
        case Op::logic_not:
            if (operand.kind() != Kind::boolean) {
                fault("! needs Bool");
            }
            return make_bool(!operand.flag());
        default:
            fault("not a unary operator");
    }
}

// Exactly std::to_chars(first, last, value), except that every NaN is `nan`
// (reference §4.6); infinities come out as `inf` and `-inf`.
std::string float_to_string(double value) {
    if (std::isnan(value)) {
        return "nan";
    }
    std::array<char, 64> buffer{};
    const auto [end, error] = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
    if (error != std::errc{}) {
        fault("Float64 does not fit the to_chars buffer");
    }
    return std::string(buffer.data(), end);
}

// Built-ins are grouped by their declaration order in ir::Builtin. Each family reads
// its operands where they lie (vm.hpp): no copy or relocation out and back (VM-15).
Value builtin_in_place(const ir::Instruction& instruction, Value* operands,
                       const ir::Module& module) {
    const Builtin builtin = instruction.builtin;
    if (builtin <= Builtin::is_ascii_space) {
        return numeric_builtin(instruction, operands);
    }
    if (builtin <= Builtin::string_to_float64) {
        return string_builtin(instruction, operands);
    }
    if (builtin <= Builtin::string_trim || builtin == Builtin::vector_join) {
        return text_builtin(instruction, operands);
    }
    if (builtin <= Builtin::shared_clone) {
        return container_builtin(instruction, operands, module);
    }
    if (builtin <= Builtin::dictionary_key_at) {
        return collection_builtin(instruction, operands);
    }
    fault("host built-ins run in the machine");
}

}  // namespace azri::vm_detail
