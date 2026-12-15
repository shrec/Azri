#include <algorithm>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

#include <doctest.h>

#include "azri/wide_int.hpp"

// AZRI's 256-bit integers (src/azri/wide_int.hpp): known answers, cross-checks against
// __int128 for operands that fit in 127 bits, identities over the full range, the
// add-back step of Algorithm D and the exact overflow boundary of every operation.

namespace wide = azri::wide;
using wide::Int256;
using wide::Status;
using wide::UInt256;

namespace doctest {
// Failed checks print both types in decimal.
template <typename T>
    requires std::is_same_v<T, UInt256> || std::is_same_v<T, Int256>
struct StringMaker<T> {
    static String convert(const T& value) {
        return String(std::string(wide::to_string(value).view()).c_str());
    }
};
}  // namespace doctest

namespace {

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#endif
typedef unsigned __int128 u128;
typedef __int128 i128;
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

constexpr std::uint64_t kMax64 = ~std::uint64_t{0};
constexpr std::uint64_t kTop = std::uint64_t{1} << 63;
constexpr int kCases = 100000;  // seeded cases per operation

// Both types are 32 trivially copyable bytes (static_asserts in the header).
UInt256 U(std::uint64_t l0, std::uint64_t l1 = 0, std::uint64_t l2 = 0, std::uint64_t l3 = 0) {
    return UInt256{{l0, l1, l2, l3}};
}

Int256 I(std::uint64_t l0, std::uint64_t l1 = 0, std::uint64_t l2 = 0, std::uint64_t l3 = 0) {
    return Int256{{l0, l1, l2, l3}};
}

Int256 S(std::int64_t value) { return Int256::from_int64(value); }

UInt256 from_u128(u128 v) { return U(static_cast<std::uint64_t>(v), static_cast<std::uint64_t>(v >> 64)); }

Int256 from_i128(i128 v) {
    const auto bits = static_cast<u128>(v);
    const std::uint64_t fill = v < 0 ? kMax64 : 0;
    return I(static_cast<std::uint64_t>(bits), static_cast<std::uint64_t>(bits >> 64), fill, fill);
}

u128 low128(UInt256 v) { return (static_cast<u128>(v.limb[1]) << 64) | v.limb[0]; }

u128 high128(UInt256 v) { return (static_cast<u128>(v.limb[3]) << 64) | v.limb[2]; }

UInt256 bits_of(Int256 v) { return U(v.limb[0], v.limb[1], v.limb[2], v.limb[3]); }

// |v| (|MIN| = 2^255), through UInt256's subtraction modulo 2^256.
UInt256 mag(Int256 v) {
    return (v.limb[3] >> 63) != 0 ? wide::sub(U(0), bits_of(v)).value : bits_of(v);
}

std::string text(UInt256 v) { return std::string(wide::to_string(v).view()); }

std::string text(Int256 v) { return std::string(wide::to_string(v).view()); }

std::string dec(u128 v) {
    std::string out;
    do {
        out.insert(out.begin(), static_cast<char>('0' + static_cast<int>(v % 10)));
        v /= 10;
    } while (v != 0);
    return out;
}

std::string dec(i128 v) {
    return v < 0 ? "-" + dec(u128{0} - static_cast<u128>(v)) : dec(static_cast<u128>(v));
}

template <typename T>
std::strong_ordering order(T a, T b) {
    return a < b ? std::strong_ordering::less
                 : (a > b ? std::strong_ordering::greater : std::strong_ordering::equal);
}

// splitmix64: a seeded generator with the same sequence on every platform.
struct Rng {
    std::uint64_t state;

    std::uint64_t next() {
        state += 0x9e3779b97f4a7c15u;
        std::uint64_t z = state;
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9u;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebu;
        return z ^ (z >> 31);
    }
    int below(int n) { return static_cast<int>(next() % static_cast<std::uint64_t>(n)); }
    // A value below 2^count, count 0..128.
    u128 bits(int count) {
        const std::uint64_t high = next();
        const std::uint64_t low = next();
        const u128 raw = (static_cast<u128>(high) << 64) | low;
        return count == 0 ? u128{0} : raw >> (128 - count);
    }
    u128 u127() { return bits(below(128)); }
    // A magnitude below 2^count (count <= 126) with a random sign.
    i128 signed_bits(int count) {
        const auto m = static_cast<i128>(bits(count));
        return (next() & 1) != 0 ? -m : m;
    }
    i128 i126() { return signed_bits(below(127)); }
    std::uint64_t limb() {
        switch (below(6)) {
            case 0: return 0;
            case 1: return kMax64;
            case 2: return kTop;
            case 3: return kMax64 - 1;
            case 4: return next() >> below(64);
            default: return next();
        }
    }
    // Full-range values with 0..4 significant limbs.
    UInt256 u256() {
        UInt256 v;
        const int count = below(5);
        for (int i = 0; i < count; ++i) {
            v.limb[i] = limb();
        }
        return v;
    }
    Int256 i256() {
        const int count = below(5);
        const std::uint64_t fill = (next() & 1) != 0 ? kMax64 : 0;
        Int256 v = I(fill, fill, fill, fill);
        for (int i = 0; i < count; ++i) {
            v.limb[i] = limb();
        }
        return v;
    }
};

// Counts mismatches and keeps the first, so a loop asserts once.
struct Tally {
    int failures = 0;
    std::string first;

