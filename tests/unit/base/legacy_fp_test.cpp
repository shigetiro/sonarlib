#include <sonar/legacy_fp.h>
#include <sonar/legacy_math.h>

#include "sl_test.hpp"

#include <bit>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <limits>

extern "C" int sl_test_legacy_fp_c(void);

namespace {

uint64_t frsqrte_bits(uint64_t x) { return std::bit_cast<uint64_t>(sl_fp_frsqrte(std::bit_cast<double>(x))); }
uint64_t fres_bits(uint64_t x) { return std::bit_cast<uint64_t>(sl_fp_fres(std::bit_cast<double>(x))); }

double single(uint32_t bits) { return static_cast<double>(std::bit_cast<float>(bits)); }
uint32_t bits_of(float x) { return std::bit_cast<uint32_t>(x); }
uint64_t bits_of(double x) { return std::bit_cast<uint64_t>(x); }

// Singles spread over the exponents a game's math reaches, with a few zeros, denormals and infinities among them.
struct Singles {
    uint32_t state = 0x2545f491u;
    float next() {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        const uint32_t pick = state % 64;
        if (pick == 0)
            return 0.0f;
        if (pick == 1)
            return std::bit_cast<float>(state & 0x807fffffu); // a denormal
        if (pick == 2)
            return std::bit_cast<float>((state & 0x80000000u) | 0x7f800000u);
        const uint32_t exponent = 127 - 40 + (state >> 8) % 80;
        return std::bit_cast<float>((state & 0x807fffffu) | exponent << 23);
    }
};

} // namespace

TEST_CASE("frsqrte gives the hardware's estimates and special cases") {
    // Inputs and results from Dolphin's unit tests (commit 833d8c05, Source/UnitTests/Core/PowerPC/TestValues.h and
    // Source/UnitTests/Common/FloatUtilsTest.cpp, GPL-2.0-or-later).
    constexpr uint64_t inputs[] = {
        0x0000000000000000, 0x0000000000000001, 0x0000000001000000, 0x000fffffffffffff, 0x0010000000000000,
        0x0010000000000002, 0x3ff0000000000000, 0x7fefffffffffffff, 0x7ff0000000000000, 0x7ff0000000000001,
        0x7ff7ffffffffffff, 0x7ff8000000000000, 0x7fffffffffffffff, 0x8000000000000000, 0x8000000000000001,
        0x8000000001000000, 0x800fffffffffffff, 0x8010000000000000, 0x8010000000000002, 0xbff0000000000000,
        0xffefffffffffffff, 0xfff0000000000000, 0xfff0000000000001, 0xfff7ffffffffffff, 0xfff8000000000000,
        0xffffffffffffffff, 0x3800000000000000, 0x3810000000000000, 0xb800000000000000, 0xb810000000000000,
        0x3800123456789abc, 0x3810123456789abc, 0xb800123456789abc, 0xb810123456789abc, 0x3680000000000000,
        0x36a0000000000000, 0x36b0000000000000, 0xb680000000000000, 0xb6a0000000000000, 0xb6b0000000000000,
        0x3680123456789abc, 0x36a0123456789abc, 0x36b0123456789abc, 0xb680123456789abc, 0xb6a0123456789abc,
        0xb6b0123456789abc, 0x47c0000000000000, 0x47d0000000000000, 0xc7c0000000000000, 0xc7d0000000000000,
        0x37f0000000000000, 0x37e0000000000000, 0xb7f0000000000000, 0xb7e0000000000000, 0x3ff8000000000000,
        0x408f400000000000, 0xc008000000000000,
    };
    constexpr uint64_t expected[] = {
        0x7ff0000000000000, 0x617ffe8000000000, 0x60bffe8000000000, 0x5fe000082c000000, 0x5fdffe8000000000,
        0x5fdffe8000000000, 0x3feffe8000000000, 0x1ff000082c000000, 0x0000000000000000, 0x7ff8000000000001,
        0x7fffffffffffffff, 0x7ff8000000000000, 0x7fffffffffffffff, 0xfff0000000000000, 0x7ff8000000000000,
        0x7ff8000000000000, 0x7ff8000000000000, 0x7ff8000000000000, 0x7ff8000000000000, 0x7ff8000000000000,
        0x7ff8000000000000, 0x7ff8000000000000, 0xfff8000000000001, 0xffffffffffffffff, 0xfff8000000000000,
        0xffffffffffffffff, 0x43e69fa000000000, 0x43dffe8000000000, 0x7ff8000000000000, 0x7ff8000000000000,
        0x43e6936060000000, 0x43dfed3070000000, 0x7ff8000000000000, 0x7ff8000000000000, 0x44a69fa000000000,
        0x44969fa000000000, 0x448ffe8000000000, 0x7ff8000000000000, 0x7ff8000000000000, 0x7ff8000000000000,
        0x44a6936060000000, 0x4496936060000000, 0x448fed3070000000, 0x7ff8000000000000, 0x7ff8000000000000,
        0x7ff8000000000000, 0x3c069fa000000000, 0x3bfffe8000000000, 0x7ff8000000000000, 0x7ff8000000000000,
        0x43effe8000000000, 0x43f69fa000000000, 0x7ff8000000000000, 0x7ff8000000000000, 0x3fea204000000000,
        0x3fa0310800000000, 0x7ff8000000000000,
    };
    static_assert(std::size(inputs) == std::size(expected));
    for (size_t i = 0; i < std::size(inputs); ++i) {
        CHECK_EQ(frsqrte_bits(inputs[i]), expected[i]);
    }
}

