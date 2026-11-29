// SPDX-License-Identifier: GPL-3.0-or-later
// GX's projection as the render module's (projection.h).
#include <sonar/fmt/gx/projection.h>

void sl_gx_projection_to_core(const float gx[4][4], int orthographic, sl_mat44* out) {
    if (!gx || !out)
        return;
    sl_mat44 c{};
    c.m[0][0] = gx[0][0];
    c.m[1][1] = gx[1][1];
    c.m[2][2] = gx[2][2];
    c.m[2][3] = gx[2][3];
    if (orthographic) { // row 3 is 0 0 0 1
        c.m[0][3] = gx[0][3];
        c.m[1][3] = gx[1][3];
        c.m[2][3] += 1.0f;
        c.m[3][3] = 1.0f;
    } else { // row 3 is 0 0 -1 0
        c.m[0][2] = gx[0][2];
        c.m[1][2] = gx[1][2];
        c.m[2][2] -= 1.0f;
        c.m[3][2] = -1.0f;
    }
    *out = c;
}
