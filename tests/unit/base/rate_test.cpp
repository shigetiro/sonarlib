// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/rate.h>
#include <sonar/base/rate.h>

#include "sl_test.hpp"
#include "uint128.hpp" // base's private portable path, checked here on every host

#include <initializer_list>

using sonar::detail::mul_64x64;
using sonar::detail::muladd_div_portable;
using sonar::detail::U128;

extern "C" int sl_test_base_c_headers(void);

namespace {

constexpr sl_rate ntsc{60000, 1001};
constexpr sl_rate ntsc_half{30000, 1001};
constexpr sl_rate ntsc_third{20000, 1001};
constexpr sl_rate pal{50, 1};
constexpr sl_rate sixty{60, 1};

struct Random {
    uint64_t state = 0x9e3779b97f4a7c15ull;
    uint64_t next() { // splitmix64
        uint64_t z = (state += 0x9e3779b97f4a7c15ull);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    }
    // A value of random bit width, so small, large and boundary magnitudes all come up.
    uint64_t any() {
        const uint64_t v = next();
        const int bits = static_cast<int>(next() % 65);
        return bits == 64 ? v : v & ((uint64_t{1} << bits) - 1);
    }
};

bool less_128(U128 a, U128 b) { return a.hi < b.hi || (a.hi == b.hi && a.lo < b.lo); }

// Checks q == floor((a * b + add) / c) without a 128-bit type: q * c <= a * b + add < (q + 1) * c.
bool is_floor_quotient(uint64_t q, uint64_t a, uint64_t b, uint64_t add, uint64_t c) {
    const U128 dividend = sonar::detail::add_64(mul_64x64(a, b), add);
    const U128 low = mul_64x64(q, c);
    const U128 high = sonar::detail::add_64(low, c); // q, c < 2^64, so this cannot wrap
    return !less_128(dividend, low) && less_128(dividend, high);
}

} // namespace

TEST_CASE("base headers compile and work as C") { CHECK_EQ(sl_test_base_c_headers(), 0); }

TEST_CASE("muldiv is exact past 64-bit intermediates") {
    CHECK_EQ(sl_muldiv_u64(10, 20, 7), uint64_t{28});
    CHECK_EQ(sl_muldiv_u64(UINT64_MAX, UINT64_MAX, UINT64_MAX), UINT64_MAX); // exact, not saturated
    CHECK_EQ(sl_muldiv_u64(UINT64_MAX, 2, 4), uint64_t{0x7fffffffffffffffull});
    CHECK_EQ(sl_muldiv_u64(UINT64_MAX, UINT64_MAX - 1, UINT64_MAX), UINT64_MAX - 1);
    CHECK_EQ(sl_muldiv_u64(uint64_t{1} << 40, uint64_t{1} << 40, uint64_t{1} << 30), uint64_t{1} << 50);
    // 1e12 ticks of NTSC: 1e12 * 1001e9 overflows 64 bits by far.
    CHECK_EQ(sl_muldiv_u64(1000000000000ull, 1001000000000ull, 60000), 16683333333333333333ull);
    CHECK_EQ(sl_muldiv_u64(0, UINT64_MAX, 1), uint64_t{0});
}

TEST_CASE("muldiv saturates on overflow and on a zero divisor") {
    CHECK_EQ(sl_muldiv_u64(uint64_t{1} << 63, 4, 2), UINT64_MAX);
    CHECK_EQ(sl_muldiv_u64(UINT64_MAX, UINT64_MAX, UINT64_MAX - 1), UINT64_MAX);
    CHECK_EQ(sl_muldiv_u64(1, 1, 0), UINT64_MAX);
    CHECK_EQ(sl_muldiv_u64(0, 0, 0), UINT64_MAX);
    CHECK_EQ(muladd_div_portable(uint64_t{1} << 63, 4, 0, 2), UINT64_MAX);
    CHECK_EQ(muladd_div_portable(1, 1, 0, 0), UINT64_MAX);
}