    void fail(const std::string& what) {
        if (failures++ == 0) {
            first = what;
        }
    }
};

void report(const Tally& t) {
    CHECK_MESSAGE(t.failures == 0, t.first.c_str());
}

// The quotient-remainder identity of a nonzero divisor: a == (a/b)*b + a%b, r < b.
bool unsigned_division_holds(UInt256 x, UInt256 y) {
    const UInt256 q = wide::div(x, y).value;
    const UInt256 r = wide::rem(x, y).value;
    const wide::Result<UInt256> qy = wide::mul(q, y);
    const wide::Result<UInt256> back = wide::add(qy.value, r);
    return qy.status == Status::ok && back.status == Status::ok && back.value == x && r < y;
}

}  // namespace

TEST_CASE("wide_int known answers in decimal") {
    const std::string two64 = "18446744073709551616";
    const std::string two128 = "340282366920938463463374607431768211456";
    const std::string two255 =
        "57896044618658097711785492504343953926634992332820282019728792003956564819968";
    const std::string max_u =
        "115792089237316195423570985008687907853269984665640564039457584007913129639935";
    const std::string max_i =
        "57896044618658097711785492504343953926634992332820282019728792003956564819967";
    const std::string square =  // (2^128 - 1)^2 = 2^256 - 2^129 + 1
        "115792089237316195423570985008687907852589419931798687112530834793049593217025";
    CHECK(two64.size() == 20);
    CHECK(two128.size() == 39);
    CHECK(two255.size() == 77);
    CHECK(max_u.size() == 78);
    CHECK(square.size() == 78);

    struct UCase {
        UInt256 value;
        std::string digits;
    };
    const UCase unsigned_cases[] = {
        {U(0), "0"},           {U(1), "1"},          {wide::kUInt256Max, max_u},
        {U(0, 1), two64},      {U(0, 0, 1), two128}, {U(0, 0, 0, kTop), two255},
        {U(1, 0, kMax64 - 1, kMax64), square}};
    for (const UCase& c : unsigned_cases) {
        CHECK(text(c.value) == c.digits);
        CHECK(wide::parse_uint256(c.digits) == c.value);
    }
    struct ICase {
        Int256 value;
        std::string digits;
    };
    const ICase signed_cases[] = {
        {S(0), "0"}, {S(1), "1"}, {S(-1), "-1"}, {wide::kInt256Max, max_i},
        {wide::kInt256Min, "-" + two255}, {I(0, 1), two64}, {I(0, 0, 1), two128},
        {I(0, kMax64, kMax64, kMax64), "-" + two64}};
    for (const ICase& c : signed_cases) {
        CHECK(text(c.value) == c.digits);
        CHECK(wide::parse_int256(c.digits) == c.value);
    }
    const wide::Result<UInt256> squared = wide::mul(U(kMax64, kMax64), U(kMax64, kMax64));
    CHECK(squared.status == Status::ok);
    CHECK(squared.value == U(1, 0, kMax64 - 1, kMax64));
}

TEST_CASE("wide_int known answers for powers of ten") {
    const std::string ten76 = "1" + std::string(76, '0');
    const UInt256 ten19 = U(10'000'000'000'000'000'000u);
    UInt256 power = ten19;  // 10^76 = (10^19)^4
    for (int i = 0; i < 3; ++i) {
        const wide::Result<UInt256> next = wide::mul(power, ten19);
        REQUIRE(next.status == Status::ok);
        power = next.value;
    }
    CHECK(text(power) == ten76);
    CHECK(wide::parse_uint256(ten76) == power);
    const std::optional<Int256> signed_power = wide::to_int256(power);
    REQUIRE(signed_power.has_value());
    CHECK(text(*signed_power) == ten76);
    CHECK(wide::parse_int256("-" + ten76) == wide::neg(*signed_power).value);
    // 10^77 < 2^256 < 10^78, and 2^255 < 10^77.
    const wide::Result<UInt256> ten77 = wide::mul(power, U(10));
    CHECK(ten77.status == Status::ok);
    CHECK(wide::parse_uint256(ten76 + "0") == ten77.value);
    CHECK(wide::mul(ten77.value, U(10)).status == Status::overflow);
    CHECK(!wide::parse_uint256(ten76 + "00"));
    CHECK(!wide::parse_int256(ten76 + "0"));
    CHECK(!wide::to_int256(ten77.value));
}

