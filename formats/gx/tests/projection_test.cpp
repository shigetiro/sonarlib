// SPDX-License-Identifier: GPL-3.0-or-later
// GX's projection as core's (projection.h): the matrices the SDK's C_MTXPerspective and C_MTXOrtho build, by their
// formulas, put the near plane at depth 0 and the far plane at w, and nothing GX does not read reaches core.
#include <sonar/fmt/gx/projection.h>

#include "sl_test.hpp"

#include <cmath>
#include <initializer_list>
#include <utility>

extern "C" int sl_test_gx_projection_c(void);

namespace {

// Clip space of a view-space point (x, y, z, 1) through m.
void clip(const sl_mat44& m, float x, float y, float z, float out[4]) {
    for (int r = 0; r < 4; ++r)
        out[r] = m.m[r][0] * x + m.m[r][1] * y + m.m[r][2] * z + m.m[r][3];
}

bool near_to(float a, float b) { return std::fabs(a - b) <= 1e-4f * (1.0f + std::fabs(b)); }

} // namespace

TEST_CASE("gx projection: a perspective one keeps GX's six values, with depth from 0 near to w far") {
    // C_MTXPerspective(60 degrees, 4:3, 1, 21000), as the SDK writes it, with a far row GX never reads.
    const float n = 1.0f, f = 21000.0f, cot = 1.0f / std::tan(0.5235988f), aspect = 4.0f / 3.0f;
    float gx[4][4] = {{cot / aspect, 0.25f, 0.125f, 9.0f},
                      {0.5f, cot, -0.0625f, 7.0f},
                      {3.0f, 5.0f, -n / (f - n), -(f * n) / (f - n)},
                      {11.0f, 13.0f, -1.0f, 17.0f}};
    sl_mat44 c{};
    sl_gx_projection_to_core(gx, 0, &c);
    CHECK_EQ(c.m[0][0], gx[0][0]);
    CHECK_EQ(c.m[0][2], gx[0][2]);
    CHECK_EQ(c.m[1][1], gx[1][1]);
    CHECK_EQ(c.m[1][2], gx[1][2]);
    CHECK_EQ(c.m[2][2], gx[2][2] - 1.0f);
    CHECK_EQ(c.m[2][3], gx[2][3]);
    CHECK_EQ(c.m[3][2], -1.0f);
    // What GX does not read of a perspective matrix is 0.
    for (const auto& [r, k] : {std::pair{0, 1}, {0, 3}, {1, 0}, {1, 3}, {2, 0}, {2, 1}, {3, 0}, {3, 1}, {3, 3}})
        CHECK_EQ(c.m[r][k], 0.0f);
    float p[4];
    clip(c, 0.0f, 0.0f, -n, p);
    CHECK(near_to(p[2], 0.0f));
    CHECK(near_to(p[3], n));
    clip(c, 0.0f, 0.0f, -f, p);
    CHECK(near_to(p[2] / p[3], 1.0f));
}

TEST_CASE("gx projection: an orthographic one keeps GX's six values, with depth from 0 near to 1 far") {
    // C_MTXOrtho(top 0, bottom 480, left 0, right 640, near 0, far 1), as DebugFont's text draws through.
    const float t = 0.0f, b = 480.0f, l = 0.0f, r = 640.0f, n = 0.0f, f = 1.0f;
    float gx[4][4] = {{2.0f / (r - l), 0.5f, 0.25f, -(r + l) / (r - l)},
                      {0.125f, 2.0f / (t - b), 3.0f, -(t + b) / (t - b)},
                      {5.0f, 7.0f, -1.0f / (f - n), -f / (f - n)},
                      {9.0f, 11.0f, 13.0f, 15.0f}};
    sl_mat44 c{};
    sl_gx_projection_to_core(gx, 1, &c);
    CHECK_EQ(c.m[0][0], gx[0][0]);
    CHECK_EQ(c.m[0][3], gx[0][3]);
    CHECK_EQ(c.m[1][1], gx[1][1]);
    CHECK_EQ(c.m[1][3], gx[1][3]);
    CHECK_EQ(c.m[2][2], gx[2][2]);
    CHECK_EQ(c.m[2][3], gx[2][3] + 1.0f);
    CHECK_EQ(c.m[3][3], 1.0f);
    for (const auto& [i, k] : {std::pair{0, 1}, {0, 2}, {1, 0}, {1, 2}, {2, 0}, {2, 1}, {3, 0}, {3, 1}, {3, 2}})
        CHECK_EQ(c.m[i][k], 0.0f);
    float p[4];
    clip(c, 0.0f, 0.0f, -n, p);
    CHECK(near_to(p[2], 0.0f));
    clip(c, 640.0f, 480.0f, -f, p);
    CHECK(near_to(p[0], 1.0f));
    CHECK(near_to(p[1], -1.0f));
    CHECK(near_to(p[2], 1.0f));
    CHECK_EQ(p[3], 1.0f);
}

TEST_CASE("gx projection: any nonzero type is orthographic, and NULL writes nothing") {
    const float gx[4][4] = {{1, 0, 0, 2}, {0, 1, 0, 3}, {0, 0, -1, -1}, {0, 0, 0, 1}};
    sl_mat44 a{}, b{};
    sl_gx_projection_to_core(gx, 1, &a);
    sl_gx_projection_to_core(gx, 7, &b);
    for (int i = 0; i < 4; ++i)
        for (int k = 0; k < 4; ++k)
            CHECK_EQ(a.m[i][k], b.m[i][k]);
    sl_mat44 kept{};
    kept.m[1][2] = 42.0f;
    sl_gx_projection_to_core(nullptr, 0, &kept);
    CHECK_EQ(kept.m[1][2], 42.0f);
    sl_gx_projection_to_core(gx, 0, nullptr);
}