TEST_CASE("fres gives the hardware's estimates and special cases") {
    // 1.0 and 2.0 read the first table entry: 0x3f7ff800 as a single, 0.99993896484375.
    CHECK_EQ(fres_bits(0x3ff0000000000000), 0x3fefff0000000000u);
    CHECK_EQ(fres_bits(0x4000000000000000), 0x3fdfff0000000000u);
    CHECK_EQ(fres_bits(0xbff0000000000000), 0xbfefff0000000000u);
    CHECK_EQ(sl_fp_fres(1.0), static_cast<double>(std::bit_cast<float>(0x3f7ff800u)));
    // Each result is a single.
    for (double x : {1.5, 3.0, 1000.0, -0.1, 7.25e-3, 6.0e20}) {
        const double r = sl_fp_fres(x);
        CHECK_EQ(static_cast<double>(static_cast<float>(r)), r);
        CHECK(std::abs(r * x - 1.0) < 1.0 / 2048);
    }
    CHECK_EQ(fres_bits(0x0000000000000000), 0x7ff0000000000000u);
    CHECK_EQ(fres_bits(0x8000000000000000), 0xfff0000000000000u);
    CHECK_EQ(fres_bits(0x7ff0000000000000), 0x0000000000000000u);
    CHECK_EQ(fres_bits(0xfff0000000000000), 0x8000000000000000u);
    CHECK_EQ(fres_bits(0x7ff0000000000001), 0x7ff8000000000001u);
    // 2^125 has a nonzero estimate, 2^126 gives zero; 2^-128 an estimate, 2^-129 the largest single.
    CHECK(fres_bits(0x47c0000000000000) != 0);
    CHECK_EQ(fres_bits(0x47d0000000000000), 0u);
    CHECK_EQ(fres_bits(0xc7d0000000000000), 0x8000000000000000u);
    CHECK(sl_fp_fres(std::bit_cast<double>(uint64_t{0x37f0000000000000})) !=
          static_cast<double>(std::numeric_limits<float>::max()));
    CHECK_EQ(sl_fp_fres(std::bit_cast<double>(uint64_t{0x37e0000000000000})),
             static_cast<double>(std::numeric_limits<float>::max()));
    CHECK_EQ(sl_fp_fres(std::bit_cast<double>(uint64_t{0xb7e0000000000000})),
             -static_cast<double>(std::numeric_limits<float>::max()));
}

TEST_CASE("fabs clears the sign bit only") {
    CHECK_EQ(sl_fp_fabs(-2.5), 2.5);
    CHECK_EQ(std::bit_cast<uint64_t>(sl_fp_fabs(-0.0)), 0u);
    CHECK_EQ(std::bit_cast<uint64_t>(sl_fp_fabs(std::bit_cast<double>(uint64_t{0xfff8000000001234}))),
             0x7ff8000000001234u);
}

