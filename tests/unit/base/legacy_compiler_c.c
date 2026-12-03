// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11 with sonar/legacy/compiler.h forced in by sonar::legacy, as a port's game units are. */
#include <limits.h>
#include <stdint.h>
#include <string.h>

int sl_test_legacy_compiler_c(void);
int sl_test_cw_weak(void);
int sl_test_cw_weak_call(void);

__declspec(section ".data") int sl_test_cw_data_c = 7;
__declspec(section ".sdata2") const float sl_test_cw_sdata2_c = 1.5f;

/* The C++ file defines this function too, without weak, and its definition wins at link. */
__declspec(weak) int sl_test_cw_weak(void) { return 1; }

int sl_test_cw_weak_call(void) { return sl_test_cw_weak(); }

int sl_test_legacy_compiler_c(void) {
    if (__cntlzw(0) != 32 || __cntlzw(1) != 31 || __cntlzw(0x80000000u) != 0 || __cntlzw(0x00010000u) != 15)
        return 1;
    const uint16_t value = 0x1234;
    unsigned char bytes[4] = {0};
    memcpy(bytes + 1, &value, sizeof value);
    if (__lhbrx(&value, 0) != 0x3412 || __lhbrx(bytes, 1) != 0x3412)
        return 2;
    if (__abs(-5) != 5 || __abs(0) != 0 || __abs(INT_MIN) != INT_MIN)
        return 3;
    if (__fabs(-1.5) != 1.5 || __fabsf(-2.5f) != 2.5f)
        return 4;
    if (__frsqrte(4.0) != sl_fp_frsqrte(4.0) || __fres(3.0) != (float)sl_fp_fres(3.0))
        return 5;
    const float one_ulp = 1.0f + 0x1p-23f;
    if (__fmadds(one_ulp, one_ulp, -(1.0f + 0x1p-22f)) != 0x1p-46f || __fnmsubs(2.0f, 3.0f, 7.0f) != 1.0f ||
        __fmadd(1.0 + 0x1p-52, 1.0 + 0x1p-52, -(1.0 + 0x1p-51)) != 0x1p-104 || __fnmsub(2.0, 3.0, 7.0) != 1.0)
        return 8;
    char copy[4];
    __memcpy(copy, "abc", 4);
    int touched = 0;
    __dcbt(copy, touched++);
    __sync();
    char* stack = (char*)__alloca(16);
    memset(stack, 0x5a, 16);
    if (strcmp(copy, "abc") != 0 || touched != 1 || stack[15] != 0x5a)
        return 6;
    if (sl_test_cw_data_c != 7 || sl_test_cw_sdata2_c != 1.5f)
        return 7;
    return 0;
}

/* A static initializer as CodeWarrior's units register theirs, with the SL_CW_CTOR a port's overlay adds; compiler.h
   drops the section. The C++ file's runs first, as it is linked first. */
extern int sl_test_cw_ctor_log[4];
extern int sl_test_cw_ctor_count;

static void sl_test_cw_init_c(void) { sl_test_cw_ctor_log[sl_test_cw_ctor_count++] = 2; }

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
__declspec(section ".ctors") static void* const sl_test_cw_ctor_c = (void*)sl_test_cw_init_c;
SL_CW_CTOR(sl_test_cw_ctor_c)
#pragma GCC diagnostic pop
