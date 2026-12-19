// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/legacy/fp.h>
#include <sonar/legacy/math.h>

#include "sl_test.hpp"

#include <bit>
#include <cfenv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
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

// Doubles over a wide range of exponents, for the double fused forms.
struct Doubles {
    uint64_t state = 0x9e3779b97f4a7c15u;
    double next() {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        const uint64_t exponent = 1023 - 200 + (state >> 52) % 400;
        return std::bit_cast<double>((state & 0x800fffffffffffffu) | exponent << 52);
    }
};

uint64_t fctiw_bits(double x) { return bits_of(sl_fp_fctiw(x)); }
uint64_t fctiwz_bits(double x) { return bits_of(sl_fp_fctiwz(x)); }

// The register fctiw and fctiwz write for an integer: 0xFFF80000 in the high word.
constexpr uint64_t image(uint32_t value) { return 0xfff8000000000000u | value; }
constexpr uint64_t negative_zero_image = 0xfff8000100000000u;

// A GQR whose load and store halves both have this type and scale.
constexpr uint32_t gqr_of(uint32_t type, int scale) {
    const uint32_t half = (static_cast<uint32_t>(scale) & 0x3f) << 8 | type;
    return half << 16 | half;
}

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

TEST_CASE("float-typed single-precision helpers match the library functions bit for bit") {
    // The Mario Strikers Charged tie case.
    const float a_tie = std::bit_cast<float>(0x42480000u);
    const float c_tie = std::bit_cast<float>(0xbc88cc38u);
    const float b_tie = std::bit_cast<float>(0x1b1c72a0u);
    CHECK_EQ(bits_of(sl_fp_madds_f(a_tie, c_tie, b_tie)), 0xbf55bf17u);
    CHECK_EQ(bits_of(sl_fp_nmadds_f(a_tie, c_tie, b_tie)), 0x3f55bf17u);

    // Exhaustive cartesian product over edge floats: zeros, subnormals, normals, infinities, NaNs with payloads.
    const float edges[] = {
        0.0f,
        -0.0f,
        std::bit_cast<float>(0x00000001u), // min subnormal
        std::bit_cast<float>(0x007fffffu), // max subnormal
        std::bit_cast<float>(0x80000001u), // -min subnormal
        std::bit_cast<float>(0x00800000u), // min normal
        1.0f,
        -1.0f,
        1.0f + 0x1p-23f,
        std::bit_cast<float>(0x7f7fffffu), // FLT_MAX
        std::bit_cast<float>(0xff7fffffu), // -FLT_MAX
        std::bit_cast<float>(0x7f800000u), // +Inf
        std::bit_cast<float>(0xff800000u), // -Inf
        std::bit_cast<float>(0x7fc00123u), // qNaN 1
        std::bit_cast<float>(0xffc04567u), // -qNaN 2
        std::bit_cast<float>(0x7fc089abu), // qNaN 3
    };
    for (float x : edges) {
        for (float y : edges) {
            REQUIRE_EQ(bits_of(sl_fp_adds_f(x, y)), bits_of((sl_fp_adds)(x, y)));
            REQUIRE_EQ(bits_of(sl_fp_subs_f(x, y)), bits_of((sl_fp_subs)(x, y)));
            REQUIRE_EQ(bits_of(sl_fp_muls_f(x, y)), bits_of((sl_fp_muls)(x, y)));
            REQUIRE_EQ(bits_of(sl_fp_divs_f(x, y)), bits_of((sl_fp_divs)(x, y)));
            for (float z :
                 {0.0f, -0.0f, 1.0f, -1.0f, std::bit_cast<float>(0x00000001u), std::bit_cast<float>(0x7f7fffffu),
                  std::bit_cast<float>(0x7f800000u), std::bit_cast<float>(0xffc04567u)}) {
                REQUIRE_EQ(bits_of(sl_fp_madds_f(x, y, z)), bits_of((sl_fp_madds)(x, y, z)));
                REQUIRE_EQ(bits_of(sl_fp_msubs_f(x, y, z)), bits_of((sl_fp_msubs)(x, y, z)));
                REQUIRE_EQ(bits_of(sl_fp_nmadds_f(x, y, z)), bits_of((sl_fp_nmadds)(x, y, z)));
                REQUIRE_EQ(bits_of(sl_fp_nmsubs_f(x, y, z)), bits_of((sl_fp_nmsubs)(x, y, z)));
            }
        }
    }

    // 200,000 random singles (normals, subnormals, zeros, infinities).
    Singles r;
    for (int i = 0; i < 200000; ++i) {
        const float x = r.next(), y = r.next(), z = r.next();
        REQUIRE_EQ(bits_of(sl_fp_adds_f(x, z)), bits_of((sl_fp_adds)(x, z)));
        REQUIRE_EQ(bits_of(sl_fp_subs_f(x, z)), bits_of((sl_fp_subs)(x, z)));
        REQUIRE_EQ(bits_of(sl_fp_muls_f(x, y)), bits_of((sl_fp_muls)(x, y)));
        REQUIRE_EQ(bits_of(sl_fp_divs_f(x, y)), bits_of((sl_fp_divs)(x, y)));
        REQUIRE_EQ(bits_of(sl_fp_madds_f(x, y, z)), bits_of((sl_fp_madds)(x, y, z)));
        REQUIRE_EQ(bits_of(sl_fp_msubs_f(x, y, z)), bits_of((sl_fp_msubs)(x, y, z)));
        REQUIRE_EQ(bits_of(sl_fp_nmadds_f(x, y, z)), bits_of((sl_fp_nmadds)(x, y, z)));
        REQUIRE_EQ(bits_of(sl_fp_nmsubs_f(x, y, z)), bits_of((sl_fp_nmsubs)(x, y, z)));
    }
}

