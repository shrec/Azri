#pragma once

// AZRI's 256-bit integers, the C++ core (INT-1; the language card wires them into
// AZRI). UInt256 and Int256 are four 64-bit limbs, least significant first; Int256 is
// two's complement in the same limbs. Every operation is noexcept, allocates nothing
// and reports a Status with its result, one to one with the Int64/UInt64 rules of
// reference §6.2: overflow -> AZ-P0001, divide_by_zero -> AZ-P0002,
// shift_range -> AZ-P0008.
//
// The limb primitives are add64, sub64 and mulhi64 of UltrafastSecp256k1
// (third_party/ultrafast/arith64.hpp). add, sub, compare, equality and the bitwise
// operations are forced-inline straight-line carry chains here; mul and div take
// their 64-bit fast paths here and call wide_int.cpp for the general case; parse,
// to_string and to_double live in wide_int.cpp.
//
// The value of a failed operation: add, sub, mul and neg report overflow with the
// result modulo 2^256 (two's complement for Int256); div, rem and the shifts report
// their failure with zero.

#include <array>
#include <compare>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <type_traits>

#include "ultrafast/arith64.hpp"

namespace azri::wide {

enum class Status : std::uint8_t { ok, overflow, divide_by_zero, shift_range };

struct UInt256 {
    std::uint64_t limb[4]{};  // least significant first

    [[nodiscard]] static constexpr UInt256 from_uint64(std::uint64_t value) noexcept {
        return UInt256{{value, 0, 0, 0}};
    }
};

struct Int256 {
    std::uint64_t limb[4]{};  // two's complement, least significant first

    [[nodiscard]] static constexpr Int256 from_int64(std::int64_t value) noexcept {
        const std::uint64_t fill = value < 0 ? ~std::uint64_t{0} : std::uint64_t{0};
        return Int256{{static_cast<std::uint64_t>(value), fill, fill, fill}};
    }
    [[nodiscard]] static constexpr Int256 from_int32(std::int32_t value) noexcept {
        return from_int64(value);
    }
    [[nodiscard]] static constexpr Int256 from_uint64(std::uint64_t value) noexcept {
        return Int256{{value, 0, 0, 0}};
    }
};

static_assert(sizeof(UInt256) == 32 && std::is_trivially_copyable_v<UInt256>);
static_assert(sizeof(Int256) == 32 && std::is_trivially_copyable_v<Int256>);

inline constexpr std::uint64_t kLimbMax = ~std::uint64_t{0};
inline constexpr std::uint64_t kSignBit = std::uint64_t{1} << 63;
inline constexpr UInt256 kUInt256Max{{kLimbMax, kLimbMax, kLimbMax, kLimbMax}};
inline constexpr Int256 kInt256Max{{kLimbMax, kLimbMax, kLimbMax, kLimbMax >> 1}};
inline constexpr Int256 kInt256Min{{0, 0, 0, kSignBit}};

template <typename T>
struct Result {
    Status status;
    T value;  // see the file comment for its value on failure
};

// Decimal text without allocation: 78 characters hold UInt256 MAX (78 digits) and
// Int256 MIN (77 digits and '-').
struct Decimal {
    std::array<char, 78> text{};
    std::uint8_t length = 0;