TEST_CASE("wide_int to Float64 rounds to nearest, ties to even") {
    CHECK(wide::to_double(U(0)) == 0.0);
    CHECK(wide::to_double(S(-3)) == -3.0);
    CHECK(wide::to_double(wide::kUInt256Max) == std::ldexp(1.0, 256));
    CHECK(wide::to_double(U(0, 0, 0, kTop)) == std::ldexp(1.0, 255));
    CHECK(wide::to_double(wide::kInt256Min) == -std::ldexp(1.0, 255));
    CHECK(wide::to_double(wide::kInt256Max) == std::ldexp(1.0, 255));
    CHECK(wide::to_double(U((std::uint64_t{1} << 53) + 1)) == std::ldexp(1.0, 53));
    const double base = std::ldexp(1.0, 200);
    // 2^200 + 2^147 lies half an ulp above 2^200: the tie goes to the even 2^200.
    CHECK(wide::to_double(U(0, 0, std::uint64_t{1} << 19, 256)) == base);
    // One more low bit breaks the tie upward.
    CHECK(wide::to_double(U(1, 0, std::uint64_t{1} << 19, 256)) == base + std::ldexp(1.0, 148));
    // 2^200 + 2^148 + 2^147: a tie with an odd last bit rounds up.
    CHECK(wide::to_double(U(0, 0, std::uint64_t{3} << 19, 256)) == base + std::ldexp(1.0, 149));
}

TEST_CASE("wide_int UInt256 add, sub, mul, div and rem match unsigned __int128") {
    Rng rng{0x5eed0001};
    Tally t;
    for (int i = 0; i < kCases; ++i) {
        const u128 a = rng.u127();
        const u128 b = rng.u127();
        const UInt256 x = from_u128(a);
        const UInt256 y = from_u128(b);
        const auto what = [&](const char* op) { return std::string(op) + " " + dec(a) + ", " + dec(b); };
        const wide::Result<UInt256> s = wide::add(x, y);
        if (s.status != Status::ok || s.value != from_u128(a + b)) {
            t.fail(what("add"));
        }
        const wide::Result<UInt256> d = wide::sub(x, y);
        const std::uint64_t fill = a < b ? kMax64 : 0;
        const u128 diff = a - b;  // modulo 2^128: the low half of the result modulo 2^256
        const UInt256 wrapped = U(static_cast<std::uint64_t>(diff), static_cast<std::uint64_t>(diff >> 64), fill, fill);
        if (d.status != (a < b ? Status::overflow : Status::ok) || d.value != wrapped) {
            t.fail(what("sub"));
        }
        // Operand widths summing to at most 128 bits keep the product within u128.
        const int la = rng.below(128);
        const int lb = std::min(rng.below(129 - la), 127);
        const u128 m = rng.bits(la);
        const u128 n = rng.bits(lb);
        const wide::Result<UInt256> p = wide::mul(from_u128(m), from_u128(n));
        if (p.status != Status::ok || p.value != from_u128(m * n)) {
            t.fail("mul " + dec(m) + ", " + dec(n));
        }
        const wide::Result<UInt256> wide_p = wide::mul(x, y);
        if (wide_p.status != Status::ok || low128(wide_p.value) != a * b) {
            t.fail(what("mul low half"));
        }
        const wide::Result<UInt256> dv = wide::div(x, y);
        const wide::Result<UInt256> rm = wide::rem(x, y);
        if (b == 0) {
            if (dv.status != Status::divide_by_zero || rm.status != Status::divide_by_zero) {
                t.fail(what("div by zero"));
            }
        } else if (dv.status != Status::ok || dv.value != from_u128(a / b) ||
                   rm.status != Status::ok || rm.value != from_u128(a % b)) {
            t.fail(what("div"));
        }
    }
    report(t);
}

TEST_CASE("wide_int UInt256 compare, bitwise ops and shifts match unsigned __int128") {
    Rng rng{0x5eed0002};
    Tally t;
    for (int i = 0; i < kCases; ++i) {
        const u128 a = rng.u127();
        const u128 b = rng.u127();
        const UInt256 x = from_u128(a);
        const UInt256 y = from_u128(b);
        const auto what = [&](const char* op) { return std::string(op) + " " + dec(a) + ", " + dec(b); };
        if (wide::compare(x, y) != order(a, b) || wide::equal(x, y) != (a == b) ||
            !wide::equal(x, from_u128(a))) {
            t.fail(what("compare"));
        }
        if (wide::bit_and(x, y) != from_u128(a & b) || wide::bit_or(x, y) != from_u128(a | b) ||
            wide::bit_xor(x, y) != from_u128(a ^ b)) {
            t.fail(what("bitwise"));
        }
        const UInt256 inverted = wide::bit_not(x);
        if (low128(inverted) != ~a || high128(inverted) != ~u128{0}) {
            t.fail(what("not"));
        }
        const auto k = static_cast<unsigned>(rng.below(256));
        const wide::Result<UInt256> left = wide::shl(x, k);
        const u128 want_low = k < 128 ? a << k : u128{0};
        const u128 want_high = k == 0 ? u128{0} : (k < 128 ? a >> (128 - k) : a << (k - 128));
        if (left.status != Status::ok || low128(left.value) != want_low ||
            high128(left.value) != want_high) {
            t.fail(what("shl") + " by " + std::to_string(k));
        }
        const wide::Result<UInt256> right = wide::shr(x, k);
        if (right.status != Status::ok || right.value != from_u128(k < 128 ? a >> k : u128{0})) {
            t.fail(what("shr") + " by " + std::to_string(k));
        }
    }
    report(t);
}

