// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: fog.h must be valid C, because a C port's seam keeps the game's fog with it. */
#include <sonar/fmt/gx/fog.h>

int sl_test_gx_fog_c(void);

int sl_test_gx_fog_c(void) {
    sl_gx_fog fog;
    sl_gx_fog_compute(2, 0.0f, 1.0f, 1.0f, 2.0f, &fog);
    if (fog.registers[0] != 0xEE03F000u || fog.a != 0.5f || fog.b_shift != 2 || fog.type != 2)
        return 1;
    const float projection[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, -1.0f, -2.0f}, {0, 0, -1.0f, 0}};
    uint16_t table[10];
    sl_gx_fog_range_table(512, projection, table);
    if (table[0] != 257 || table[9] != 409)
        return 2;
    sl_gx_fog_range range = {{0}, {0}, 0, 0};
    sl_gx_fog_range_adjust(1, 0xA0, table, &range);
    if (range.center != 160 || range.enabled != 1 || range.k[9] != 409)
        return 3;
    return 0;
}
