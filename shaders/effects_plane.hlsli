// SPDX-License-Identifier: GPL-3.0-or-later
// Whether half-size texels and a point lie on one plane, from their 1 / w, which on a plane changes evenly across the
// screen: the ambient occlusion's upsample (effects_upsample.frag) and history (effects_occlusion_temporal.frag) read a
// steep plane's texels bilinearly by it, where w alone parts texels a pixel's width apart. The half-size depth pass
// keeps a texel's w toward the nearest of its samples, the more so the steeper the plane, so a texel strays from the
// plane by up to about half its step from the next; each test allows for that, and for a twentieth of the 1 / w, as
// the w-matching it stands beside does.
#ifndef SONAR_SHADERS_EFFECTS_PLANE_HLSLI
#define SONAR_SHADERS_EFFECTS_PLANE_HLSLI

// Whether a, b and c, the 1 / w of three texels in a row on the screen, change evenly through b.
bool runs_evenly(float a, float b, float c) {
    return abs(a - 2.0 * b + c) <= 0.05 * b + 0.5 * min(abs(b - a), abs(c - b));
}

// Whether a point, its 1 / w p at f within a 2 x 2 block of texels, lies on one plane with them: r holds the block's
// 1 / w at (0, 0), (1, 0), (0, 1) and (1, 1), before_x and before_y those of the texels at (-1, 0) and (0, -1), each 0
// where there is no surface. The row and the column through (0, 0) change evenly, (1, 1) lies on the plane they span,
// and so does the point. A step that runs along an axis between the block's rows, which (1, 1) alone does not show,
// breaks the column, and a point the block's texels do not hold, as one of what is seen past their edge, lies off it.
bool on_plane(float4 r, float before_x, float before_y, float2 f, float p) {
    if (!(all(r > 0.0) && before_x > 0.0 && before_y > 0.0 && p > 0.0))
        return false;
    if (!runs_evenly(before_x, r.x, r.y) || !runs_evenly(before_y, r.x, r.z))
        return false;
    const float gx = r.y - r.x, gy = r.z - r.x, slope = abs(gx) + abs(gy);
    if (abs(r.w - (r.x + gx + gy)) > 0.05 * r.x + 0.5 * slope)
        return false;
    const float plane = lerp(lerp(r.x, r.y, f.x), lerp(r.z, r.w, f.x), f.y);
    return abs(p - plane) <= 0.05 * plane + 0.75 * slope;
}

#endif