    [[nodiscard]] std::string_view view() const noexcept {
        return std::string_view{text.data(), length};
    }
};

namespace detail {

using secp256k1::detail::add64;
using secp256k1::detail::mulhi64;
using secp256k1::detail::sub64;

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#endif
typedef unsigned __int128 u128;  // the 128/64 quotient steps of division
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

using Limbs = std::uint64_t[4];

[[gnu::always_inline]] inline unsigned char add_limbs(const Limbs& a, const Limbs& b,
                                                      Limbs& r) noexcept {
    unsigned char carry = 0;
    r[0] = add64(a[0], b[0], carry);
    r[1] = add64(a[1], b[1], carry);
    r[2] = add64(a[2], b[2], carry);
    r[3] = add64(a[3], b[3], carry);
    return carry;
}

[[gnu::always_inline]] inline unsigned char sub_limbs(const Limbs& a, const Limbs& b,
                                                      Limbs& r) noexcept {
    unsigned char borrow = 0;
    r[0] = sub64(a[0], b[0], borrow);
    r[1] = sub64(a[1], b[1], borrow);
    r[2] = sub64(a[2], b[2], borrow);
    r[3] = sub64(a[3], b[3], borrow);
    return borrow;
}

[[gnu::always_inline]] inline bool limbs_equal(const Limbs& a, const Limbs& b) noexcept {
    return ((a[0] ^ b[0]) | (a[1] ^ b[1]) | (a[2] ^ b[2]) | (a[3] ^ b[3])) == 0;
}

// Unsigned order from one borrow chain: a borrow out means a < b, and the
// difference is zero exactly when a == b.
[[gnu::always_inline]] inline std::strong_ordering compare_limbs(const Limbs& a,
                                                                 const Limbs& b) noexcept {
    Limbs diff;
    if (sub_limbs(a, b, diff) != 0) {
        return std::strong_ordering::less;
    }
    return (diff[0] | diff[1] | diff[2] | diff[3]) == 0 ? std::strong_ordering::equal
                                                        : std::strong_ordering::greater;
}

[[gnu::always_inline]] inline bool is_zero(UInt256 a) noexcept {
    return (a.limb[0] | a.limb[1] | a.limb[2] | a.limb[3]) == 0;
}

[[gnu::always_inline]] inline bool fits_uint64(UInt256 a) noexcept {
    return (a.limb[1] | a.limb[2] | a.limb[3]) == 0;
}

[[gnu::always_inline]] inline bool is_negative(Int256 a) noexcept {
    return (a.limb[3] >> 63) != 0;
}

[[gnu::always_inline]] inline UInt256 bits_of(Int256 a) noexcept {
    return UInt256{{a.limb[0], a.limb[1], a.limb[2], a.limb[3]}};
}

[[gnu::always_inline]] inline Int256 signed_of(UInt256 a) noexcept {
    return Int256{{a.limb[0], a.limb[1], a.limb[2], a.limb[3]}};
}

// 0 - a modulo 2^256.
[[gnu::always_inline]] inline UInt256 negate(UInt256 a) noexcept {
    const Limbs zero{0, 0, 0, 0};
    UInt256 r;
    sub_limbs(zero, a.limb, r.limb);
    return r;
}

// |a| as UInt256; |MIN| is 2^255.
[[gnu::always_inline]] inline UInt256 magnitude(Int256 a) noexcept {
    return is_negative(a) ? negate(bits_of(a)) : bits_of(a);
}

struct DivMod {
    UInt256 quotient;
    UInt256 remainder;
};

// The 4x4 schoolbook product for operands that do not both fit in 64 bits
// (wide_int.cpp): the product modulo 2^256, overflow when it reaches 2^256.
[[nodiscard]] Result<UInt256> mul_general(UInt256 a, UInt256 b) noexcept;

// Knuth's Algorithm D (wide_int.cpp) for a divisor of two or more limbs, a >= b.
[[nodiscard]] DivMod divmod_general(UInt256 a, UInt256 b) noexcept;

// Division by a nonzero 64-bit divisor, one 128/64 step per limb.
[[gnu::always_inline]] inline DivMod divmod_small(UInt256 a, std::uint64_t d) noexcept {
    DivMod out{};
    std::uint64_t rem = 0;
    for (int i = 3; i >= 0; --i) {
        if (rem == 0) {
            out.quotient.limb[i] = a.limb[i] / d;
            rem = a.limb[i] - out.quotient.limb[i] * d;
            continue;
        }
        const u128 num = (static_cast<u128>(rem) << 64) | a.limb[i];
        const u128 q = num / d;
        out.quotient.limb[i] = static_cast<std::uint64_t>(q);
        rem = static_cast<std::uint64_t>(num - q * d);
    }
    out.remainder.limb[0] = rem;
    return out;
}

// Unsigned quotient and remainder; b is nonzero.
[[gnu::always_inline]] inline DivMod divmod(UInt256 a, UInt256 b) noexcept {
    if (fits_uint64(b)) {
        return divmod_small(a, b.limb[0]);
    }
    if (compare_limbs(a.limb, b.limb) < 0) {
        return DivMod{UInt256{}, a};
    }
    return divmod_general(a, b);
}

[[gnu::always_inline]] inline std::uint64_t mix64(std::uint64_t x) noexcept {
    x = (x ^ (x >> 30)) * std::uint64_t{0xbf58476d1ce4e5b9};
    x = (x ^ (x >> 27)) * std::uint64_t{0x94d049bb133111eb};
    return x ^ (x >> 31);
}

}  // namespace detail

// ---- add, sub, neg ---------------------------------------------------------------

[[nodiscard, gnu::always_inline]] inline Result<UInt256> add(UInt256 a, UInt256 b) noexcept {
    UInt256 r;
    const unsigned char carry = detail::add_limbs(a.limb, b.limb, r.limb);
    return {carry != 0 ? Status::overflow : Status::ok, r};
}

[[nodiscard, gnu::always_inline]] inline Result<Int256> add(Int256 a, Int256 b) noexcept {
    Int256 r;
    detail::add_limbs(a.limb, b.limb, r.limb);
    // Overflow: both operands have one sign and the result the other.
    const std::uint64_t flipped = (a.limb[3] ^ r.limb[3]) & (b.limb[3] ^ r.limb[3]);
    return {(flipped >> 63) != 0 ? Status::overflow : Status::ok, r};
}

[[nodiscard, gnu::always_inline]] inline Result<UInt256> sub(UInt256 a, UInt256 b) noexcept {
    UInt256 r;
    const unsigned char borrow = detail::sub_limbs(a.limb, b.limb, r.limb);
    return {borrow != 0 ? Status::overflow : Status::ok, r};
}

[[nodiscard, gnu::always_inline]] inline Result<Int256> sub(Int256 a, Int256 b) noexcept {
    Int256 r;
    detail::sub_limbs(a.limb, b.limb, r.limb);
    // Overflow: the operands differ in sign and the result's sign is not a's.
    const std::uint64_t flipped = (a.limb[3] ^ b.limb[3]) & (a.limb[3] ^ r.limb[3]);
    return {(flipped >> 63) != 0 ? Status::overflow : Status::ok, r};
}

[[nodiscard, gnu::always_inline]] inline Result<Int256> neg(Int256 a) noexcept {
    const Int256 r = detail::signed_of(detail::negate(detail::bits_of(a)));
    const bool is_min = detail::limbs_equal(a.limb, kInt256Min.limb);
    return {is_min ? Status::overflow : Status::ok, r};
}

// ---- compare and equality --------------------------------------------------------

[[nodiscard, gnu::always_inline]] inline std::strong_ordering compare(UInt256 a,
                                                                     UInt256 b) noexcept {
    return detail::compare_limbs(a.limb, b.limb);
}

// Signed order: flipping both sign bits turns it into the unsigned order.
[[nodiscard, gnu::always_inline]] inline std::strong_ordering compare(Int256 a,
                                                                     Int256 b) noexcept {
    const detail::Limbs x{a.limb[0], a.limb[1], a.limb[2], a.limb[3] ^ kSignBit};
    const detail::Limbs y{b.limb[0], b.limb[1], b.limb[2], b.limb[3] ^ kSignBit};
    return detail::compare_limbs(x, y);
}

[[nodiscard, gnu::always_inline]] inline bool equal(UInt256 a, UInt256 b) noexcept {
    return detail::limbs_equal(a.limb, b.limb);
}

[[nodiscard, gnu::always_inline]] inline bool equal(Int256 a, Int256 b) noexcept {
    return detail::limbs_equal(a.limb, b.limb);
}

[[gnu::always_inline]] inline bool operator==(UInt256 a, UInt256 b) noexcept {
    return equal(a, b);
}

[[gnu::always_inline]] inline bool operator==(Int256 a, Int256 b) noexcept {
    return equal(a, b);
}

[[gnu::always_inline]] inline std::strong_ordering operator<=>(UInt256 a, UInt256 b) noexcept {
    return compare(a, b);
}

[[gnu::always_inline]] inline std::strong_ordering operator<=>(Int256 a, Int256 b) noexcept {
    return compare(a, b);
}

// ---- UInt256 bitwise operations and shifts ---------------------------------------

[[nodiscard, gnu::always_inline]] inline UInt256 bit_and(UInt256 a, UInt256 b) noexcept {
    return UInt256{{a.limb[0] & b.limb[0], a.limb[1] & b.limb[1], a.limb[2] & b.limb[2],
                    a.limb[3] & b.limb[3]}};
}

[[nodiscard, gnu::always_inline]] inline UInt256 bit_or(UInt256 a, UInt256 b) noexcept {
    return UInt256{{a.limb[0] | b.limb[0], a.limb[1] | b.limb[1], a.limb[2] | b.limb[2],
                    a.limb[3] | b.limb[3]}};
}

[[nodiscard, gnu::always_inline]] inline UInt256 bit_xor(UInt256 a, UInt256 b) noexcept {
    return UInt256{{a.limb[0] ^ b.limb[0], a.limb[1] ^ b.limb[1], a.limb[2] ^ b.limb[2],
                    a.limb[3] ^ b.limb[3]}};
}

[[nodiscard, gnu::always_inline]] inline UInt256 bit_not(UInt256 a) noexcept {
    return UInt256{{~a.limb[0], ~a.limb[1], ~a.limb[2], ~a.limb[3]}};
}

// a << amount; bits shifted out are dropped; 256 or more is shift_range.
[[nodiscard, gnu::always_inline]] inline Result<UInt256> shl(UInt256 a,
                                                            std::uint64_t amount) noexcept {
    if (amount >= 256) {
        return {Status::shift_range, UInt256{}};
    }
    const unsigned words = static_cast<unsigned>(amount >> 6);
    const unsigned bits = static_cast<unsigned>(amount & 63);
    UInt256 r;
    for (unsigned i = words; i < 4; ++i) {
        const unsigned src = i - words;
        std::uint64_t v = a.limb[src] << bits;
        if (bits != 0 && src != 0) {
            v |= a.limb[src - 1] >> (64 - bits);
        }
        r.limb[i] = v;
    }
    return {Status::ok, r};
}

// Logical a >> amount; 256 or more is shift_range.
[[nodiscard, gnu::always_inline]] inline Result<UInt256> shr(UInt256 a,
                                                            std::uint64_t amount) noexcept {
    if (amount >= 256) {
        return {Status::shift_range, UInt256{}};
    }
    const unsigned words = static_cast<unsigned>(amount >> 6);
    const unsigned bits = static_cast<unsigned>(amount & 63);
    UInt256 r;
    for (unsigned i = 0; i + words < 4; ++i) {
        const unsigned src = i + words;
        std::uint64_t v = a.limb[src] >> bits;
        if (bits != 0 && src + 1 < 4) {
            v |= a.limb[src + 1] << (64 - bits);
        }
        r.limb[i] = v;
    }
    return {Status::ok, r};
}

// ---- mul ---------------------------------------------------------------------------

[[nodiscard, gnu::always_inline]] inline Result<UInt256> mul(UInt256 a, UInt256 b) noexcept {
    if (detail::fits_uint64(a) && detail::fits_uint64(b)) {
        const std::uint64_t x = a.limb[0];
        const std::uint64_t y = b.limb[0];
        return {Status::ok, UInt256{{x * y, detail::mulhi64(x, y), 0, 0}}};
    }
    return detail::mul_general(a, b);
}

// The product of the magnitudes, with the sign applied; it overflows past 2^255 - 1
// for a positive product and past 2^255 for a negative one.
[[nodiscard, gnu::always_inline]] inline Result<Int256> mul(Int256 a, Int256 b) noexcept {
    const bool negative = detail::is_negative(a) != detail::is_negative(b);
    const Result<UInt256> p = mul(detail::magnitude(a), detail::magnitude(b));
    const UInt256 m = p.value;
    bool overflow = p.status != Status::ok;
    if (!overflow && (m.limb[3] >> 63) != 0) {
        const bool exactly_min = m.limb[3] == kSignBit && (m.limb[0] | m.limb[1] | m.limb[2]) == 0;
        overflow = !(negative && exactly_min);
    }
    const Int256 r = detail::signed_of(negative ? detail::negate(m) : m);
    return {overflow ? Status::overflow : Status::ok, r};
}

// ---- div and rem -------------------------------------------------------------------

[[nodiscard, gnu::always_inline]] inline Result<UInt256> div(UInt256 a, UInt256 b) noexcept {
    if (detail::is_zero(b)) {
        return {Status::divide_by_zero, UInt256{}};
    }
    return {Status::ok, detail::divmod(a, b).quotient};
}

[[nodiscard, gnu::always_inline]] inline Result<UInt256> rem(UInt256 a, UInt256 b) noexcept {
    if (detail::is_zero(b)) {
        return {Status::divide_by_zero, UInt256{}};
    }
    return {Status::ok, detail::divmod(a, b).remainder};
}

namespace detail {

// Truncating signed division of magnitudes; MIN / -1 and MIN % -1 overflow.
[[gnu::always_inline]] inline Result<DivMod> signed_divmod(Int256 a, Int256 b) noexcept {
    if (is_zero(bits_of(b))) {
        return {Status::divide_by_zero, DivMod{}};
    }
    const Int256 minus_one = Int256::from_int64(-1);
    if (limbs_equal(a.limb, kInt256Min.limb) && limbs_equal(b.limb, minus_one.limb)) {
        return {Status::overflow, DivMod{}};
    }
    const DivMod m = divmod(magnitude(a), magnitude(b));
    const bool negative_quotient = is_negative(a) != is_negative(b);
    return {Status::ok, DivMod{negative_quotient ? negate(m.quotient) : m.quotient,
                               is_negative(a) ? negate(m.remainder) : m.remainder}};
}

}  // namespace detail

// Truncates toward zero.
[[nodiscard, gnu::always_inline]] inline Result<Int256> div(Int256 a, Int256 b) noexcept {
    const Result<detail::DivMod> r = detail::signed_divmod(a, b);
    return {r.status, detail::signed_of(r.value.quotient)};
}

// Takes the dividend's sign.
[[nodiscard, gnu::always_inline]] inline Result<Int256> rem(Int256 a, Int256 b) noexcept {
    const Result<detail::DivMod> r = detail::signed_divmod(a, b);
    return {r.status, detail::signed_of(r.value.remainder)};
}

// ---- conversions ---------------------------------------------------------------------

[[nodiscard]] constexpr std::optional<UInt256> checked_uint256_from_int64(
    std::int64_t value) noexcept {
    if (value < 0) {
        return std::nullopt;
    }
    return UInt256::from_uint64(static_cast<std::uint64_t>(value));
}

[[nodiscard]] inline std::optional<std::uint64_t> to_uint64(UInt256 a) noexcept {
    if (!detail::fits_uint64(a)) {
        return std::nullopt;
    }
    return a.limb[0];
}

[[nodiscard]] inline std::optional<std::int64_t> to_int64(UInt256 a) noexcept {
    if (!detail::fits_uint64(a) || a.limb[0] > kLimbMax >> 1) {
        return std::nullopt;
    }
    return static_cast<std::int64_t>(a.limb[0]);
}

[[nodiscard]] inline std::optional<std::int32_t> to_int32(UInt256 a) noexcept {
    constexpr auto high = static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max());
    if (!detail::fits_uint64(a) || a.limb[0] > high) {
        return std::nullopt;
    }
    return static_cast<std::int32_t>(a.limb[0]);
}

