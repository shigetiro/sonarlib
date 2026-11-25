// SPDX-License-Identifier: GPL-3.0-or-later
/* A math library unit, compiled with SONAR_LEGACY_LIBM_UNIT as a port's MSL units are: it defines the stand-in for
   MSL's sin, and fabs inline as MSL's fdlibm.h does. legacy_libm_msl_b.c defines fabs too; the link keeps one. */
#include <math.h>

#ifndef SONAR_LEGACY_LIBM_UNIT
#error "legacy_libm_msl_a.c is compiled as a math library unit"
#endif
/* The host's classification and constants are undefined, so MSL's take their place. */
#if defined(NAN) || defined(INFINITY) || defined(HUGE_VALF) || defined(FP_NAN) || defined(fpclassify) || defined(isnan)
#error "a math library unit has the host's NAN or classification"
#endif

double (*sl_test_libm_fabs_a(void))(double);

inline double fabs(double x) { return __fabs(x); }

/* MSL's sin, sl_legacy_sin. */
double sin(double x) { return x * 4.0; }

double (*sl_test_libm_fabs_a(void))(double) { return &fabs; }
