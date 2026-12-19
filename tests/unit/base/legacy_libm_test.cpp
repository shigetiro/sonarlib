// SPDX-License-Identifier: GPL-3.0-or-later
// sonar/legacy/libm.h, forced into this file and legacy_libm_c.c by sonar::legacy, as into a port's game units: the C
// library's math functions take MSL's names. legacy_libm_msl_a.c and legacy_libm_msl_b.c stand in for a port's MSL,
// compiled as its units are, with SONAR_LEGACY_LIBM_UNIT.
#include "sl_test.hpp"

#include <cstring>
#if defined(__has_include)
#if __has_include(<format>)
#include <format>
#endif
#endif
#include <functional>
#include <map>
#include <unordered_map>
// Again, after the forced header: the renames stay.
#include <math.h>

#define SL_TEST_STRING(x) #x
#define SL_TEST_NAME(x) SL_TEST_STRING(x)

extern "C" {
int sl_test_legacy_libm_c(void);
double (*sl_test_libm_fabs_a(void))(double);
double (*sl_test_libm_fabs_b(void))(double);
// The header gives these no prototype, as the console's SDK declares them otherwise: one with C linkage would conflict.
float sqrt(float x);
long __fpclassifyf(float x);
long __fpclassifyd(double x);
}

TEST_CASE("sin is MSL's sl_legacy_sin, which no builtin folds, in C and C++") {
    CHECK_EQ(std::strcmp(SL_TEST_NAME(sin), "sl_legacy_sin"), 0);
    CHECK_EQ(std::strcmp(SL_TEST_NAME(sqrtf), "sl_legacy_sqrtf"), 0);
    CHECK_EQ(std::strcmp(SL_TEST_NAME(__ieee754_pow), "sl_legacy___ieee754_pow"), 0);
    // The stand-in's result, not sin's.
    CHECK_EQ(sin(0.5), 2.0);
    CHECK_EQ(sl_test_legacy_libm_c(), 0);
}

TEST_CASE("fabs defined inline in two math library units links as one weak definition") {
    CHECK(sl_test_libm_fabs_a() == sl_test_libm_fabs_b());
    CHECK(&fabs == sl_test_libm_fabs_a());
    CHECK_EQ(fabs(-2.5), 2.5);
}
