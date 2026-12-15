// From UltrafastSecp256k1 (https://github.com/shrec/UltrafastSecp256k1, by the AZRI
// owner), src/cpu/include/secp256k1/detail/arith64.hpp at 9789e74e5302. 64-bit limb
// primitives: add and subtract with carry, and the high word of a 64x64 product.
// AZRI's Int256 and UInt256 are built on them (src/azri/wide_int.hpp).
//
// One change from upstream: the portable mulhi64 (no __int128, not MSVC) dropped the
// carry of its middle sum, so (2^64-1)^2 gave a high word of fffffffefffffffe instead
// of fffffffffffffffe (upstream issue #491). The fallback below keeps every partial
// sum under 2^64. AZRI's own builds (GCC, Clang, 64-bit) take the __int128 branch.
#pragma once

#include <cstdint>

namespace secp256k1::detail {

#if defined(_MSC_VER) && !defined(__clang__)

inline std::uint64_t add64(std::uint64_t a, std::uint64_t b, unsigned char& carry) {
    unsigned __int64 out;
    carry = _addcarry_u64(carry, a, b, &out);
    return out;
}

inline std::uint64_t sub64(std::uint64_t a, std::uint64_t b, unsigned char& borrow) {
    unsigned __int64 out;
    borrow = _subborrow_u64(borrow, a, b, &out);
    return out;
}

#else

#ifdef SECP256K1_NO_INT128

inline std::uint64_t add64(std::uint64_t a, std::uint64_t b, unsigned char& carry) {
    std::uint64_t result = a + b;
    unsigned char new_carry = (result < a) ? 1 : 0;
    if (carry) {
        std::uint64_t temp = result + 1;
        new_carry |= (temp < result) ? 1 : 0;
        result = temp;
    }
    carry = new_carry;
    return result;
}

inline std::uint64_t sub64(std::uint64_t a, std::uint64_t b, unsigned char& borrow) {
    std::uint64_t temp = a - borrow;
    unsigned char const borrow1 = (a < borrow);
    std::uint64_t result = temp - b;
    unsigned char const borrow2 = (temp < b);
    borrow = borrow1 | borrow2;
    return result;
}

#else

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#endif

inline std::uint64_t add64(std::uint64_t a, std::uint64_t b, unsigned char& carry) {
    unsigned __int128 const sum = static_cast<unsigned __int128>(a) + b + carry;
    carry = static_cast<unsigned char>(sum >> 64);
    return static_cast<std::uint64_t>(sum);
}

#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

inline std::uint64_t sub64(std::uint64_t a, std::uint64_t b, unsigned char& borrow) {
    std::uint64_t const temp = a - borrow;
    unsigned char const borrow1 = (a < borrow);
    std::uint64_t const result = temp - b;
    unsigned char const borrow2 = (temp < b);
    borrow = borrow1 | borrow2;
    return result;
}

#endif // SECP256K1_NO_INT128

#endif // _MSC_VER

// ---------------------------------------------------------------------------
// mulhi64 -- upper 64 bits of unsigned 64x64 product
// Use this instead of raw (unsigned __int128)(a*b)>>64 so that all callers
// automatically pick the right path on MSVC vs. GCC/Clang.
// ---------------------------------------------------------------------------
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
inline std::uint64_t mulhi64(std::uint64_t a, std::uint64_t b) noexcept {
    std::uint64_t hi;
    _umul128(a, b, &hi);
    return hi;
}
#elif defined(__SIZEOF_INT128__)
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#endif
inline std::uint64_t mulhi64(std::uint64_t a, std::uint64_t b) noexcept {
    return static_cast<std::uint64_t>(
        (static_cast<unsigned __int128>(a) * b) >> 64);
}
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
#else
// Fallback: schoolbook 32x32 multiply. Each partial sum stays under 2^64: the cross
// sum is at most (2^32-1) + (2^32-1) + (2^32-1)^2 = 2^64-1 (AZRI fix, upstream #491).
inline std::uint64_t mulhi64(std::uint64_t a, std::uint64_t b) noexcept {
    std::uint64_t const al = static_cast<std::uint32_t>(a), ah = a >> 32;
    std::uint64_t const bl = static_cast<std::uint32_t>(b), bh = b >> 32;
    std::uint64_t const ll = al * bl, hl = ah * bl, lh = al * bh, hh = ah * bh;
    std::uint64_t const cross = (ll >> 32) + (hl & 0xFFFFFFFFu) + lh;
    return hh + (hl >> 32) + (cross >> 32);
}
#endif

} // namespace secp256k1::detail