TEST_CASE("the inline forms give the library's functions' results, bit for bit") {
#if SONAR_LEGACY_FP_INLINE
    // Register values of every kind: singles, doubles of full precision (an estimate, a double result), the
    // specials (zeros, denormals of both widths, infinities, NaNs with payloads), a single's significand at any
    // exponent, and operands whose fused result lands on a single's rounding tie, which the inline forms hand to the
    // library's functions.
    Singles singles;
    Doubles doubles;
    uint64_t state = 0x6a09e667f3bcc909u;
    auto next_bits = [&state] {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return state;
    };
    auto value = [&](int kind) -> double {
        switch (kind % 7) {
        case 0:
        case 1: return singles.next();
        case 2: return doubles.next();
        case 3: { // a double denormal, zero or infinity, or a NaN with a payload
            const uint64_t bits = next_bits();
            const uint64_t pick = bits % 4;
            if (pick == 0)
                return std::bit_cast<double>(bits & 0x800fffffffffffffu);
            if (pick == 1)
                return std::bit_cast<double>(bits & 0x8000000000000000u);
            if (pick == 2)
                return std::bit_cast<double>((bits & 0x8000000000000000u) | 0x7ff0000000000000u);
            return std::bit_cast<double>(bits | 0x7ff0000000000001u);
        }
        case 4: // a single halfway between two singles
            return std::bit_cast<double>(
                (std::bit_cast<uint64_t>(static_cast<double>(singles.next())) & ~uint64_t{0x1fffffffu}) |
                uint64_t{0x10000000u});
        case 5: // a multiplier whose 25-bit rounding carries
            return std::bit_cast<double>(next_bits() | 0x000000000fffffffu);
        default: // a single's significand at any double exponent, across the edges of the exact products
            return std::bit_cast<double>((next_bits() & 0xffffffffe0000000u));
        }
    };
    int ties = 0;
    for (int i = 0; i < 1000000; ++i) {
        const uint64_t kinds = next_bits();
        const double a = value(static_cast<int>(kinds & 0xff)), c = value(static_cast<int>(kinds >> 8 & 0xff));
        double b = value(static_cast<int>(kinds >> 16 & 0xff));
        if ((kinds >> 24) % 8 == 0) // a tie by construction: b on one, a * c far below its last bit
            b = std::bit_cast<double>(0x3ff0000010000000u | (kinds >> 32 & 0x8000000000000000u)) *
                std::ldexp(1.0, static_cast<int>(kinds >> 40 & 0x3f) - 32);
        ties += (std::bit_cast<uint64_t>(std::fma(a, c, b)) & 0x1fffffffu) == 0x10000000u;
        REQUIRE_EQ(bits_of(sl_fp_adds(a, b)), bits_of((sl_fp_adds)(a, b)));
        REQUIRE_EQ(bits_of(sl_fp_subs(a, b)), bits_of((sl_fp_subs)(a, b)));
        REQUIRE_EQ(bits_of(sl_fp_muls(a, c)), bits_of((sl_fp_muls)(a, c)));
        REQUIRE_EQ(bits_of(sl_fp_divs(a, b)), bits_of((sl_fp_divs)(a, b)));
        REQUIRE_EQ(bits_of(sl_fp_madds(a, c, b)), bits_of((sl_fp_madds)(a, c, b)));
        REQUIRE_EQ(bits_of(sl_fp_msubs(a, c, b)), bits_of((sl_fp_msubs)(a, c, b)));
        REQUIRE_EQ(bits_of(sl_fp_nmadds(a, c, b)), bits_of((sl_fp_nmadds)(a, c, b)));
        REQUIRE_EQ(bits_of(sl_fp_nmsubs(a, c, b)), bits_of((sl_fp_nmsubs)(a, c, b)));
        REQUIRE_EQ(bits_of(sl_fp_madd(a, c, b)), bits_of((sl_fp_madd)(a, c, b)));
        REQUIRE_EQ(bits_of(sl_fp_msub(a, c, b)), bits_of((sl_fp_msub)(a, c, b)));
        REQUIRE_EQ(bits_of(sl_fp_nmadd(a, c, b)), bits_of((sl_fp_nmadd)(a, c, b)));
        REQUIRE_EQ(bits_of(sl_fp_nmsub(a, c, b)), bits_of((sl_fp_nmsub)(a, c, b)));
    }
    CHECK(ties > 10000);
#elif defined(__GNUC__) && (defined(__x86_64__) || defined(__aarch64__))
    CHECK(false); // GCC and Clang on these hosts take the inline forms
#endif
}