TEST_CASE("muldiv and the portable path give the floor quotient") {
    Random rng;
    int checked = 0;
    for (int i = 0; i < 200000; ++i) {
        const uint64_t a = rng.any(), b = rng.any(), add = (i & 1) ? rng.any() : 0;
        uint64_t c = rng.any();
        if (c == 0)
            c = 1;
        const uint64_t fast = sl_muldiv_u64(a, b, c);
        REQUIRE_EQ(fast, muladd_div_portable(a, b, 0, c));
        if (mul_64x64(a, b).hi < c) {
            REQUIRE(is_floor_quotient(fast, a, b, 0, c));
            ++checked;
        } else {
            REQUIRE_EQ(fast, UINT64_MAX);
        }
        const uint64_t with_add = muladd_div_portable(a, b, add, c);
        if (sonar::detail::add_64(mul_64x64(a, b), add).hi < c)
            REQUIRE(is_floor_quotient(with_add, a, b, add, c));
        else
            REQUIRE_EQ(with_add, UINT64_MAX);
#if defined(__SIZEOF_INT128__) && !defined(_MSC_VER)
        __extension__ typedef unsigned __int128 u128;
        const u128 exact = (static_cast<u128>(a) * b + add) / c;
        const uint64_t expected = exact > UINT64_MAX ? UINT64_MAX : static_cast<uint64_t>(exact);
        REQUIRE_EQ(muladd_div_portable(a, b, add, c), expected);
        const u128 product = static_cast<u128>(a) * b;
        const U128 split = mul_64x64(a, b);
        REQUIRE_EQ(split.hi, static_cast<uint64_t>(product >> 64));
        REQUIRE_EQ(split.lo, static_cast<uint64_t>(product));
#endif
    }
    CHECK(checked > 50000); // most cases fit, so the quotient check is not vacuous
}

TEST_CASE("rates validate, reduce and compare exactly") {
    CHECK(sl_rate_is_valid(ntsc));
    CHECK(!sl_rate_is_valid(sl_rate{0, 1}));
    CHECK(!sl_rate_is_valid(sl_rate{60, 0}));

    const sl_rate reduced = sl_rate_reduce(sl_rate{120, 2});
    CHECK_EQ(reduced.num, 60u);
    CHECK_EQ(reduced.den, 1u);
    CHECK_EQ(sl_rate_reduce(sl_rate{120000, 2002}).num, 60000u);
    CHECK_EQ(sl_rate_reduce(ntsc).den, 1001u); // already in lowest terms
    CHECK_EQ(sl_rate_reduce(sl_rate{0, 7}).den, 1u);
    CHECK_EQ(sl_rate_reduce(sl_rate{0, 0}).den, 0u);

    CHECK(sl_rate_equal(sixty, sl_rate{120, 2}));
    CHECK(!sl_rate_equal(sixty, ntsc));
    CHECK(sl_rate_equal(ntsc, sl_rate{120000, 2002}));
    CHECK_EQ(sl_rate_compare(ntsc, sixty), -1);
    CHECK_EQ(sl_rate_compare(sixty, ntsc), 1);
    CHECK_EQ(sl_rate_compare(sixty, sl_rate{120, 2}), 0);
    CHECK_EQ(sl_rate_compare(pal, ntsc_half), 1);
    // Cross products of full 32-bit values do not overflow.
    CHECK_EQ(sl_rate_compare(sl_rate{UINT32_MAX, UINT32_MAX - 1}, sl_rate{UINT32_MAX - 1, UINT32_MAX - 2}), -1);

    CHECK_NEAR(sl_rate_to_double(ntsc), 59.94005994005994, 1e-12);
    CHECK_EQ(sl_rate_to_double(sl_rate{60, 0}), 0.0);
}

TEST_CASE("dividing a rate gives a whole number of retraces per tick") {
    const sl_rate gameplay = sl_rate_divide(ntsc, 3); // three retraces a tick
    CHECK_EQ(gameplay.num, 20000u);
    CHECK_EQ(gameplay.den, 1001u);
    const sl_rate sixty_by_four = sl_rate_divide(sixty, 4);
    CHECK_EQ(sixty_by_four.num, 15u);
    CHECK_EQ(sixty_by_four.den, 1u);
    const sl_rate seventh = sl_rate_divide(pal, 7);
    CHECK_EQ(seventh.num, 50u);
    CHECK_EQ(seventh.den, 7u);
    CHECK_EQ(sl_rate_divide(sixty, 0).den, 0u);
    CHECK_EQ(sl_rate_divide(sl_rate{0, 1}, 2).den, 0u);
    CHECK_EQ(sl_rate_divide(sl_rate{1, UINT32_MAX}, 2).den, 0u);         // too fine for 32 bits
    CHECK_EQ(sl_rate_divide(sl_rate{2, UINT32_MAX}, 2).den, UINT32_MAX); // reduces back into range
}

