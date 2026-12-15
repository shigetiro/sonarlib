// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: light.h must be valid C, because a C port's seam keeps the game's lights with it. */
#include <sonar/fmt/gx/light.h>

#include <math.h>

int sl_test_gx_light_c(void);

static float quarter_turn_cosine(float radians) {
    (void)radians;
    return 0.5f;
}

int sl_test_gx_light_c(void) {
    float a[3];
    sl_gx_light_spot(60.0f, 1, quarter_turn_cosine, a);
    if (a[0] != -500.0f || a[1] != 1000.0f || a[2] != 0.0f)
        return 1;
    sl_gx_light_spot(180.0f, 1, NULL, a);
    if (a[0] != 1.0f || a[1] != 0.0f || a[2] != 0.0f)
        return 2;
    float k[3];
    sl_gx_light_distance(100.0f, 0.5f, 1, k);
    if (k[0] != 1.0f || k[1] != 0.01f || k[2] != 0.0f)
        return 3;
    return 0;
}
