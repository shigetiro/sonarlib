// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/rate.h>
#include <sonar/base/rate.h>
#include <sonar/base/config.h>

#include "uint128.hpp"

#include <numeric>

#if defined(SL_COMPILER_MSVC) && defined(_M_X64) && _MSC_VER >= 1920
#include <intrin.h>
#define SL_HAVE_UDIV128 1
#endif

namespace {

// floor((a * b + add) / c), or UINT64_MAX when c is zero or the quotient does not fit in 64 bits. The sum cannot
// overflow 128 bits: (2^64 - 1)^2 + (2^64 - 1) < 2^128.
uint64_t muladd_div(uint64_t a, uint64_t b, uint64_t add, uint64_t c) {
    if (c == 0)
        return UINT64_MAX;
#if defined(__SIZEOF_INT128__) && !defined(_MSC_VER)
    __extension__ typedef unsigned __int128 u128;
    const u128 q = (static_cast<u128>(a) * b + add) / c;
    return q > UINT64_MAX ? UINT64_MAX : static_cast<uint64_t>(q);
#elif defined(SL_HAVE_UDIV128)
    uint64_t hi;
    uint64_t lo = _umul128(a, b, &hi);
    lo += add;
    hi += lo < add ? 1 : 0;
    if (hi >= c)
        return UINT64_MAX; // _udiv128 faults when the quotient overflows
    uint64_t remainder;
    return _udiv128(hi, lo, c, &remainder);
#else
    return sonar::detail::muladd_div_portable(a, b, add, c);
#endif
}

// den * 10^9 fits in 64 bits for any 32-bit den.
uint64_t den_ns(sl_rate rate) { return uint64_t{rate.den} * SL_NS_PER_SECOND; }

} // namespace

extern "C" {

uint64_t sl_muldiv_u64(uint64_t a, uint64_t b, uint64_t c) { return muladd_div(a, b, 0, c); }

int sl_rate_is_valid(sl_rate rate) { return rate.num != 0 && rate.den != 0; }

sl_rate sl_rate_reduce(sl_rate rate) {
    const uint32_t g = std::gcd(rate.num, rate.den);
    if (g == 0)
        return rate;
    return {rate.num / g, rate.den / g};
}

int sl_rate_equal(sl_rate a, sl_rate b) { return uint64_t{a.num} * b.den == uint64_t{b.num} * a.den; }

int sl_rate_compare(sl_rate a, sl_rate b) {
    const uint64_t left = uint64_t{a.num} * b.den;
    const uint64_t right = uint64_t{b.num} * a.den;
    return left < right ? -1 : left > right ? 1 : 0;
}

double sl_rate_to_double(sl_rate rate) {
    return rate.den == 0 ? 0.0 : static_cast<double>(rate.num) / static_cast<double>(rate.den);
}

sl_rate sl_rate_divide(sl_rate rate, uint32_t divisor) {
    if (!sl_rate_is_valid(rate) || divisor == 0)
        return {0, 0};
    uint64_t num = rate.num;
    uint64_t den = uint64_t{rate.den} * divisor;
    const uint64_t g = std::gcd(num, den);
    num /= g;
    den /= g;
    if (den > UINT32_MAX)
        return {0, 0};
    return {static_cast<uint32_t>(num), static_cast<uint32_t>(den)};
}

uint64_t sl_rate_time_ns(sl_rate rate, uint64_t index) {
    SL_ASSERT(sl_rate_is_valid(rate));
    if (!sl_rate_is_valid(rate))
        return UINT64_MAX;
    return muladd_div(index, den_ns(rate), 0, rate.num);
}

uint64_t sl_rate_count_at_ns(sl_rate rate, uint64_t time_ns) {
    SL_ASSERT(sl_rate_is_valid(rate));
    if (!sl_rate_is_valid(rate))
        return 0;
    // The largest n with floor(n * D / num) <= t, D = den * 10^9: that is n * D < (t + 1) * num, so
    // n = floor(((t + 1) * num - 1) / D), written as t * num + (num - 1) so that t + 1 cannot overflow.
    return muladd_div(time_ns, rate.num, rate.num - 1u, den_ns(rate));
}

uint64_t sl_rate_period_ns(sl_rate rate) {
    SL_ASSERT(sl_rate_is_valid(rate));
    if (!sl_rate_is_valid(rate))
        return UINT64_MAX;
    return den_ns(rate) / rate.num;
}

uint64_t sl_rate_convert(uint64_t count, sl_rate from, sl_rate to) {
    SL_ASSERT(sl_rate_is_valid(from) && sl_rate_is_valid(to));
    if (!sl_rate_is_valid(from) || !sl_rate_is_valid(to))
        return 0;
    return muladd_div(count, uint64_t{to.num} * from.den, 0, uint64_t{from.num} * to.den);
}

} // extern "C"