TEST_CASE("exact-product inline FMA boundaries match the library functions bit for bit") {
#if SONAR_LEGACY_FP_INLINE
    const double edge_vals[] = {
        0.0,
        -0.0,
        std::bit_cast<double>(uint64_t{0x1ff0000000000000u}), // exp 511 (below fast-path lower bound)
        std::bit_cast<double>(uint64_t{0x2000000000000000u}), // exp 512 (fast-path lower bound)
        std::bit_cast<double>(uint64_t{0x200fffffe0000000u}), // exp 512, 24-bit sig
        std::bit_cast<double>(uint64_t{0x200ffffff0000000u}), // exp 512, 28-bit sig
        std::bit_cast<double>(uint64_t{0x200ffffff8000000u}), // exp 512, 29-bit sig (fallback)
        std::bit_cast<double>(uint64_t{0x5fe0000000000000u}), // exp 1534 (fast-path upper bound)
        std::bit_cast<double>(uint64_t{0x5feffffff0000000u}), // exp 1534, 28-bit sig
        std::bit_cast<double>(uint64_t{0x5ff0000000000000u}), // exp 1535 (above fast-path upper bound)
        std::bit_cast<double>(uint64_t{0x0000000000000001u}), // min double subnormal
        std::bit_cast<double>(uint64_t{0x7ff0000000000000u}), // +Inf
        std::bit_cast<double>(uint64_t{0xfff0000000000000u}), // -Inf
        std::bit_cast<double>(uint64_t{0x7ff8000000000001u}), // qNaN
        -1.0,
        1.0,
        std::bit_cast<double>(uint64_t{0x3ff0000010000000u}), // single rounding tie
    };
    for (double a : edge_vals) {
        for (double c : edge_vals) {
            for (double b : {0.0, -0.0, 1.0, -1.0, std::bit_cast<double>(uint64_t{0x3ff0000010000000u}),
                             std::bit_cast<double>(uint64_t{0x7ff0000000000000u})}) {
                REQUIRE_EQ(bits_of(sl_fp_madds(a, c, b)), bits_of((sl_fp_madds)(a, c, b)));
                REQUIRE_EQ(bits_of(sl_fp_msubs(a, c, b)), bits_of((sl_fp_msubs)(a, c, b)));
                REQUIRE_EQ(bits_of(sl_fp_nmadds(a, c, b)), bits_of((sl_fp_nmadds)(a, c, b)));
                REQUIRE_EQ(bits_of(sl_fp_nmsubs(a, c, b)), bits_of((sl_fp_nmsubs)(a, c, b)));
                REQUIRE_EQ(bits_of(sl_fp_madd(a, c, b)), bits_of((sl_fp_madd)(a, c, b)));
                REQUIRE_EQ(bits_of(sl_fp_msub(a, c, b)), bits_of((sl_fp_msub)(a, c, b)));
                REQUIRE_EQ(bits_of(sl_fp_nmadd(a, c, b)), bits_of((sl_fp_nmadd)(a, c, b)));
                REQUIRE_EQ(bits_of(sl_fp_nmsub(a, c, b)), bits_of((sl_fp_nmsub)(a, c, b)));
            }
        }
    }
    const uint32_t single_edges[] = {0x00000000u, 0x80000000u, 0x00000001u, 0x007fffffu, 0x3f800000u, 0x7f7fffffu,
                                     0x7f800000u, 0xff800000u, 0x7f800001u, 0x7fc01234u, 0xffc01234u};
    for (uint32_t bits : single_edges) {
        REQUIRE_EQ(bits_of(sl_fp_load_single(bits)), bits_of((sl_fp_load_single)(bits)));
    }
#endif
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

TEST_CASE("the double fused forms round once, as fma does") {
    // (1 + 2^-52)^2 = 1 + 2^-51 + 2^-104: rounded first, the product cancels to 0.
    const double a = 1.0 + 0x1p-52, b = 1.0 + 0x1p-51;
    const double product = a * a;
    CHECK_EQ(product - b, 0.0);
    CHECK_EQ(sl_fp_madd(a, a, -b), 0x1p-104);
    CHECK_EQ(sl_fp_msub(a, a, b), 0x1p-104);
    CHECK_EQ(sl_fp_nmadd(a, a, -b), -0x1p-104);
    CHECK_EQ(sl_fp_nmsub(a, a, b), -0x1p-104);
    CHECK_EQ(sl_fp_madd(a, a, -b), std::fma(a, a, -b));
    // c is not rounded to 25 bits, as a single form rounds it.
    CHECK_EQ(sl_fp_madd(1.0, 1.0 + 0x1p-30, 0.0), 1.0 + 0x1p-30);
    CHECK_EQ(sl_fp_madds(1.0, 1.0 + 0x1p-30, 0.0), 1.0f);

    Doubles r;
    int compared = 0;
    for (int i = 0; i < 200000; ++i) {
        const double x = r.next(), y = r.next(), z = r.next();
        const double fused = std::fma(x, y, z), fused_sub = std::fma(x, y, -z);
        if (std::isnan(fused) || std::isnan(fused_sub))
            continue;
        ++compared;
        REQUIRE_EQ(bits_of(sl_fp_madd(x, y, z)), bits_of(fused));
        REQUIRE_EQ(bits_of(sl_fp_msub(x, y, z)), bits_of(fused_sub));
        REQUIRE_EQ(bits_of(sl_fp_nmadd(x, y, z)), bits_of(-fused));
        REQUIRE_EQ(bits_of(sl_fp_nmsub(x, y, z)), bits_of(-fused_sub));
    }
    CHECK(compared > 190000);
}

TEST_CASE("float-typed single-precision helpers match the library functions bit for bit") {
    // The Mario Strikers Charged tie case.
    const float a_tie = std::bit_cast<float>(0x42480000u);
    const float c_tie = std::bit_cast<float>(0xbc88cc38u);
    const float b_tie = std::bit_cast<float>(0x1b1c72a0u);
    CHECK_EQ(bits_of(sl_fp_madds_f(a_tie, c_tie, b_tie)), 0xbf55bf17u);
    CHECK_EQ(bits_of(sl_fp_nmadds_f(a_tie, c_tie, b_tie)), 0x3f55bf17u);

    // Exhaustive cartesian product over edge floats: zeros, subnormals, normals, infinities, NaNs with payloads.
    const float edges[] = {
        0.0f,
        -0.0f,
        std::bit_cast<float>(0x00000001u), // min subnormal
        std::bit_cast<float>(0x007fffffu), // max subnormal
        std::bit_cast<float>(0x80000001u), // -min subnormal
        std::bit_cast<float>(0x00800000u), // min normal
        1.0f,
        -1.0f,
        1.0f + 0x1p-23f,
        std::bit_cast<float>(0x7f7fffffu), // FLT_MAX
        std::bit_cast<float>(0xff7fffffu), // -FLT_MAX
        std::bit_cast<float>(0x7f800000u), // +Inf
        std::bit_cast<float>(0xff800000u), // -Inf
        std::bit_cast<float>(0x7fc00123u), // qNaN 1
        std::bit_cast<float>(0xffc04567u), // -qNaN 2
        std::bit_cast<float>(0x7fc089abu), // qNaN 3
    };
    for (float x : edges) {
        for (float y : edges) {
            REQUIRE_EQ(bits_of(sl_fp_adds_f(x, y)), bits_of((sl_fp_adds)(x, y)));
            REQUIRE_EQ(bits_of(sl_fp_subs_f(x, y)), bits_of((sl_fp_subs)(x, y)));
            REQUIRE_EQ(bits_of(sl_fp_muls_f(x, y)), bits_of((sl_fp_muls)(x, y)));
            REQUIRE_EQ(bits_of(sl_fp_divs_f(x, y)), bits_of((sl_fp_divs)(x, y)));
            for (float z :
                 {0.0f, -0.0f, 1.0f, -1.0f, std::bit_cast<float>(0x00000001u), std::bit_cast<float>(0x7f7fffffu),
                  std::bit_cast<float>(0x7f800000u), std::bit_cast<float>(0xffc04567u)}) {
                REQUIRE_EQ(bits_of(sl_fp_madds_f(x, y, z)), bits_of((sl_fp_madds)(x, y, z)));
                REQUIRE_EQ(bits_of(sl_fp_msubs_f(x, y, z)), bits_of((sl_fp_msubs)(x, y, z)));
                REQUIRE_EQ(bits_of(sl_fp_nmadds_f(x, y, z)), bits_of((sl_fp_nmadds)(x, y, z)));
                REQUIRE_EQ(bits_of(sl_fp_nmsubs_f(x, y, z)), bits_of((sl_fp_nmsubs)(x, y, z)));
            }
        }
    }

    // 200,000 random singles (normals, subnormals, zeros, infinities).
    Singles r;
    for (int i = 0; i < 200000; ++i) {
        const float x = r.next(), y = r.next(), z = r.next();
        REQUIRE_EQ(bits_of(sl_fp_adds_f(x, z)), bits_of((sl_fp_adds)(x, z)));
        REQUIRE_EQ(bits_of(sl_fp_subs_f(x, z)), bits_of((sl_fp_subs)(x, z)));
        REQUIRE_EQ(bits_of(sl_fp_muls_f(x, y)), bits_of((sl_fp_muls)(x, y)));
        REQUIRE_EQ(bits_of(sl_fp_divs_f(x, y)), bits_of((sl_fp_divs)(x, y)));
        REQUIRE_EQ(bits_of(sl_fp_madds_f(x, y, z)), bits_of((sl_fp_madds)(x, y, z)));
        REQUIRE_EQ(bits_of(sl_fp_msubs_f(x, y, z)), bits_of((sl_fp_msubs)(x, y, z)));
        REQUIRE_EQ(bits_of(sl_fp_nmadds_f(x, y, z)), bits_of((sl_fp_nmadds)(x, y, z)));
        REQUIRE_EQ(bits_of(sl_fp_nmsubs_f(x, y, z)), bits_of((sl_fp_nmsubs)(x, y, z)));
    }
}

TEST_CASE("a double fused NaN is the first NaN operand in the order a, b, c, as in the single forms") {
    const double nan_a = std::bit_cast<double>(uint64_t{0x7ff4000000000000}); // signaling
    const double nan_b = std::bit_cast<double>(uint64_t{0xfff8000000000000});
    const double nan_c = std::bit_cast<double>(uint64_t{0x7ff8100000000000});
    const double inf = std::numeric_limits<double>::infinity();
    CHECK_EQ(bits_of(sl_fp_madd(nan_a, nan_c, nan_b)), 0x7ffc000000000000u);
    CHECK_EQ(bits_of(sl_fp_madd(1.0, nan_c, nan_b)), 0xfff8000000000000u); // b before c
    CHECK_EQ(bits_of(sl_fp_madd(1.0, nan_c, 1.0)), 0x7ff8100000000000u);
    CHECK_EQ(bits_of(sl_fp_msub(1.0, 1.0, nan_b)), 0xfff8000000000000u); // b as it is, not negated
    CHECK_EQ(bits_of(sl_fp_madd(inf, 0.0, 1.0)), 0x7ff8000000000000u);
    CHECK_EQ(bits_of(sl_fp_msub(inf, 1.0, inf)), 0x7ff8000000000000u);
    // The negated forms negate numbers and infinities, not NaNs.
    CHECK_EQ(sl_fp_nmadd(1.0, 2.0, 3.0), -5.0);
    CHECK_EQ(sl_fp_nmsub(1.0, 2.0, 3.0), 1.0);
    CHECK_EQ(sl_fp_nmadd(inf, 1.0, 1.0), -inf);
    CHECK_EQ(bits_of(sl_fp_nmadd(inf, 0.0, 1.0)), 0x7ff8000000000000u);
    CHECK_EQ(bits_of(sl_fp_nmsub(nan_b, 1.0, 1.0)), 0xfff8000000000000u);
    CHECK_EQ(bits_of(sl_fp_nmsub(1.0, 1.0, nan_a)), 0x7ffc000000000000u);
}

TEST_CASE("fctiw rounds to nearest even and fctiwz truncates, saturating as the hardware does") {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    struct Case {
        double x;
        uint64_t fctiw;
        uint64_t fctiwz;
    };
    const Case cases[] = {
        {2147483647.5, image(0x7fffffff), image(0x7fffffff)},
        {-2147483647.5, image(0x80000000), image(0x80000001)},
        {2147483648.0, image(0x7fffffff), image(0x7fffffff)},
        {-2147483648.0, image(0x80000000), image(0x80000000)},
        {2147483648.5, image(0x7fffffff), image(0x7fffffff)},
        {-2147483648.5, image(0x80000000), image(0x80000000)},
        {2147483647.0, image(0x7fffffff), image(0x7fffffff)},
        {2147483646.5, image(0x7ffffffe), image(0x7ffffffe)},
        {nan, image(0x80000000), image(0x80000000)},
        {-nan, image(0x80000000), image(0x80000000)},
        {inf, image(0x7fffffff), image(0x7fffffff)},
        {-inf, image(0x80000000), image(0x80000000)},
        {0.0, image(0), image(0)},
        {-0.0, negative_zero_image, negative_zero_image},
        {-0.3, negative_zero_image, negative_zero_image},
        {-0.5, negative_zero_image, negative_zero_image},
        {0.3, image(0), image(0)},
        {0.5, image(0), image(0)},
        {0.7, image(1), image(0)},
        {1.5, image(2), image(1)},
        {2.5, image(2), image(2)},
        {-2.5, image(0xfffffffe), image(0xfffffffe)},
        {-1.5, image(0xfffffffe), image(0xffffffff)},
        {-0.7, image(0xffffffff), negative_zero_image},
        {3.5, image(4), image(3)},
        {1e300, image(0x7fffffff), image(0x7fffffff)},
        {0x1p-1074, image(0), image(0)},
    };
    for (const Case& c : cases) {
        const int before = ::sonar::test::case_failures();
        CHECK_EQ(fctiw_bits(c.x), c.fctiw);
        CHECK_EQ(fctiwz_bits(c.x), c.fctiwz);
        CHECK_EQ(static_cast<uint32_t>(sl_fp_fctiw_i32(c.x)), static_cast<uint32_t>(c.fctiw));
        CHECK_EQ(static_cast<uint32_t>(sl_fp_fctiwz_i32(c.x)), static_cast<uint32_t>(c.fctiwz));
        if (::sonar::test::case_failures() != before)
            std::printf("    at %.17g\n", c.x);
    }

#if defined(FE_UPWARD) && defined(FE_DOWNWARD) && defined(FE_TOWARDZERO)
    // Whatever the host's rounding mode.
    const int saved = std::fegetround();
    for (const int mode : {FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO}) {
        std::fesetround(mode);
        for (const Case& c : cases) {
            volatile double x = c.x;
            REQUIRE_EQ(fctiw_bits(x), c.fctiw);
            REQUIRE_EQ(fctiwz_bits(x), c.fctiwz);
            REQUIRE_EQ(static_cast<uint32_t>(sl_fp_fctiw_i32(x)), static_cast<uint32_t>(c.fctiw));
            REQUIRE_EQ(static_cast<uint32_t>(sl_fp_fctiwz_i32(x)), static_cast<uint32_t>(c.fctiwz));
        }
    }
    std::fesetround(saved);
#endif
}

TEST_CASE("sl_fp_fctiwz_i32's low bits are the console's conversion to a narrow integer") {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    // CodeWarrior's u8 and s16 conversions: fctiwz, then the low byte or halfword stored.
    CHECK_EQ(static_cast<uint8_t>(sl_fp_fctiwz_i32(-1.34)), 0xffu);
    CHECK_EQ(static_cast<uint8_t>(sl_fp_fctiwz_i32(300.9)), 44u);
    CHECK_EQ(static_cast<uint8_t>(sl_fp_fctiwz_i32(nan)), 0u);
    CHECK_EQ(static_cast<uint8_t>(sl_fp_fctiwz_i32(1e10)), 0xffu);
    CHECK_EQ(static_cast<int16_t>(sl_fp_fctiwz_i32(54192.0)), static_cast<int16_t>(static_cast<uint16_t>(0xd3b0u)));
    CHECK_EQ(static_cast<int16_t>(sl_fp_fctiwz_i32(-1e10)), 0);
    CHECK_EQ(static_cast<uint16_t>(sl_fp_fctiwz_i32(-2.5)), 0xfffeu);
    CHECK_EQ(sl_fp_fctiwz_i32(-0.0), 0);
}

TEST_CASE("stfiwx stores the low word of the register's image") {
    uint32_t memory[3] = {0x11111111u, 0x22222222u, 0x33333333u};
    sl_fp_stfiwx(&memory[1], sl_fp_fctiw(-2.5));
    CHECK_EQ(memory[0], 0x11111111u);
    CHECK_EQ(memory[1], 0xfffffffeu);
    CHECK_EQ(memory[2], 0x33333333u);
    int32_t value;
    std::memcpy(&value, &memory[1], sizeof value);
    CHECK_EQ(value, -2);
    sl_fp_stfiwx(&memory[1], sl_fp_fctiwz(-0.0));
    CHECK_EQ(memory[1], 0u);
    sl_fp_stfiwx(&memory[1], std::bit_cast<double>(uint64_t{0x123456789abcdef0}));
    CHECK_EQ(memory[1], 0x9abcdef0u);
    // Unaligned.
    unsigned char bytes[7] = {};
    sl_fp_stfiwx(bytes + 1, sl_fp_fctiwz(1234567.9));
    uint32_t stored;
    std::memcpy(&stored, bytes + 1, sizeof stored);
    CHECK_EQ(stored, 1234567u);
}

TEST_CASE("sl_fp_from_words is lfd of a high and a low word, as MusyX converts integers to doubles") {
    CHECK_EQ(bits_of(sl_fp_from_words(0x12345678u, 0x9abcdef0u)), 0x123456789abcdef0u);
    CHECK_EQ(sl_fp_from_words(0x43300000u, 0x80000000u), 4503601774854144.0); // 2^52 + 2^31
    CHECK_EQ(sl_fp_from_words(0x43300000u, 0x80000000u), 0x1p52 + 0x1p31);
    const double bias = sl_fp_from_words(0x43300000u, 0x80000000u);
    for (const int32_t x : {0, 1, -1, 7, -12345, 1000000, INT32_MAX, INT32_MIN}) {
        CHECK_EQ(sl_fp_from_words(0x43300000u, static_cast<uint32_t>(x) ^ 0x80000000u) - bias, static_cast<double>(x));
    }
}

TEST_CASE("psq_l and psq_st decode a GQR's types and scales as the hardware does") {
    CHECK_EQ(gqr_of(4, 8), 0x08040804u);
    CHECK_EQ(gqr_of(7, 8), 0x08070807u);
    CHECK_EQ(gqr_of(5, -8), 0x38053805u);

    // Each integer type, its range and a pair of values in memory.
    struct Type {
        uint32_t type;
        int32_t lo;
        int32_t hi;
        size_t size;
    };
    const Type types[] = {{4, 0, 255, 1}, {5, 0, 65535, 2}, {6, -128, 127, 1}, {7, -32768, 32767, 2}};
    for (const Type& t : types) {
        for (const int scale : {0, 8, -8}) {
            const int before = ::sonar::test::case_failures();
            const uint32_t gqr = gqr_of(t.type, scale);
            const int32_t first = t.lo < 0 ? t.lo : t.hi, second = t.lo < 0 ? 5 : 3;
            unsigned char memory[8];
            std::memset(memory, 0xaa, sizeof memory);
            const auto put = [&](unsigned char* p, int32_t v) {
                if (t.type == 4) {
                    const uint8_t x = static_cast<uint8_t>(v);
                    std::memcpy(p, &x, 1);
                } else if (t.type == 5) {
                    const uint16_t x = static_cast<uint16_t>(v);
                    std::memcpy(p, &x, 2);
                } else if (t.type == 6) {
                    const int8_t x = static_cast<int8_t>(v);
                    std::memcpy(p, &x, 1);
                } else {
                    const int16_t x = static_cast<int16_t>(v);
                    std::memcpy(p, &x, 2);
                }
            };
            const auto get = [&](const unsigned char* p) -> int32_t {
                if (t.type == 4)
                    return p[0];
                if (t.type == 5) {
                    uint16_t x;
                    std::memcpy(&x, p, 2);
                    return x;
                }
                if (t.type == 6) {
                    int8_t x;
                    std::memcpy(&x, p, 1);
                    return x;
                }
                int16_t x;
                std::memcpy(&x, p, 2);
                return x;
            };

            // A load multiplies by 2^-scale.
            put(memory, first);
            put(memory + t.size, second);
            sl_ps v = sl_ps_psq_l(memory, 0, gqr);
            CHECK_EQ(v.ps0, std::ldexp(static_cast<double>(first), -scale));
            CHECK_EQ(v.ps1, std::ldexp(static_cast<double>(second), -scale));
            v = sl_ps_psq_l(memory, 1, gqr);
            CHECK_EQ(v.ps0, std::ldexp(static_cast<double>(first), -scale));
            CHECK_EQ(v.ps1, 1.0);

            // A store multiplies by 2^scale, truncates toward zero and clamps to the type's range.
            std::memset(memory, 0xaa, sizeof memory);
            sl_ps_psq_st(memory, sl_ps_make(std::ldexp(5.75, -scale), std::ldexp(-3.5, -scale)), 0, gqr);
            CHECK_EQ(get(memory), 5);
            CHECK_EQ(get(memory + t.size), t.lo < 0 ? -3 : 0);
            CHECK_EQ(memory[2 * t.size], 0xaa);
            sl_ps_psq_st(memory, sl_ps_make(std::ldexp(t.hi + 1.0, -scale), std::ldexp(t.lo - 1.0, -scale)), 0, gqr);
            CHECK_EQ(get(memory), t.hi);
            CHECK_EQ(get(memory + t.size), t.lo);
            sl_ps_psq_st(memory, sl_ps_make(std::ldexp(t.hi + 0.5, -scale), 0.0), 0, gqr);
            CHECK_EQ(get(memory), t.hi);
            sl_ps_psq_st(memory, sl_ps_make(std::ldexp(t.lo - 1e6, -scale), std::ldexp(t.hi + 1e6, -scale)), 0, gqr);
            CHECK_EQ(get(memory), t.lo);
            CHECK_EQ(get(memory + t.size), t.hi);

            // w = 1 stores ps0 alone.
            std::memset(memory, 0xaa, sizeof memory);
            sl_ps_psq_st(memory, sl_ps_make(std::ldexp(2.0, -scale), std::ldexp(9.0, -scale)), 1, gqr);
            CHECK_EQ(get(memory), 2);
            CHECK_EQ(memory[t.size], 0xaa);
            if (::sonar::test::case_failures() != before)
                std::printf("    with type %u, scale %d\n", t.type, scale);
        }
    }

    // Two real GQRs: u8 and s16, each scaled by 8 both ways.
    const unsigned char u8s[2] = {128, 255};
    sl_ps v = sl_ps_psq_l(u8s, 0, 0x08040804u);
    CHECK_EQ(v.ps0, 0.5);
    CHECK_EQ(v.ps1, 255.0 / 256);
    unsigned char u8_out[2];
    sl_ps_psq_st(u8_out, sl_ps_make(0.5, 1.0), 0, 0x08040804u);
    CHECK_EQ(u8_out[0], 128);
    CHECK_EQ(u8_out[1], 255); // 256, clamped
    const int16_t s16s[2] = {256, -512};
    v = sl_ps_psq_l(s16s, 0, 0x08070807u);
    CHECK_EQ(v.ps0, 1.0);
    CHECK_EQ(v.ps1, -2.0);
    int16_t s16_out[2];
    sl_ps_psq_st(s16_out, sl_ps_make(200.0, -200.0), 0, 0x08070807u);
    CHECK_EQ(s16_out[0], 32767);
    CHECK_EQ(s16_out[1], -32768);
    sl_ps_psq_st(s16_out, sl_ps_make(-1.5, std::nan("")), 0, 0x08070807u);
    CHECK_EQ(s16_out[0], -384);
    CHECK_EQ(s16_out[1], 0);

    // A load reads the load half and a store the store half: here u8 unscaled in, s16 scaled by 8 out.
    const uint32_t mixed = 0x00040807u;
    v = sl_ps_psq_l(u8s, 0, mixed);
    CHECK_EQ(v.ps0, 128.0);
    CHECK_EQ(v.ps1, 255.0);
    sl_ps_psq_st(s16_out, sl_ps_make(1.0, 0.25), 0, mixed);
    CHECK_EQ(s16_out[0], 256);
    CHECK_EQ(s16_out[1], 64);

    // A float ignores the scale, and types 1 to 3 are floats too.
    for (const uint32_t type : {0u, 1u, 2u, 3u}) {
        for (const int scale : {0, 8, -8}) {
            const int before = ::sonar::test::case_failures();
            const uint32_t gqr = gqr_of(type, scale);
            const float floats[2] = {1.5f, -2.25f};
            v = sl_ps_psq_l(floats, 0, gqr);
            CHECK_EQ(v.ps0, 1.5);
            CHECK_EQ(v.ps1, -2.25);
            v = sl_ps_psq_l(floats, 1, gqr);
            CHECK_EQ(v.ps0, 1.5);
            CHECK_EQ(v.ps1, 1.0);
            float out[3] = {0.0f, 0.0f, 7.0f};
            sl_ps_psq_st(out, sl_ps_make(3.0, 0x1p-140), 0, gqr);
            CHECK_EQ(out[0], 3.0f);
            CHECK_EQ(bits_of(out[1]), 0u); // flushed, as sl_ps_store flushes it
            CHECK_EQ(out[2], 7.0f);
            sl_ps_psq_st(out, sl_ps_make(-4.0, 9.0), 1, gqr);
            CHECK_EQ(out[0], -4.0f);
            CHECK_EQ(bits_of(out[1]), 0u);
            if (::sonar::test::case_failures() != before)
                std::printf("    with type %u, scale %d\n", type, scale);
        }
    }
}

TEST_CASE("SL_PS_EA is the address d(r)") {
    float memory[4] = {1.0f, 2.0f, 3.0f, 4.0f};
    char* r3 = reinterpret_cast<char*>(memory);
    CHECK_EQ(SL_PS_EA(r3, 8), &memory[2]);
    CHECK_EQ(*SL_PS_EA(memory + 3, -4), 3.0f);
    const sl_ps v = sl_ps_load(SL_PS_EA(r3, 4));
    CHECK_EQ(v.ps0, 2.0);
    CHECK_EQ(v.ps1, 3.0);
}

TEST_CASE("rotlw and rlwinm number the mask's bits as the assembly does, the mask wrapping where mb > me") {
    CHECK_EQ(sl_int_rotlw(0x12345678u, 8), 0x34567812u);
    CHECK_EQ(sl_int_rotlw(0x80000001u, 1), 0x00000003u);
    CHECK_EQ(sl_int_rotlw(0x12345678u, 0), 0x12345678u);
    CHECK_EQ(sl_int_rotlw(0x12345678u, 32), 0x12345678u);
    CHECK_EQ(sl_int_rotlw(0x12345678u, 31), 0x091a2b3cu);

    const uint32_t x = 0x12345678u;
    CHECK_EQ(sl_int_rlwinm(x, 0, 0, 31), x);
    CHECK_EQ(sl_int_rlwinm(x, 0, 0, 0), 0u);
    CHECK_EQ(sl_int_rlwinm(0x80000001u, 0, 0, 0), 0x80000000u);
    CHECK_EQ(sl_int_rlwinm(0x80000001u, 0, 31, 31), 1u);
    CHECK_EQ(sl_int_rlwinm(x, 0, 24, 31), 0x78u);      // clrlwi x, 24
    CHECK_EQ(sl_int_rlwinm(x, 0, 0, 27), 0x12345670u); // clrrwi x, 4
    CHECK_EQ(sl_int_rlwinm(x, 4, 0, 27), x << 4);      // slwi x, 4
    CHECK_EQ(sl_int_rlwinm(x, 28, 4, 31), x >> 4);     // srwi x, 4
    CHECK_EQ(sl_int_rlwinm(x, 16, 16, 31), x >> 16);   // srwi x, 16
    CHECK_EQ(sl_int_rlwinm(x, 8, 24, 31), 0x12u);      // extrwi x, 8, 0
    // Wrapping masks: bits 28 to 31 and 0 to 3, and every bit.
    CHECK_EQ(sl_int_rlwinm(x, 0, 28, 3), 0x10000008u);
    CHECK_EQ(sl_int_rlwinm(x, 8, 28, 3), 0x30000002u);
    CHECK_EQ(sl_int_rlwinm(x, 0, 1, 0), x);
    CHECK_EQ(sl_int_rlwinm(0xffffffffu, 0, 31, 0), 0x80000001u);
    CHECK_EQ(sl_int_rlwinm(0xffffffffu, 0, 16, 15), 0xffffffffu);
    CHECK_EQ(sl_int_rlwinm(0xffffffffu, 0, 20, 11), 0xfff00fffu);
    // clrlslwi x, b, n: the low 32 - b bits shifted left by n, as rlwinm x, n, b - n, 31 - n.
    for (const uint32_t v : {0u, 1u, 0x12345678u, 0xffffffffu, 0x80000000u, 0xdeadbeefu}) {
        CHECK_EQ(sl_int_rlwinm(v, 2, 24 - 2, 31 - 2), (v & 0xffu) << 2);
        CHECK_EQ(sl_int_rlwinm(v, 3, 16 - 3, 31 - 3), (v & 0xffffu) << 3);
        CHECK_EQ(sl_int_rlwinm(v, 4, 28 - 4, 31 - 4), (v & 0xfu) << 4);
    }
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

TEST_CASE("sonar/legacy/fp.h compiles as C") { CHECK_EQ(sl_test_legacy_fp_c(), 0); }