[[nodiscard]] inline std::optional<std::uint64_t> to_uint64(Int256 a) noexcept {
    return to_uint64(detail::bits_of(a));
}

// Fits in Int64 when limbs 1..3 are the sign extension of limb 0.
[[nodiscard]] inline std::optional<std::int64_t> to_int64(Int256 a) noexcept {
    const std::uint64_t fill = (a.limb[0] >> 63) != 0 ? kLimbMax : 0;
    if (a.limb[1] != fill || a.limb[2] != fill || a.limb[3] != fill) {
        return std::nullopt;
    }
    return static_cast<std::int64_t>(a.limb[0]);
}

[[nodiscard]] inline std::optional<std::int32_t> to_int32(Int256 a) noexcept {
    const std::optional<std::int64_t> v = to_int64(a);
    if (!v || *v < std::numeric_limits<std::int32_t>::min() ||
        *v > std::numeric_limits<std::int32_t>::max()) {
        return std::nullopt;
    }
    return static_cast<std::int32_t>(*v);
}

[[nodiscard]] inline std::optional<UInt256> to_uint256(Int256 a) noexcept {
    if (detail::is_negative(a)) {
        return std::nullopt;
    }
    return detail::bits_of(a);
}

[[nodiscard]] inline std::optional<Int256> to_int256(UInt256 a) noexcept {
    if ((a.limb[3] >> 63) != 0) {
        return std::nullopt;
    }
    return detail::signed_of(a);
}

