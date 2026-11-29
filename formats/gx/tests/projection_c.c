// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: projection.h must be valid C, because a C port's seam hands it the game's projection. */
#include <sonar/fmt/gx/projection.h>

int sl_test_gx_projection_c(void);

int sl_test_gx_projection_c(void) {
    const float gx[4][4] = {{2.0f, 0, 0, 0}, {0, 3.0f, 0, 0}, {0, 0, -0.5f, -0.5f}, {0, 0, -1.0f, 0}};
    sl_mat44 out;
    sl_gx_projection_to_core(gx, 0, &out);
    if (out.m[0][0] != 2.0f || out.m[1][1] != 3.0f || out.m[2][2] != -1.5f || out.m[3][2] != -1.0f)
        return 1;
    return 0;
}
