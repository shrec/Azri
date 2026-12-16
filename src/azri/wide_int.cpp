#include "azri/wide_int.hpp"

#include <bit>
#include <cmath>
#include <cstddef>

// The rare paths of AZRI's 256-bit integers (src/azri/wide_int.hpp): the general 4x4
// product, Knuth's Algorithm D, decimal text and the Float64 conversion.
namespace azri::wide {
namespace detail {

namespace {

constexpr std::uint64_t kTen19 = 10'000'000'000'000'000'000u;  // 10^19 < 2^64

// Adds the partial product hi:lo at limb k of r; a carry or high word past limb 3
// sets overflow.
void add_product(Limbs& r, int k, std::uint64_t lo, std::uint64_t hi, bool& overflow) noexcept {
    unsigned char carry = 0;
    r[k] = add64(r[k], lo, carry);
    if (k == 3) {
        overflow = overflow || hi != 0 || carry != 0;
        return;
    }
    r[k + 1] = add64(r[k + 1], hi, carry);
    for (int i = k + 2; i < 4; ++i) {
        r[i] = add64(r[i], 0, carry);
    }
    overflow = overflow || carry != 0;
}

// The number of significant limbs of a value of at least 2^64.
int wide_limbs(const Limbs& v) noexcept {
    if (v[3] != 0) {
        return 4;
    }
    return v[2] != 0 ? 3 : 2;
}

// dst[0..count-1] = src[0..count-1] << shift (0..63); the bits shifted out of the top
// limb are the caller's.
void shift_left(const std::uint64_t* src, int count, int shift, std::uint64_t* dst) noexcept {
    for (int i = count - 1; i > 0; --i) {
        dst[i] = shift == 0 ? src[i] : (src[i] << shift) | (src[i - 1] >> (64 - shift));
    }
    dst[0] = src[0] << shift;
}

// One step of Algorithm D: divides u[0..n] by the normalized divisor v[0..n-1] (top bit
// set, n >= 2), leaves the remainder in u[0..n-1] and returns the quotient limb.
std::uint64_t quotient_step(std::uint64_t* u, const std::uint64_t* v, int n) noexcept {
    const std::uint64_t top = v[n - 1];
    const u128 num = (static_cast<u128>(u[n]) << 64) | u[n - 1];
    u128 qhat = num / top;
    u128 rhat = num - qhat * top;
    // D3: with the second divisor limb, qhat becomes exact or one too large.
    while (qhat > kLimbMax || qhat * v[n - 2] > ((rhat << 64) | u[n - 2])) {
        --qhat;
        rhat += top;
        if (rhat > kLimbMax) {
            break;
        }
    }
    // D4: u -= qhat * v.
    const auto q = static_cast<std::uint64_t>(qhat);
    std::uint64_t carry = 0;
    unsigned char borrow = 0;
    for (int i = 0; i < n; ++i) {
        unsigned char c = 0;
        const std::uint64_t lo = add64(q * v[i], carry, c);
        carry = mulhi64(q, v[i]) + c;
        u[i] = sub64(u[i], lo, borrow);
    }
    u[n] = sub64(u[n], carry, borrow);
    if (borrow == 0) {
        return q;
    }
    // D6: qhat was one too large; add v back (the carry out cancels the borrow).
    unsigned char c = 0;
    for (int i = 0; i < n; ++i) {
        u[i] = add64(u[i], v[i], c);
    }
    u[n] = add64(u[n], 0, c);
    return q - 1;
}

// Decimal digits of a, 10^19 per division; five chunks of 19 digits cover 2^256.
Decimal format(UInt256 a, bool negative) noexcept {
    char digits[95]{};
    int start = 95;
    do {
        const DivMod qr = divmod_small(a, kTen19);
        std::uint64_t chunk = qr.remainder.limb[0];
        for (int d = 0; d < 19; ++d) {
            digits[--start] = static_cast<char>('0' + chunk % 10);
            chunk /= 10;
        }
        a = qr.quotient;
    } while (!is_zero(a));
    while (start < 94 && digits[start] == '0') {
        ++start;
    }
    Decimal out;
    std::size_t length = 0;
    if (negative) {
        out.text[length++] = '-';
    }
    for (int i = start; i < 95; ++i) {
        out.text[length++] = digits[i];
    }
    out.length = static_cast<std::uint8_t>(length);
    return out;
}

// value = value * scale + chunk; false when the result reaches 2^256.
bool scale_and_add(UInt256& value, std::uint64_t scale, std::uint64_t chunk) noexcept {
    std::uint64_t carry = chunk;
    for (int i = 0; i < 4; ++i) {
        unsigned char c = 0;
        const std::uint64_t lo = add64(value.limb[i] * scale, carry, c);
        carry = mulhi64(value.limb[i], scale) + c;
        value.limb[i] = lo;
    }
    return carry == 0;
}

// The value of a whole string of decimal digits, up to 19 digits per step.
std::optional<UInt256> parse_digits(std::string_view digits) noexcept {
    if (digits.empty()) {
        return std::nullopt;
    }
    UInt256 value;
    std::size_t i = 0;
    while (i < digits.size()) {
        std::uint64_t chunk = 0;
        std::uint64_t scale = 1;
        for (int d = 0; d < 19 && i < digits.size(); ++d, ++i) {
            const char ch = digits[i];
            if (ch < '0' || ch > '9') {
                return std::nullopt;
            }
            chunk = chunk * 10 + static_cast<std::uint64_t>(ch - '0');
            scale *= 10;
        }
        if (!scale_and_add(value, scale, chunk)) {
            return std::nullopt;
        }
    }
    return value;
}

}  // namespace

Result<UInt256> mul_general(UInt256 a, UInt256 b) noexcept {
    const Limbs& x = a.limb;
    const Limbs& y = b.limb;
    // A partial product at limb i + j >= 4 is at least 2^256 when it is nonzero, so
    // only its operands are tested; the others are summed with mulhi64 high words.
    bool overflow = (x[1] != 0 && y[3] != 0) || (x[2] != 0 && (y[2] | y[3]) != 0) ||
                    (x[3] != 0 && (y[1] | y[2] | y[3]) != 0);
    UInt256 r;
    for (int i = 0; i < 4; ++i) {
        if (x[i] == 0) {
            continue;
        }
        for (int j = 0; i + j < 4; ++j) {
            add_product(r.limb, i + j, x[i] * y[j], mulhi64(x[i], y[j]), overflow);
        }
    }
    return {overflow ? Status::overflow : Status::ok, r};
}

// Knuth, TAOCP vol. 2, 4.3.1, Algorithm D on 64-bit limbs; b has two or more limbs and
// a >= b.
DivMod divmod_general(UInt256 a, UInt256 b) noexcept {
    const int n = wide_limbs(b.limb);
    const int m = wide_limbs(a.limb);
    // D1: normalize so the divisor's top bit is set.
    const int shift = std::countl_zero(b.limb[n - 1]);
    std::uint64_t v[4] = {0, 0, 0, 0};
    std::uint64_t u[5] = {0, 0, 0, 0, 0};
    shift_left(b.limb, n, shift, v);
    shift_left(a.limb, m, shift, u);
    u[m] = shift == 0 ? 0 : a.limb[m - 1] >> (64 - shift);
    DivMod out{};
    for (int j = m - n; j >= 0; --j) {
        out.quotient.limb[j] = quotient_step(u + j, v, n);
    }
    // D8: the remainder is u[0..n-1] shifted back.
    for (int i = 0; i < n; ++i) {
        out.remainder.limb[i] = shift == 0 ? u[i] : (u[i] >> shift) | (u[i + 1] << (64 - shift));
    }
    return out;
}

}  // namespace detail

Decimal to_string(UInt256 a) noexcept {
    return detail::format(a, false);
}

Decimal to_string(Int256 a) noexcept {
    return detail::format(detail::magnitude(a), detail::is_negative(a));
}

std::optional<UInt256> parse_uint256(std::string_view text) noexcept {
    return detail::parse_digits(text);
}

std::optional<Int256> parse_int256(std::string_view text) noexcept {
    const bool negative = !text.empty() && text.front() == '-';
    if (negative) {
        text.remove_prefix(1);
    }
    const std::optional<UInt256> m = detail::parse_digits(text);
    if (!m) {
        return std::nullopt;
    }
    if ((m->limb[3] >> 63) != 0) {
        // A magnitude of 2^255 or more: only -2^255 (MIN) fits.
        const bool exactly_min =
            m->limb[3] == kSignBit && (m->limb[0] | m->limb[1] | m->limb[2]) == 0;
        if (!negative || !exactly_min) {
            return std::nullopt;
        }
    }
    return detail::signed_of(negative ? detail::negate(*m) : *m);
}

// Chunks of as many digits as stay below 2^64 (19 decimal, 15 hex, 63 binary), each
// folded in by scale_and_add, as parse_digits does for decimal text.
std::optional<UInt256> parse_uint256_digits(std::string_view digits, unsigned base) noexcept {
    if (digits.empty() || (base != 2 && base != 10 && base != 16)) {
        return std::nullopt;
    }
    const int per_chunk = base == 10 ? 19 : (base == 16 ? 15 : 63);
    UInt256 value;
    std::size_t i = 0;
    while (i < digits.size()) {
        std::uint64_t chunk = 0;
        std::uint64_t scale = 1;
        for (int d = 0; d < per_chunk && i < digits.size(); ++d, ++i) {
            const char ch = digits[i];
            unsigned digit = base;
            if (ch >= '0' && ch <= '9') {
                digit = static_cast<unsigned>(ch - '0');
            } else if (ch >= 'a' && ch <= 'f') {
                digit = static_cast<unsigned>(ch - 'a') + 10;
            } else if (ch >= 'A' && ch <= 'F') {
                digit = static_cast<unsigned>(ch - 'A') + 10;
            }
            if (digit >= base) {
                return std::nullopt;
            }
            chunk = chunk * base + digit;
            scale *= base;
        }
        if (!detail::scale_and_add(value, scale, chunk)) {
            return std::nullopt;
        }
    }
    return value;
}

// The 64 bits from the leading 1 down, with bit 0 set when any lower bit is: bit 0
// lies below the rounding bit (bit 10), so the hardware's nearest-even conversion of
// those 64 bits rounds as the whole value would, and ldexp scales exactly.
double to_double(UInt256 a) noexcept {
    if (detail::fits_uint64(a)) {
        return static_cast<double>(a.limb[0]);
    }
    const int top_limb = detail::wide_limbs(a.limb) - 1;
    const int top_bit = 64 * top_limb + 63 - std::countl_zero(a.limb[top_limb]);
    const int shift = top_bit - 63;
    const UInt256 high = shr(a, static_cast<std::uint64_t>(shift)).value;
    std::uint64_t bits = high.limb[0];
    if (!equal(shl(high, static_cast<std::uint64_t>(shift)).value, a)) {
        bits |= 1;
    }
    return std::ldexp(static_cast<double>(bits), shift);
}

double to_double(Int256 a) noexcept {
    const double m = to_double(detail::magnitude(a));
    return detail::is_negative(a) ? -m : m;
}

}  // namespace azri::wide