// ---- hash, text, Float64 -----------------------------------------------------------

// A 64-bit hash of the limbs, the same on every platform (for Dictionary keys).
[[nodiscard, gnu::always_inline]] inline std::uint64_t hash(UInt256 a) noexcept {
    std::uint64_t h = detail::mix64(a.limb[0] ^ std::uint64_t{0x9e3779b97f4a7c15});
    h = detail::mix64(h ^ a.limb[1]);
    h = detail::mix64(h ^ a.limb[2]);
    return detail::mix64(h ^ a.limb[3]);
}

[[nodiscard, gnu::always_inline]] inline std::uint64_t hash(Int256 a) noexcept {
    return hash(detail::bits_of(a));
}

// Decimal digits; Int256 with a leading '-' when negative.
[[nodiscard]] Decimal to_string(UInt256 a) noexcept;
[[nodiscard]] Decimal to_string(Int256 a) noexcept;

// The whole text must match [0-9]+ (UInt256) or -?[0-9]+ (Int256); std::nullopt when
// it is malformed or out of range.
[[nodiscard]] std::optional<UInt256> parse_uint256(std::string_view text) noexcept;
[[nodiscard]] std::optional<Int256> parse_int256(std::string_view text) noexcept;
// The digits of an INT literal without its prefix (reference §1.4): base 10, 16 (0-9,
// a-f, A-F) or 2, at least one; std::nullopt when malformed or 2^256 or more.
[[nodiscard]] std::optional<UInt256> parse_uint256_digits(std::string_view digits,
                                                          unsigned base) noexcept;

// The nearest Float64, ties to even (Float64.round_from).
[[nodiscard]] double to_double(UInt256 a) noexcept;
[[nodiscard]] double to_double(Int256 a) noexcept;

}  // namespace azri::wide
