// SPDX-License-Identifier: GPL-3.0-or-later
/* The second math library unit defining fabs inline: see legacy_libm_msl_a.c. */
#include <math.h>

double (*sl_test_libm_fabs_b(void))(double);

inline double fabs(double x) { return __fabs(x); }

double (*sl_test_libm_fabs_b(void))(double) { return &fabs; }