TEST_CASE("fused single results round once, as the hardware does") {
    // The case from Mario Strikers Charged in Dolphin's Interpreter_FPUtils.h (commit 833d8c05): a double fma rounded
    // to single ties up to 0xbf55bf18, but the hardware rounds once, to 0xbf55bf17.
    const double a = single(0x42480000), c = single(0xbc88cc38), b = single(0x1b1c72a0);
    CHECK_EQ(bits_of(static_cast<float>(std::fma(a, c, b))), 0xbf55bf18u);
    CHECK_EQ(bits_of(sl_fp_madds(a, c, b)), 0xbf55bf17u);
    CHECK_EQ(bits_of(sl_fp_madds(a, c, b)),
             bits_of(std::fmaf(50.0f, std::bit_cast<float>(0xbc88cc38u), std::bit_cast<float>(0x1b1c72a0u))));

    // For single operands every operation is the correctly rounded single one.
    Singles r;
    int compared = 0;
    for (int i = 0; i < 200000; ++i) {
        const float x = r.next(), y = r.next(), z = r.next();
        // The host's default NaN differs from the console's, so NaN results are compared in the NaN test instead.
        const float fused = std::fmaf(x, y, z), fused_sub = std::fmaf(x, y, -z);
        if (std::isnan(fused) || std::isnan(fused_sub))
            continue;
        ++compared;
        REQUIRE_EQ(bits_of(sl_fp_madds(x, y, z)), bits_of(fused));
        REQUIRE_EQ(bits_of(sl_fp_msubs(x, y, z)), bits_of(fused_sub));
        REQUIRE_EQ(bits_of(sl_fp_nmadds(x, y, z)), bits_of(-fused));
        REQUIRE_EQ(bits_of(sl_fp_nmsubs(x, y, z)), bits_of(-fused_sub));
        if (!std::isnan(x * y))
            REQUIRE_EQ(bits_of(sl_fp_muls(x, y)), bits_of(x * y));
        if (!std::isnan(x + z)) {
            REQUIRE_EQ(bits_of(sl_fp_adds(x, z)), bits_of(x + z));
            REQUIRE_EQ(bits_of(sl_fp_subs(x, -z)), bits_of(x + z));
        }
        if (!std::isnan(x / y))
            REQUIRE_EQ(bits_of(sl_fp_divs(x, y)), bits_of(x / y));
    }
    CHECK(compared > 190000);
}

TEST_CASE("a multiply rounds its second operand to 25 bits first") {
    // 1 + 2^-24 + 2^-27 as a register value: unrounded, the product would round up to 1 + 2^-23; rounded to 25 bits
    // it is 1 + 2^-24, a tie that rounds to even.
    const double c = 1.0 + 0x1p-24 + 0x1p-27;
    CHECK_EQ(bits_of(static_cast<float>(1.0 * c)), 0x3f800001u);
    CHECK_EQ(sl_fp_muls(1.0, c), 1.0f);
    CHECK_EQ(sl_fp_muls(c, 1.0), static_cast<float>(c)); // only the second operand
    CHECK_EQ(sl_fp_madds(1.0, c, 0.0), 1.0f);
    // The rounding is half up, so 1 + 2^-25 + 2^-26 rounds to 1 + 2^-24 and the product rounds to even again.
    CHECK_EQ(sl_fp_muls(1.0, 1.0 + 0x1p-25 + 0x1p-26), 1.0f);
}

TEST_CASE("a NaN result is the first NaN operand, quieted, or the default NaN") {
    const double nan_a = std::bit_cast<double>(uint64_t{0x7ff4000000000000}); // signaling
    const double nan_b = std::bit_cast<double>(uint64_t{0xfff8000000000000});
    const double nan_c = std::bit_cast<double>(uint64_t{0x7ff8100000000000});
    CHECK_EQ(bits_of(sl_fp_madds(nan_a, nan_c, nan_b)), 0x7fe00000u);
    CHECK_EQ(bits_of(sl_fp_madds(1.0, nan_c, nan_b)), 0xffc00000u); // b before c
    CHECK_EQ(bits_of(sl_fp_madds(1.0, nan_c, 1.0)), 0x7fc08000u);
    CHECK_EQ(bits_of(sl_fp_muls(nan_b, nan_c)), 0xffc00000u);
    CHECK_EQ(bits_of(sl_fp_adds(1.0, nan_a)), 0x7fe00000u);
    const double inf = std::numeric_limits<double>::infinity();
    CHECK_EQ(bits_of(sl_fp_madds(inf, 0.0, 1.0)), 0x7fc00000u);
    CHECK_EQ(bits_of(sl_fp_subs(inf, inf)), 0x7fc00000u);
    CHECK_EQ(bits_of(sl_fp_divs(0.0, 0.0)), 0x7fc00000u);
    CHECK_EQ(bits_of(sl_fp_divs(-1.0, 0.0)), 0xff800000u);
    // The negated forms negate numbers and infinities, not NaNs.
    CHECK_EQ(sl_fp_nmadds(1.0, 2.0, 3.0), -5.0f);
    CHECK_EQ(sl_fp_nmsubs(1.0, 2.0, 3.0), 1.0f);
    CHECK_EQ(bits_of(sl_fp_nmadds(inf, 0.0, 1.0)), 0x7fc00000u);
    CHECK_EQ(bits_of(sl_fp_nmsubs(nan_b, 1.0, 1.0)), 0xffc00000u);
}