TEST_CASE("event times are computed from the index") {
    CHECK_EQ(sl_rate_time_ns(sixty, 0), uint64_t{0});
    CHECK_EQ(sl_rate_time_ns(sixty, 1), uint64_t{16666666});
    CHECK_EQ(sl_rate_time_ns(sixty, 2), uint64_t{33333333});
    CHECK_EQ(sl_rate_time_ns(sixty, 3), uint64_t{50000000});
    CHECK_EQ(sl_rate_time_ns(sixty, 60), uint64_t{1000000000});
    CHECK_EQ(sl_rate_time_ns(ntsc, 1), uint64_t{16683333});
    CHECK_EQ(sl_rate_time_ns(ntsc, 60000), uint64_t{1001000000000});
    // No drift after a very long session: 6e10 NTSC ticks is 1001e6 seconds, about 32 years, to the nanosecond.
    CHECK_EQ(sl_rate_time_ns(ntsc, 60000ull * 1000000), uint64_t{1001000000000000000});
    CHECK_EQ(sl_rate_time_ns(ntsc, 1000000000000ull), 16683333333333333333ull);
    CHECK_EQ(sl_rate_time_ns(sixty, UINT64_MAX), UINT64_MAX); // saturates
    CHECK_EQ(sl_rate_time_ns(pal, 7), uint64_t{140000000});
}

TEST_CASE("the count at an event's time is its index") {
    for (const sl_rate rate : {ntsc, ntsc_half, ntsc_third, pal, sixty, sl_rate{7, 3}, sl_rate{1000000000, 1},
                               sl_rate{999999999, 7}, sl_rate{1, 1000}, sl_rate{UINT32_MAX, 5}}) {
        CHECK_EQ(sl_rate_count_at_ns(rate, 0), uint64_t{0});
        for (uint64_t n = 1; n < 20000; ++n) {
            const uint64_t t = sl_rate_time_ns(rate, n);
            REQUIRE_EQ(sl_rate_count_at_ns(rate, t), n);
            REQUIRE_EQ(sl_rate_count_at_ns(rate, t - 1), n - 1); // one nanosecond early, event n is not due
        }
    }
    // Large indices, for NTSC: out to 1e12 ticks (528 years).
    Random rng;
    for (int i = 0; i < 100000; ++i) {
        const uint64_t n = 1 + rng.next() % 1000000000000ull;
        const uint64_t t = sl_rate_time_ns(ntsc, n);
        REQUIRE_EQ(sl_rate_count_at_ns(ntsc, t), n);
        REQUIRE_EQ(sl_rate_count_at_ns(ntsc, t - 1), n - 1);
    }
    for (uint64_t n = 1000000000000ull; n < 1000000000000ull + 100000; ++n)
        REQUIRE_EQ(sl_rate_count_at_ns(ntsc, sl_rate_time_ns(ntsc, n)), n);
}

TEST_CASE("the count is the whole number of periods elapsed") {
    CHECK_EQ(sl_rate_count_at_ns(sixty, 16666665), uint64_t{0});
    CHECK_EQ(sl_rate_count_at_ns(sixty, 16666666), uint64_t{1});
    CHECK_EQ(sl_rate_count_at_ns(sixty, 999999999), uint64_t{59});
    CHECK_EQ(sl_rate_count_at_ns(sixty, 1000000000), uint64_t{60});
    CHECK_EQ(sl_rate_count_at_ns(ntsc, 1001000000000), uint64_t{60000});
    CHECK_EQ(sl_rate_count_at_ns(ntsc, 1000999999999), uint64_t{59999});
    // The far end does not overflow: floor((2^64 - 1) * 60000 + 59999) / 1001e9).
    CHECK_EQ(sl_rate_count_at_ns(ntsc, UINT64_MAX), uint64_t{1105698945477});
    // A rate above 1 GHz has more events than nanoseconds; the count saturates rather than wrapping.
    CHECK_EQ(sl_rate_count_at_ns(sl_rate{UINT32_MAX, 1}, UINT64_MAX), UINT64_MAX);
}

TEST_CASE("period and conversions between rates") {
    CHECK_EQ(sl_rate_period_ns(sixty), uint64_t{16666666});
    CHECK_EQ(sl_rate_period_ns(ntsc), uint64_t{16683333});
    CHECK_EQ(sl_rate_period_ns(pal), uint64_t{20000000});
    CHECK_EQ(sl_rate_period_ns(sl_rate{1, UINT32_MAX}), uint64_t{UINT32_MAX} * 1000000000u);

    CHECK_EQ(sl_rate_convert(3, ntsc_third, ntsc), uint64_t{9});
    CHECK_EQ(sl_rate_convert(9, ntsc, ntsc_third), uint64_t{3});
    CHECK_EQ(sl_rate_convert(10, ntsc, ntsc_third), uint64_t{3}); // whole events only
    CHECK_EQ(sl_rate_convert(1, sixty, ntsc_half), uint64_t{0});
    CHECK_EQ(sl_rate_convert(60000, sixty, ntsc), uint64_t{59940});
    CHECK_EQ(sl_rate_convert(1000000000000000000ull, ntsc, pal), uint64_t{834166666666666666});
    CHECK_EQ(sl_rate_convert(UINT64_MAX, pal, sixty), UINT64_MAX); // saturates
}