// GXProject's arithmetic, written out as the SDK's GXGetProjectionv and GXProject take it, for the checks below.
static void gx_project(const float m[3][4], const float pm[7], const float vp[6], float x, float y, float z,
                       float out[3]) {
    const float ex = m[0][3] + (m[0][2] * z + (m[0][0] * x + m[0][1] * y));
    const float ey = m[1][3] + (m[1][2] * z + (m[1][0] * x + m[1][1] * y));
    const float ez = m[2][3] + (m[2][2] * z + (m[2][0] * x + m[2][1] * y));
    const bool perspective = pm[0] == 0.0f;
    const float xc = perspective ? ex * pm[1] + ez * pm[2] : pm[2] + ex * pm[1];
    const float yc = perspective ? ey * pm[3] + ez * pm[4] : pm[4] + ey * pm[3];
    const float wc = perspective ? 1.0f / -ez : 1.0f;
    const float zc = pm[6] + ez * pm[5];
    out[0] = vp[2] / 2.0f + (vp[0] + wc * (xc * vp[2] / 2.0f));
    out[1] = vp[3] / 2.0f + (vp[1] + wc * (-yc * vp[3] / 2.0f));
    out[2] = vp[5] + wc * (zc * (vp[5] - vp[4]));
}

TEST_CASE("gx project: a perspective projection places a point as GXProject does, before or behind the eye") {
    const float n = 1.0f, f = 21000.0f, cot = 1.0f / std::tan(0.5235988f), aspect = 4.0f / 3.0f;
    const float gx[4][4] = {{cot / aspect, 0.0f, 0.125f, 9.0f},
                            {0.0f, cot, -0.0625f, 7.0f},
                            {3.0f, 5.0f, -n / (f - n), -(f * n) / (f - n)},
                            {0.0f, 0.0f, -1.0f, 0.0f}};
    // GXGetProjectionv's seven values of it.
    const float pm[7] = {0.0f, gx[0][0], gx[0][2], gx[1][1], gx[1][2], gx[2][2], gx[2][3]};
    const float m[3][4] = {{0.8f, 0.0f, 0.6f, 10.0f}, {0.0f, 1.0f, 0.0f, -4.0f}, {-0.6f, 0.0f, 0.8f, -50.0f}};
    const float vp[6] = {16.0f, 8.0f, 608.0f, 448.0f, 0.0f, 1.0f};
    for (const float z : {-30.0f, 0.0f, 25.0f, 200.0f}) {
        const float position[3] = {12.5f, 3.0f, z};
        float want[3], got[3];
        gx_project(m, pm, vp, position[0], position[1], position[2], want);
        const int front = sl_gx_project(position, m, gx, 0, vp, got);
        for (int i = 0; i < 3; ++i)
            CHECK_EQ(got[i], want[i]);
        const float ez = m[2][3] + (m[2][2] * z + (m[2][0] * position[0] + m[2][1] * position[1]));
        CHECK_EQ(front, ez < 0.0f ? 1 : 0);
    }
    // The view axis lands on the viewport's center, and the near plane at depth 0.
    const float identity[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    const float flat[4][4] = {{cot / aspect, 0, 0, 0}, {0, cot, 0, 0}, {0, 0, gx[2][2], gx[2][3]}, {0, 0, -1, 0}};
    const float on_axis[3] = {0.0f, 0.0f, -n};
    float at[3];
    CHECK_EQ(sl_gx_project(on_axis, identity, flat, 0, vp, at), 1);
    CHECK(near_to(at[0], 16.0f + 304.0f));
    CHECK(near_to(at[1], 8.0f + 224.0f));
    CHECK(near_to(at[2], 0.0f));
}

TEST_CASE("gx project: an orthographic projection is always before the eye, and NULL writes nothing") {
    // C_MTXOrtho(0, 480, 0, 640, 0, 1): the game's 2D, a pixel to a unit.
    const float gx[4][4] = {
        {2.0f / 640.0f, 0, 0, -1.0f}, {0, -2.0f / 480.0f, 0, 1.0f}, {0, 0, -1.0f, -1.0f}, {0, 0, 0, 1.0f}};
    const float pm[7] = {1.0f, gx[0][0], gx[0][3], gx[1][1], gx[1][3], gx[2][2], gx[2][3]};
    const float m[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    const float vp[6] = {0.0f, 0.0f, 640.0f, 480.0f, 0.0f, 1.0f};
    const float position[3] = {100.0f, 50.0f, 5.0f};
    float want[3], got[3];
    gx_project(m, pm, vp, position[0], position[1], position[2], want);
    CHECK_EQ(sl_gx_project(position, m, gx, 1, vp, got), 1);
    for (int i = 0; i < 3; ++i)
        CHECK_EQ(got[i], want[i]);
    CHECK(near_to(got[0], 100.0f));
    CHECK(near_to(got[1], 50.0f));
    float kept[3] = {7.0f, 7.0f, 7.0f};
    CHECK_EQ(sl_gx_project(nullptr, m, gx, 1, vp, kept), 0);
    CHECK_EQ(sl_gx_project(position, nullptr, gx, 1, vp, kept), 0);
    CHECK_EQ(sl_gx_project(position, m, nullptr, 1, vp, kept), 0);
    CHECK_EQ(sl_gx_project(position, m, gx, 1, nullptr, kept), 0);
    CHECK_EQ(sl_gx_project(position, m, gx, 1, vp, nullptr), 0);
    CHECK_EQ(kept[0], 7.0f);
}

TEST_CASE("gx projection: the header is valid C") { CHECK_EQ(sl_test_gx_projection_c(), 0); }