TEST_CASE("wide_int UInt256 text, Float64 and conversions match unsigned __int128") {
    Rng rng{0x5eed0003};
    Tally t;
    for (int i = 0; i < kCases; ++i) {
        const u128 a = rng.u127();
        const UInt256 x = from_u128(a);
        const std::string digits = dec(a);
        if (text(x) != digits || wide::parse_uint256(digits) != x) {
            t.fail("text " + digits);
        }
        if (wide::to_double(x) != static_cast<double>(a)) {
            t.fail("to_double " + digits);
        }
        const bool fits_u64 = (a >> 64) == 0;
        const std::optional<std::uint64_t> u64 = wide::to_uint64(x);
        const bool fits_i64 = a <= static_cast<u128>(std::numeric_limits<std::int64_t>::max());
        const std::optional<std::int64_t> i64 = wide::to_int64(x);
        const bool fits_i32 = a <= static_cast<u128>(std::numeric_limits<std::int32_t>::max());
        const std::optional<std::int32_t> i32 = wide::to_int32(x);
        if (u64.has_value() != fits_u64 || (fits_u64 && *u64 != static_cast<std::uint64_t>(a)) ||
            i64.has_value() != fits_i64 || (fits_i64 && static_cast<u128>(*i64) != a) ||
            i32.has_value() != fits_i32 || (fits_i32 && static_cast<u128>(*i32) != a)) {
            t.fail("to UInt64, Int64, Int32 " + digits);
        }
        const std::optional<Int256> as_signed = wide::to_int256(x);
        if (!as_signed || bits_of(*as_signed) != x) {
            t.fail("to Int256 " + digits);
        }
    }
    report(t);
}

TEST_CASE("wide_int Int256 add, sub, mul, div, rem and neg match signed __int128") {
    Rng rng{0x5eed0004};
    Tally t;
    for (int i = 0; i < kCases; ++i) {
        const i128 a = rng.i126();
        const i128 b = rng.i126();
        const Int256 x = from_i128(a);
        const Int256 y = from_i128(b);
        const auto what = [&](const char* op) { return std::string(op) + " " + dec(a) + ", " + dec(b); };
        const wide::Result<Int256> s = wide::add(x, y);
        const wide::Result<Int256> d = wide::sub(x, y);
        if (s.status != Status::ok || s.value != from_i128(a + b) || d.status != Status::ok ||
            d.value != from_i128(a - b)) {
            t.fail(what("add, sub"));
        }
        // Magnitude widths summing to at most 126 bits keep the product within i128.
        const int la = rng.below(127);
        const int lb = rng.below(127 - la);
        const i128 m = rng.signed_bits(la);
        const i128 n = rng.signed_bits(lb);
        const wide::Result<Int256> p = wide::mul(from_i128(m), from_i128(n));
        if (p.status != Status::ok || p.value != from_i128(m * n)) {
            t.fail("mul " + dec(m) + ", " + dec(n));
        }
        const wide::Result<Int256> wide_p = wide::mul(x, y);
        const u128 low = static_cast<u128>(a) * static_cast<u128>(b);
        if (wide_p.status != Status::ok || low128(bits_of(wide_p.value)) != low) {
            t.fail(what("mul low half"));
        }
        const wide::Result<Int256> dv = wide::div(x, y);
        const wide::Result<Int256> rm = wide::rem(x, y);
        if (b == 0) {
            if (dv.status != Status::divide_by_zero || rm.status != Status::divide_by_zero) {
                t.fail(what("div by zero"));
            }
        } else if (dv.status != Status::ok || dv.value != from_i128(a / b) ||
                   rm.status != Status::ok || rm.value != from_i128(a % b)) {
            t.fail(what("div"));
        }
        const wide::Result<Int256> negated = wide::neg(x);
        if (negated.status != Status::ok || negated.value != from_i128(-a)) {
            t.fail(what("neg"));
        }
    }
    report(t);
}

