// SPDX-License-Identifier: GPL-3.0-or-later
// GX's projection as the render module's, and GXProject's projection of a point (projection.h).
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

int sl_gx_project(const float position[3], const float matrix[3][4], const float gx[4][4], int orthographic,
                  const float viewport[6], float out[3]) {
    if (!position || !matrix || !gx || !viewport || !out)
        return 0;
    const float x = position[0], y = position[1], z = position[2];
    const float (*m)[4] = matrix;
    // The point in view space, summed in GXProject's order.
    const float ex = m[0][3] + (m[0][2] * z + (m[0][0] * x + m[0][1] * y));
    const float ey = m[1][3] + (m[1][2] * z + (m[1][0] * x + m[1][1] * y));
    const float ez = m[2][3] + (m[2][2] * z + (m[2][0] * x + m[2][1] * y));
    float xc, yc, wc;
    if (!orthographic) {
        xc = ex * gx[0][0] + ez * gx[0][2];
        yc = ey * gx[1][1] + ez * gx[1][2];
        wc = 1.0f / -ez;
    } else {
        xc = gx[0][3] + ex * gx[0][0];
        yc = gx[1][3] + ey * gx[1][1];
        wc = 1.0f;
    }
    const float zc = gx[2][3] + ez * gx[2][2];
    const float* vp = viewport;
    out[0] = vp[2] / 2.0f + (vp[0] + wc * (xc * vp[2] / 2.0f));
    out[1] = vp[3] / 2.0f + (vp[1] + wc * (-yc * vp[3] / 2.0f));
    out[2] = vp[5] + wc * (zc * (vp[5] - vp[4]));
    return orthographic || ez < 0.0f ? 1 : 0;
}