TEST_CASE("singles load exactly and store truncated") {
    CHECK_EQ(sl_fp_load_single(0x3f800000), 1.0);
    CHECK_EQ(sl_fp_load_single(0xc0490fdb), static_cast<double>(std::bit_cast<float>(0xc0490fdbu)));
    CHECK_EQ(bits_of(sl_fp_load_single(0x7f800001)), 0x7ff0000020000000u); // a signaling NaN stays signaling
    CHECK_EQ(bits_of(sl_fp_load_single(0xff800000)), 0xfff0000000000000u);
    CHECK_EQ(bits_of(sl_fp_load_single(0x80000000)), 0x8000000000000000u);
    CHECK_EQ(sl_fp_load_single(0x00000001), 0x1p-149);
    CHECK_EQ(sl_fp_load_single(0x00400000), 0x1p-127);

    CHECK_EQ(sl_fp_store_single(1.0 + 0x1p-24 + 0x1p-30), 0x3f800000u); // truncated, where rounding would go up
    CHECK_EQ(sl_fp_store_single(0x1p-149), 0x00000001u);
    CHECK_EQ(sl_fp_store_single(-0x1p-127), 0x80400000u);
    CHECK_EQ(sl_fp_store_single_ftz(0x1p-149), 0x00000000u);
    CHECK_EQ(sl_fp_store_single_ftz(-0x1p-127), 0x80000000u);
    CHECK_EQ(sl_fp_store_single_ftz(0x1p-126), 0x00800000u);
    CHECK_EQ(sl_fp_store_single(std::bit_cast<double>(uint64_t{0x7ff0000020000000})), 0x7f800001u);
    for (uint32_t bits : {0x00000000u, 0x3f800000u, 0x7f7fffffu, 0x00800000u, 0xbf55bf17u, 0x7fc00000u, 0x7f800000u})
        CHECK_EQ(sl_fp_store_single_ftz(sl_fp_load_single(bits)), bits);
}

TEST_CASE("paired-single instructions pick their lanes as the hardware does") {
    const float memory[3] = {2.0f, 3.0f, 5.0f};
    const sl_ps xy = sl_ps_load(memory);
    const sl_ps z1 = sl_ps_load1(memory + 2);
    CHECK_EQ(xy.ps0, 2.0);
    CHECK_EQ(xy.ps1, 3.0);
    CHECK_EQ(z1.ps0, 5.0);
    CHECK_EQ(z1.ps1, 1.0);

    const sl_ps m = sl_ps_make(7.0, 11.0);
    sl_ps r = sl_ps_madd(m, xy, z1); // (7 * 2 + 5, 11 * 3 + 1)
    CHECK_EQ(r.ps0, 19.0);
    CHECK_EQ(r.ps1, 34.0);
    r = sl_ps_madds0(m, xy, z1); // (7 * 2 + 5, 11 * 2 + 1)
    CHECK_EQ(r.ps0, 19.0);
    CHECK_EQ(r.ps1, 23.0);
    r = sl_ps_madds1(m, xy, z1); // (7 * 3 + 5, 11 * 3 + 1)
    CHECK_EQ(r.ps0, 26.0);
    CHECK_EQ(r.ps1, 34.0);
    r = sl_ps_muls1(m, xy);
    CHECK_EQ(r.ps0, 21.0);
    CHECK_EQ(r.ps1, 33.0);
    r = sl_ps_sum0(m, z1, xy); // (7 + 3, z1.ps1)
    CHECK_EQ(r.ps0, 10.0);
    CHECK_EQ(r.ps1, 1.0);
    r = sl_ps_sum1(m, z1, xy); // (z1.ps0, 7 + 3)
    CHECK_EQ(r.ps0, 5.0);
    CHECK_EQ(r.ps1, 10.0);
    r = sl_ps_sum0(m, sl_ps_make(0.0, 1.0 + 0x1p-30), xy); // the moved lane is rounded to single
    CHECK_EQ(r.ps1, 1.0);
    r = sl_ps_merge10(m, xy);
    CHECK_EQ(r.ps0, 11.0);
    CHECK_EQ(r.ps1, 2.0);
    r = sl_ps_sel(sl_ps_make(-0.0, -1.0), m, xy);
    CHECK_EQ(r.ps0, 7.0);
    CHECK_EQ(r.ps1, 3.0);
    r = sl_ps_neg(sl_ps_make(std::bit_cast<double>(uint64_t{0x7ff8000000000000}), 1.0));
    CHECK_EQ(bits_of(r.ps0), 0xfff8000000000000u);
    CHECK_EQ(r.ps1, -1.0);
    r = sl_ps_nabs(sl_ps_make(2.0, -2.0));
    CHECK_EQ(r.ps0, -2.0);
    CHECK_EQ(r.ps1, -2.0);
    CHECK_EQ(sl_ps_res(sl_ps_fill(1.0)).ps1, sl_fp_fres(1.0));
    CHECK_EQ(sl_ps_rsqrte(sl_ps_fill(1.0)).ps0, static_cast<double>(static_cast<float>(sl_fp_frsqrte(1.0))));

    float out[3] = {0.0f, 0.0f, -1.0f};
    sl_ps_store(out, sl_ps_make(1.5, 0x1p-140));
    sl_ps_store1(out + 1, sl_ps_make(4.0, 9.0));
    CHECK_EQ(out[0], 1.5f);
    CHECK_EQ(out[1], 4.0f);
    CHECK_EQ(out[2], -1.0f);
    sl_ps_store(out, sl_ps_make(0x1p-140, -0x1p-140)); // psq_st flushes denormals
    CHECK_EQ(bits_of(out[0]), 0u);
    CHECK_EQ(bits_of(out[1]), 0x80000000u);
    sl_fp_stfs(out, 0x1p-140); // stfs keeps them
    CHECK_EQ(out[0], 0x1p-140f);
    CHECK_EQ(sl_fp_lfs(out), 0x1p-140);
}

