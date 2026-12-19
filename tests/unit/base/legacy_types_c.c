// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: sonar/legacy/types.h must be valid C. */
#include <sonar/legacy/types.h>

#include <stdint.h>

int sl_test_legacy_types_c(void);

int sl_test_legacy_types_c(void) {
    const u32 wrapped = (u32)-1;
    const s16 low = (s16)(u16)0xffffu;
    const u64 wide = (u64)1 << 40;
    if (wrapped != UINT32_MAX)
        return 1;
    if (low != -1)
        return 2;
    return wide >> 40 == 1 && sizeof(size_t) == sizeof(void*) ? 0 : 3;
}