TEST_CASE("wide_int Int256 compare, text, Float64 and conversions match signed __int128") {
    Rng rng{0x5eed0005};
    Tally t;
    for (int i = 0; i < kCases; ++i) {
        const i128 a = rng.i126();
        const i128 b = rng.i126();
        const Int256 x = from_i128(a);
        const Int256 y = from_i128(b);
        const std::string digits = dec(a);
        if (wide::compare(x, y) != order(a, b) || wide::equal(x, y) != (a == b) ||
            !wide::equal(x, from_i128(a))) {
            t.fail("compare " + digits + ", " + dec(b));
        }
        if (text(x) != digits || wide::parse_int256(digits) != x) {
            t.fail("text " + digits);
        }
        if (wide::to_double(x) != static_cast<double>(a)) {
            t.fail("to_double " + digits);
        }
        const bool fits_i64 = a >= std::numeric_limits<std::int64_t>::min() &&
                              a <= std::numeric_limits<std::int64_t>::max();
        const bool fits_i32 = a >= std::numeric_limits<std::int32_t>::min() &&
                              a <= std::numeric_limits<std::int32_t>::max();
        const bool fits_u64 = a >= 0 && a <= static_cast<i128>(kMax64);
        const std::optional<std::int64_t> i64 = wide::to_int64(x);
        const std::optional<std::int32_t> i32 = wide::to_int32(x);
        const std::optional<std::uint64_t> u64 = wide::to_uint64(x);
        if (i64.has_value() != fits_i64 || (fits_i64 && *i64 != a) ||
            i32.has_value() != fits_i32 || (fits_i32 && *i32 != a) ||
            u64.has_value() != fits_u64 || (fits_u64 && static_cast<i128>(*u64) != a)) {
            t.fail("to Int64, Int32, UInt64 " + digits);
        }
        const std::optional<UInt256> as_unsigned = wide::to_uint256(x);
        if (as_unsigned.has_value() != (a >= 0) ||
            (a >= 0 && *as_unsigned != from_u128(static_cast<u128>(a)))) {
            t.fail("to UInt256 " + digits);
        }
    }
    report(t);
}

TEST_CASE("wide_int UInt256 division identities hold over the full range") {
    Rng rng{0x5eed0006};
    Tally t;
    for (int i = 0; i < kCases; ++i) {
        const UInt256 x = rng.u256();
        const UInt256 y = rng.u256();
        if (y == U(0)) {
            continue;
        }
        if (!unsigned_division_holds(x, y)) {
            t.fail("a == (a/b)*b + a%b, a%b < b: " + text(x) + ", " + text(y));
        }
        // The exact mul boundary: (MAX / b) * b fits and one more b does not.
        const UInt256 top = wide::div(wide::kUInt256Max, y).value;
        const wide::Result<UInt256> next = wide::add(top, U(1));
        if (wide::mul(top, y).status != Status::ok ||
            (next.status == Status::ok && wide::mul(next.value, y).status != Status::overflow)) {
            t.fail("mul boundary " + text(y));
        }
    }
    report(t);
}

TEST_CASE("wide_int UInt256 add, mul, text and shift identities hold over the full range") {
    Rng rng{0x5eed0007};
    Tally t;
    for (int i = 0; i < kCases; ++i) {
        const UInt256 x = rng.u256();
        const UInt256 y = rng.u256();
        const auto what = [&](const char* op) { return std::string(op) + " " + text(x) + ", " + text(y); };
        // (a + b) - b == a modulo 2^256; add overflows exactly when b > MAX - a.
        const wide::Result<UInt256> s = wide::add(x, y);
        const bool sum_fits = !(y > wide::sub(wide::kUInt256Max, x).value);
        if (wide::sub(s.value, y).value != x || (s.status == Status::ok) != sum_fits) {
            t.fail(what("add"));
        }
        // mul overflows exactly when a > MAX / b; otherwise (a * b) / b == a.
        const wide::Result<UInt256> p = wide::mul(x, y);
        const bool product_fits = y == U(0) || !(x > wide::div(wide::kUInt256Max, y).value);
        if ((p.status == Status::ok) != product_fits ||
            (y != U(0) && product_fits &&
             (wide::div(p.value, y).value != x || wide::rem(p.value, y).value != U(0)))) {
            t.fail(what("mul"));
        }
        if (wide::parse_uint256(text(x)) != x) {
            t.fail(what("parse(to_string)"));
        }
        const auto k = static_cast<unsigned>(rng.below(256));
        const UInt256 kept = wide::bit_and(x, wide::shr(wide::kUInt256Max, k).value);
        if (wide::shr(wide::shl(x, k).value, k).value != kept) {
            t.fail(what("(x << k) >> k") + " by " + std::to_string(k));
        }
    }
    report(t);
}

TEST_CASE("wide_int Int256 identities hold over the full range") {
    Rng rng{0x5eed0008};
    Tally t;
    for (int i = 0; i < kCases; ++i) {
        const Int256 x = rng.i256();
        const Int256 y = rng.i256();
        const auto what = [&](const char* op) { return std::string(op) + " " + text(x) + ", " + text(y); };
        if (y != S(0) && !(x == wide::kInt256Min && y == S(-1))) {
            const Int256 q = wide::div(x, y).value;
            const Int256 r = wide::rem(x, y).value;
            const wide::Result<Int256> qy = wide::mul(q, y);
            const wide::Result<Int256> back = wide::add(qy.value, r);
            const bool dividend_sign = r == S(0) || (r.limb[3] >> 63) == (x.limb[3] >> 63);
            if (qy.status != Status::ok || back.status != Status::ok || back.value != x ||
                !(mag(r) < mag(y)) || !dividend_sign || mag(q) != wide::div(mag(x), mag(y)).value) {
                t.fail(what("a == (a/b)*b + a%b, |a%b| < |b|"));
            }
        }
        const wide::Result<Int256> s = wide::add(x, y);
        if (wide::sub(s.value, y).value != x) {
            t.fail(what("(a + b) - b"));
        }
        const wide::Result<Int256> p = wide::mul(x, y);
        if (p.status == Status::ok && y != S(0) && wide::div(p.value, y).value != x) {
            t.fail(what("(a * b) / b"));
        }
        if (wide::parse_int256(text(x)) != x) {
            t.fail(what("parse(to_string)"));
        }
        if (x != wide::kInt256Min && wide::neg(wide::neg(x).value).value != x) {
            t.fail(what("neg(neg(a))"));
        }
    }
    report(t);
}

