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
    const float matrix[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    const float point[3] = {0, 0, -2.0f}, viewport[6] = {0, 0, 640.0f, 480.0f, 0, 1.0f};
    float at[3];
    if (sl_gx_project(point, matrix, gx, 0, viewport, at) != 1 || at[0] != 320.0f || at[1] != 240.0f)
        return 2;
    return 0;
}