TEST_CASE("integer quantization scales, clamps and truncates as psq_l and psq_st do") {
    CHECK_EQ(sl_ps_dequantize(-32768, 0), -32768.0);
    CHECK_EQ(sl_ps_dequantize(65535, 0), 65535.0);
    CHECK_EQ(sl_ps_dequantize(3, 1), 1.5);
    CHECK_EQ(sl_ps_dequantize(3, -2), 12.0);
    CHECK_EQ(sl_ps_dequantize(1, -32), 0x1p32);
    CHECK_EQ(sl_ps_quantize(1.9, 0, -128, 127), 1);
    CHECK_EQ(sl_ps_quantize(-1.9, 0, -128, 127), -1);
    CHECK_EQ(sl_ps_quantize(300.0, 0, -128, 127), 127);
    CHECK_EQ(sl_ps_quantize(-300.0, 0, -128, 127), -128);
    CHECK_EQ(sl_ps_quantize(-5.0, 0, 0, 255), 0);
    CHECK_EQ(sl_ps_quantize(1.5, 1, 0, 255), 3);
    CHECK_EQ(sl_ps_quantize(1e300, 0, -32768, 32767), 32767);
    CHECK_EQ(sl_ps_quantize(std::nan(""), 0, -32768, 32767), 0);
}

TEST_CASE("integer divides give the console's results where C leaves them undefined") {
    CHECK_EQ(sl_int_divwu(7u, 2u), 3u);
    CHECK_EQ(sl_int_divwu(7u, 0u), 0u);
    CHECK_EQ(sl_int_remwu(7u, 2u), 1u);
    CHECK_EQ(sl_int_remwu(7u, 0u), 7u);
    CHECK_EQ(sl_int_divw(-7, 2), -3);
    CHECK_EQ(sl_int_remw(-7, 2), -1);
    CHECK_EQ(sl_int_divw(7, 0), 0);
    CHECK_EQ(sl_int_divw(0, 0), 0);
    CHECK_EQ(sl_int_divw(-7, 0), -1);
    CHECK_EQ(sl_int_remw(-7, 0), -7);
    CHECK_EQ(sl_int_divw(INT32_MIN, -1), -1);
    CHECK_EQ(sl_int_remw(INT32_MIN, -1), INT32_MAX); // INT32_MIN - (-1 * -1), wrapped
}

TEST_CASE("legacy_fp.h compiles as C") { CHECK_EQ(sl_test_legacy_fp_c(), 0); }