TEST_CASE("wide_int Algorithm D holds on a grid of edge limbs, add-back included") {
    // Limbs least significant first: the first quotient estimate of u / v is one too
    // large, so step D6 adds the divisor back (quotient 2^64 - 2).
    const UInt256 u = U(0, 0, kTop, kTop - 1);
    const UInt256 v = U(kMax64, 0, kTop);
    CHECK(wide::div(u, v).value == U(kMax64 - 1));
    CHECK(wide::rem(u, v).value == U(kMax64 - 1, 2, kTop - 1));

    const std::uint64_t edges[] = {0, 1, kTop - 1, kTop, kMax64 - 1, kMax64};
    std::vector<UInt256> values;
    for (const std::uint64_t l3 : edges) {
        for (const std::uint64_t l2 : edges) {
            for (const std::uint64_t l1 : edges) {
                for (const std::uint64_t l0 : edges) {
                    values.push_back(U(l0, l1, l2, l3));
                }
            }
        }
    }
    Tally t;
    for (const UInt256& x : values) {
        for (const UInt256& y : values) {
            if (y != U(0) && !unsigned_division_holds(x, y)) {
                t.fail("a == (a/b)*b + a%b, a%b < b: " + text(x) + ", " + text(y));
            }
        }
    }
    report(t);
}

TEST_CASE("wide_int UInt256 add, sub and mul overflow boundaries") {
    const UInt256 max = wide::kUInt256Max;
    CHECK(wide::add(max, U(0)).status == Status::ok);
    const wide::Result<UInt256> past_max = wide::add(max, U(1));
    CHECK(past_max.status == Status::overflow);
    CHECK(past_max.value == U(0));
    CHECK(wide::add(U(kMax64, kMax64, kMax64), U(1)).value == U(0, 0, 0, 1));
    CHECK(wide::sub(U(0), U(0)).status == Status::ok);
    const wide::Result<UInt256> below_zero = wide::sub(U(0), U(1));
    CHECK(below_zero.status == Status::overflow);
    CHECK(below_zero.value == max);
    CHECK(wide::sub(U(0, 1), U(1)).value == U(kMax64));

    CHECK(wide::mul(U(kMax64), U(kMax64)).value == U(1, kMax64 - 1));
    CHECK(wide::mul(max, U(0)).value == U(0));
    CHECK(wide::mul(max, U(1)).value == max);
    CHECK(wide::mul(max, U(2)).status == Status::overflow);
    CHECK(wide::mul(U(0, 0, 0, kTop), U(1)).status == Status::ok);
    CHECK(wide::mul(U(0, 0, 0, kTop), U(2)).status == Status::overflow);
    CHECK(wide::mul(U(0, 0, 1), U(0, 0, 1)).status == Status::overflow);  // 2^128 * 2^128
    CHECK(wide::mul(U(0, 0, 1), U(kMax64, kMax64)).value == U(0, 0, kMax64, kMax64));
    // (2^128 + 1)(2^128 - 1) = MAX fits; (2^128 + 2)(2^128 - 1) does not.
    const wide::Result<UInt256> just_fits = wide::mul(U(1, 0, 1), U(kMax64, kMax64));
    CHECK(just_fits.status == Status::ok);
    CHECK(just_fits.value == max);
    CHECK(wide::mul(U(2, 0, 1), U(kMax64, kMax64)).status == Status::overflow);
    CHECK(wide::mul(U(0, 0, 0, 1), U(kMax64)).value == U(0, 0, 0, kMax64));
    CHECK(wide::mul(U(0, 0, 0, 1), U(0, 1)).status == Status::overflow);  // 2^192 * 2^64
    CHECK(wide::mul(U(0, 0, 0, 2), U(kTop)).status == Status::overflow);  // 2^193 * 2^63
    CHECK(wide::mul(U(0, 0, 0, 1), U(kTop)).value == U(0, 0, 0, kTop));
}

