// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: emu64/gfx.h must be valid C, because emu64's C glue hands the kit its commands. Lays out a
   G_ENDDL and a G_DL as the port's widened Gfx holds them. */
#include <sonar/kit/emu64/gfx.h>

int sl_test_emu64_gfx_c(void);

int sl_test_emu64_gfx_c(void) {
    static const sl_emu64_gfx list[2] = {{0xDE000000u, 0}, {0xDF000000u, 0}};
    sl_emu64_gfx call = list[0];
    call.w1 = (uintptr_t)&list[1];
    return (call.w0 >> 24) != 0xDEu || (const sl_emu64_gfx*)call.w1 != &list[1] || list[1].w0 != 0xDF000000u ||
           sizeof(sl_emu64_gfx) < sizeof(uint32_t) + sizeof(uintptr_t);
}
