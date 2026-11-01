#include <sonar/legacy_fp.h>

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

TEST_CASE("legacy_fp.h compiles as C") { CHECK_EQ(sl_test_legacy_fp_c(), 0); }