TEST_CASE("wide_int UInt256 div, rem, shift and bitwise boundaries") {
    const UInt256 max = wide::kUInt256Max;
    for (const UInt256& x : {U(0), U(7), max}) {
        const wide::Result<UInt256> q = wide::div(x, U(0));
        const wide::Result<UInt256> r = wide::rem(x, U(0));
        CHECK((q.status == Status::divide_by_zero && q.value == U(0)));
        CHECK((r.status == Status::divide_by_zero && r.value == U(0)));
    }
    CHECK(wide::div(max, max).value == U(1));
    CHECK(wide::rem(max, max).value == U(0));
    CHECK(wide::div(max, U(1)).value == max);
    CHECK(wide::div(U(5), U(0, 1)).value == U(0));
    CHECK(wide::rem(U(5), U(0, 1)).value == U(5));

    CHECK(wide::shl(U(1), 0).value == U(1));
    CHECK(wide::shl(U(1), 64).value == U(0, 1));
    CHECK(wide::shl(U(kTop), 1).value == U(0, 1));
    CHECK(wide::shl(max, 255).value == U(0, 0, 0, kTop));
    CHECK(wide::shr(max, 255).value == U(1));
    CHECK(wide::shr(U(0, 1), 1).value == U(kTop));
    for (const std::uint64_t amount : {std::uint64_t{256}, std::uint64_t{1000}, kMax64}) {
        const wide::Result<UInt256> left = wide::shl(max, amount);
        const wide::Result<UInt256> right = wide::shr(max, amount);
        CHECK((left.status == Status::shift_range && left.value == U(0)));
        CHECK((right.status == Status::shift_range && right.value == U(0)));
    }
    const UInt256 pattern = U(5, 6, 7, 8);
    CHECK(wide::bit_not(U(0)) == max);
    CHECK(wide::bit_and(max, pattern) == pattern);
    CHECK(wide::bit_or(U(0), pattern) == pattern);
    CHECK(wide::bit_xor(pattern, pattern) == U(0));
}

TEST_CASE("wide_int Int256 overflow boundaries and error statuses") {
    const Int256 max = wide::kInt256Max;
    const Int256 min = wide::kInt256Min;
    const Int256 min_plus_one = I(1, 0, 0, kTop);
    CHECK(wide::add(max, S(0)).status == Status::ok);
    CHECK(wide::add(max, S(1)).status == Status::overflow);
    CHECK(wide::add(max, S(1)).value == min);
    CHECK(wide::add(min, S(-1)).status == Status::overflow);
    CHECK(wide::add(min, S(-1)).value == max);
    CHECK(wide::add(min, max).value == S(-1));
    CHECK(wide::sub(min, S(1)).status == Status::overflow);
    CHECK(wide::sub(max, S(-1)).status == Status::overflow);
    CHECK(wide::sub(S(0), min).status == Status::overflow);
    CHECK(wide::sub(S(-1), max).value == min);
    CHECK(wide::sub(S(-1), min).value == max);
    CHECK(wide::sub(S(0), max).value == min_plus_one);

    CHECK(wide::mul(min, S(1)).value == min);
    CHECK(wide::mul(min, S(0)).value == S(0));
    CHECK(wide::mul(min, S(-1)).status == Status::overflow);
    CHECK(wide::mul(S(-1), min).status == Status::overflow);
    CHECK(wide::mul(max, S(2)).status == Status::overflow);
    CHECK(wide::mul(max, S(-1)).value == min_plus_one);
    CHECK(wide::mul(S(-1), S(-1)).value == S(1));
    const Int256 minus_two127 = I(0, kTop, kMax64, kMax64);
    const wide::Result<Int256> exactly_min = wide::mul(minus_two127, I(0, 0, 1));
    CHECK(exactly_min.status == Status::ok);  // -2^127 * 2^128 = MIN
    CHECK(exactly_min.value == min);
    CHECK(wide::mul(I(0, kTop), I(0, 0, 1)).status == Status::overflow);  // 2^255
    CHECK(wide::mul(I(0, 0, 0, kTop >> 1), S(-2)).value == min);
    CHECK(wide::mul(I(0, 0, 0, kTop >> 1), S(2)).status == Status::overflow);

    CHECK(wide::div(min, S(-1)).status == Status::overflow);
    CHECK(wide::rem(min, S(-1)).status == Status::overflow);
    CHECK(wide::div(S(5), S(0)).status == Status::divide_by_zero);
    CHECK(wide::rem(S(5), S(0)).status == Status::divide_by_zero);
    CHECK(wide::div(min, S(1)).value == min);
    CHECK(wide::rem(min, S(1)).value == S(0));
    CHECK(wide::div(min, min).value == S(1));
    CHECK(wide::div(min, max).value == S(-1));
    CHECK(wide::rem(min, max).value == S(-1));
    CHECK(wide::div(S(-7), S(2)).value == S(-3));
    CHECK(wide::rem(S(-7), S(2)).value == S(-1));
    CHECK(wide::div(S(7), S(-2)).value == S(-3));
    CHECK(wide::rem(S(7), S(-2)).value == S(1));
    CHECK(wide::div(S(-7), S(-2)).value == S(3));
    CHECK(wide::rem(S(-7), S(-2)).value == S(-1));

    CHECK(wide::neg(min).status == Status::overflow);
    CHECK(wide::neg(min).value == min);
    CHECK(wide::neg(max).value == min_plus_one);
    CHECK(wide::neg(S(0)).value == S(0));
    CHECK((min < max));
    CHECK((S(-1) < S(0)));
    CHECK((bits_of(min) > bits_of(max)));  // unsigned order of the same limbs
}

