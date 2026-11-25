// SPDX-License-Identifier: GPL-3.0-or-later
// Portable 64x64->128 multiply and 128/64 divide, for compilers without a 128-bit integer or the MSVC x64
// intrinsics (MSVC on arm64, 32-bit hosts). Private to base; the rate test includes it to check this path on every
// host, since the build normally takes a faster one.
#pragma once

#include <bit>
#include <cstdint>

namespace sonar::detail {

struct U128 {
    uint64_t hi;
    uint64_t lo;
};

constexpr U128 mul_64x64(uint64_t a, uint64_t b) {
    const uint64_t a_lo = a & 0xffffffffu, a_hi = a >> 32;
    const uint64_t b_lo = b & 0xffffffffu, b_hi = b >> 32;
    const uint64_t ll = a_lo * b_lo;
    const uint64_t lh = a_lo * b_hi;
    const uint64_t hl = a_hi * b_lo;
    const uint64_t hh = a_hi * b_hi;
    // The middle sum carries at most 2 into the high word: (2^32-1) + 2 * (2^32-1) fits in 64 bits.
    const uint64_t mid = (ll >> 32) + (lh & 0xffffffffu) + (hl & 0xffffffffu);
    return {hh + (lh >> 32) + (hl >> 32) + (mid >> 32), (mid << 32) | (ll & 0xffffffffu)};
}

constexpr U128 add_64(U128 a, uint64_t b) {
    const uint64_t lo = a.lo + b;
    return {a.hi + (lo < b ? 1u : 0u), lo};
}

// floor((hi:lo) / d) for d != 0 and hi < d, so the quotient fits in 64 bits. Knuth's algorithm D on 32-bit
// digits (Hacker's Delight, divlu).
constexpr uint64_t div_128_by_64(U128 n, uint64_t d) {
    constexpr uint64_t base = uint64_t{1} << 32;
    const int shift = std::countl_zero(d);
    d <<= shift;
    const uint64_t d_hi = d >> 32, d_lo = d & 0xffffffffu;
    const uint64_t n_hi = shift == 0 ? n.hi : (n.hi << shift) | (n.lo >> (64 - shift));
    const uint64_t n_lo = n.lo << shift;
    const uint64_t n1 = n_lo >> 32, n0 = n_lo & 0xffffffffu;

    uint64_t q1 = n_hi / d_hi;
    uint64_t rhat = n_hi - q1 * d_hi;
    while (q1 >= base || q1 * d_lo > base * rhat + n1) {
        --q1;
        rhat += d_hi;
        if (rhat >= base)
            break;
    }
    const uint64_t rem = n_hi * base + n1 - q1 * d;

    uint64_t q0 = rem / d_hi;
    rhat = rem - q0 * d_hi;
    while (q0 >= base || q0 * d_lo > base * rhat + n0) {
        --q0;
        rhat += d_hi;
        if (rhat >= base)
            break;
    }
    return q1 * base + q0;
}

// floor((a * b + add) / c), or UINT64_MAX when c is zero or the quotient does not fit in 64 bits.
constexpr uint64_t muladd_div_portable(uint64_t a, uint64_t b, uint64_t add, uint64_t c) {
    const U128 n = add_64(mul_64x64(a, b), add);
    if (c == 0 || n.hi >= c)
        return UINT64_MAX;
    return div_128_by_64(n, c);
}

} // namespace sonar::detail
