// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11 with sonar/legacy/libm.h forced in by sonar::legacy, as a port's game units are. */
#include <math.h>
#include <string.h>

#define SL_TEST_STRING(x) #x
#define SL_TEST_NAME(x) SL_TEST_STRING(x)

int sl_test_legacy_libm_c(void);

/* The console's SDK declares and defines these otherwise, and the header gives them no prototype: after one, sqrt on
   float would conflict, and a static definition would follow a non-static declaration. */
float sqrt(float x);
static inline float sqrtf(float x) { return x * 2.0f; }
static inline float fmodf(float x, float y) { return x - y; }
long __fpclassifyf(float x);
long __fpclassifyd(double x);

int sl_test_legacy_libm_c(void) {
    if (strcmp(SL_TEST_NAME(sin), "sl_legacy_sin") != 0 || strcmp(SL_TEST_NAME(fmodf), "sl_legacy_fmodf") != 0)
        return 1;
    /* The stand-in's result, not sin's. */
    if (sin(0.5) != 2.0)
        return 2;
    if (sqrtf(3.0f) != 6.0f || fmodf(5.0f, 2.0f) != 3.0f)
        return 3;
    return 0;
}