TEST_CASE("wide_int conversion boundaries") {
    constexpr std::int64_t i64_max = std::numeric_limits<std::int64_t>::max();
    constexpr std::int64_t i64_min = std::numeric_limits<std::int64_t>::min();
    constexpr std::int32_t i32_max = std::numeric_limits<std::int32_t>::max();
    constexpr std::int32_t i32_min = std::numeric_limits<std::int32_t>::min();
    CHECK(wide::to_int64(S(i64_max)) == i64_max);
    CHECK(!wide::to_int64(wide::add(S(i64_max), S(1)).value));
    CHECK(wide::to_int64(S(i64_min)) == i64_min);
    CHECK(!wide::to_int64(wide::sub(S(i64_min), S(1)).value));
    CHECK(wide::to_int32(Int256::from_int32(i32_max)) == i32_max);
    CHECK(!wide::to_int32(S(std::int64_t{i32_max} + 1)));
    CHECK(wide::to_int32(Int256::from_int32(i32_min)) == i32_min);
    CHECK(!wide::to_int32(S(std::int64_t{i32_min} - 1)));
    CHECK(wide::to_uint64(Int256::from_uint64(kMax64)) == kMax64);
    CHECK(!wide::to_uint64(I(0, 1)));
    CHECK(!wide::to_uint64(S(-1)));

    CHECK(wide::to_uint64(U(kMax64)) == kMax64);
    CHECK(!wide::to_uint64(U(0, 1)));
    CHECK(wide::to_int64(U(kTop - 1)) == i64_max);
    CHECK(!wide::to_int64(U(kTop)));
    CHECK(wide::to_int32(U(static_cast<std::uint64_t>(i32_max))) == i32_max);
    CHECK(!wide::to_int32(U(static_cast<std::uint64_t>(i32_max) + 1)));

    CHECK(!wide::to_uint256(S(-1)));
    CHECK(wide::to_uint256(wide::kInt256Max) == U(kMax64, kMax64, kMax64, kTop - 1));
    CHECK(!wide::to_int256(U(0, 0, 0, kTop)));
    CHECK(wide::to_int256(U(kMax64, kMax64, kMax64, kTop - 1)) == wide::kInt256Max);
    CHECK(!wide::checked_uint256_from_int64(-1));
    CHECK(wide::checked_uint256_from_int64(5) == U(5));
    CHECK(UInt256::from_uint64(kMax64) == U(kMax64));
    CHECK(Int256::from_int32(-5) == S(-5));
    CHECK(Int256::from_uint64(kMax64) == I(kMax64));
}

TEST_CASE("wide_int parse takes exactly -?[0-9]+ within range") {
    for (const char* bad : {"", "-", "+1", "1a", " 1", "1 ", "--1", "0x10", "1-"}) {
        CHECK(!wide::parse_uint256(bad));
        CHECK(!wide::parse_int256(bad));
    }
    CHECK(!wide::parse_uint256("-0"));
    CHECK(!wide::parse_uint256("-1"));
    CHECK(wide::parse_int256("-0") == S(0));
    CHECK(wide::parse_uint256("007") == U(7));
    CHECK(wide::parse_int256("-007") == S(-7));
    CHECK(wide::parse_uint256(std::string(500, '0') + "1") == U(1));
    const std::string two256 =
        "115792089237316195423570985008687907853269984665640564039457584007913129639936";
    const std::string two255 =
        "57896044618658097711785492504343953926634992332820282019728792003956564819968";
    const std::string two255_plus_one =
        "57896044618658097711785492504343953926634992332820282019728792003956564819969";
    CHECK(!wide::parse_uint256(two256));
    CHECK(wide::parse_uint256(two255) == U(0, 0, 0, kTop));
    CHECK(!wide::parse_int256(two255));
    CHECK(wide::parse_int256("-" + two255) == wide::kInt256Min);
    CHECK(!wide::parse_int256("-" + two255_plus_one));
}

TEST_CASE("wide_int hash is deterministic and separates limbs") {
    const UInt256 values[] = {U(0), U(1), U(0, 1), U(0, 0, 1), U(0, 0, 0, 1), wide::kUInt256Max};
    for (std::size_t i = 0; i < std::size(values); ++i) {
        const UInt256 copy = U(values[i].limb[0], values[i].limb[1], values[i].limb[2], values[i].limb[3]);
        CHECK(wide::hash(values[i]) == wide::hash(copy));
        for (std::size_t j = i + 1; j < std::size(values); ++j) {
            CHECK(wide::hash(values[i]) != wide::hash(values[j]));
        }
    }
    CHECK(wide::hash(S(-1)) == wide::hash(wide::kUInt256Max));
}
