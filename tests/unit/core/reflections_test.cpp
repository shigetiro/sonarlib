// SPDX-License-Identifier: GPL-3.0-or-later
// Planar reflections on the CPU (render/reflections.hpp): the planes merged and chosen, held by a margin, and the
// mirror's matrix that draws the frame again about the chosen one.
#include "render/reflections.hpp"

#include <sonar/render.h>

#include "sl_test.hpp"

#include <cmath>
#include <cstdint>

namespace {

using sonar::render::PlacedReflector;
using sonar::render::PlaneChooser;
using sonar::render::ReflectPlane;
using sonar::render::ReflectUniforms;

// A perspective projection as sl_camera has it: looking down -z, y up, depth 0 at near and w at far.
sl_mat44 perspective(float fov_y, float aspect, float near, float far) {
    const float f = 1.0f / std::tan(fov_y * 0.5f);
    const float a = far / (near - far);
    sl_mat44 p{};
    p.m[0][0] = f / aspect;
    p.m[1][1] = f;
    p.m[2][2] = a;
    p.m[2][3] = a * near;
    p.m[3][2] = -1.0f;
    return p;
}

// The eye from the world of a camera at a place, pitched down about x.
sl_mat34 camera(const double (&at)[3], double pitch) {
    const double cp = std::cos(pitch), sp = std::sin(pitch);
    const double axes[3][3] = {{1.0, 0.0, 0.0}, {0.0, cp, -sp}, {0.0, sp, cp}};
    sl_mat34 v{};
    for (int r = 0; r < 3; ++r) {
        double t = 0.0;
        for (int c = 0; c < 3; ++c) {
            v.m[r][c] = static_cast<float>(axes[r][c]);
            t -= axes[r][c] * at[c];
        }
        v.m[r][3] = static_cast<float>(t);
    }
    return v;
}

// The clip from the world of a view.
sl_mat44 clip_of(const sl_mat34& v, const sl_mat44& p) {
    sl_mat44 out{};
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            float s = 0.0f;
            for (int k = 0; k < 3; ++k)
                s += p.m[r][k] * v.m[k][c];
            if (c == 3)
                s += p.m[r][3];
            out.m[r][c] = s;
        }
    return out;
}

void times(const float (&m)[4][4], const double (&p)[4], double (&out)[4]) {
    for (int r = 0; r < 4; ++r)
        out[r] = m[r][0] * p[0] + m[r][1] * p[1] + m[r][2] * p[2] + m[r][3] * p[3];
}

void times(const sl_mat44& m, const double (&p)[4], double (&out)[4]) {
    for (int r = 0; r < 4; ++r)
        out[r] = m.m[r][0] * p[0] + m.m[r][1] * p[1] + m.m[r][2] * p[2] + m.m[r][3] * p[3];
}

PlacedReflector level(double x, double y, double z, double largest) {
    return PlacedReflector{{0.0, 1.0, 0.0}, {x, y, z}, largest};
}

} // namespace

TEST_CASE("the planes") {
    const double camera_at[3] = {0.0, 10.0, 0.0};
    ReflectPlane plane;

    // Two pieces of one pool at one height are one plane, their sizes summed; a normal turned down is turned up.
    {
        PlaneChooser chooser;
        PlacedReflector placed[2] = {level(10.0, 0.0, 0.0, 4.0), level(-10.0, 0.0, 0.0, 4.0)};
        placed[1].normal[1] = -1.0;
        REQUIRE(chooser.choose(placed, 2, camera_at, plane));
        CHECK_NEAR(plane.normal[1], 1.0, 1e-12);
        CHECK_NEAR(plane.d, 0.0, 1e-12);
        CHECK_NEAR(plane.size, 2.0 * 16.0 / 200.0, 1e-9);
    }

    // A plane 1.4 times the held one's size does not take over; one 1.6 times it does.
    {
        PlaneChooser chooser;
        PlacedReflector held = level(0.0, 0.0, 0.0, 4.0); // size 16 / 100
        REQUIRE(chooser.choose(&held, 1, camera_at, plane));
        CHECK_NEAR(plane.d, 0.0, 1e-12);
        // At y = 5, 5 from the camera: largest² / 25 = 1.4 × 16 / 100.
        PlacedReflector both[2] = {held, level(0.0, 5.0, 0.0, std::sqrt(1.4 * 16.0 / 100.0 * 25.0))};
        REQUIRE(chooser.choose(both, 2, camera_at, plane));
        CHECK_NEAR(plane.d, 0.0, 1e-12);
        both[1].largest = std::sqrt(1.6 * 16.0 / 100.0 * 25.0);
        REQUIRE(chooser.choose(both, 2, camera_at, plane));
        CHECK_NEAR(plane.d, -5.0, 1e-12);
        // Held now, the first does not take it back at its own size.
        both[1].largest = std::sqrt(1.4 * 16.0 / 100.0 * 25.0);
        REQUIRE(chooser.choose(both, 2, camera_at, plane));
        CHECK_NEAR(plane.d, -5.0, 1e-12);
    }

    // A plane the camera is under is no candidate; with none, nothing is chosen.
    {
        PlaneChooser chooser;
        const PlacedReflector above = level(0.0, 20.0, 0.0, 4.0);
        CHECK(!chooser.choose(&above, 1, camera_at, plane));
        CHECK(!chooser.choose(nullptr, 0, camera_at, plane));
    }

    // A wall, not level, faces the camera whatever way its normal was turned.
    {
        PlaneChooser chooser;
        const PlacedReflector wall{{1.0, 0.0, 0.0}, {5.0, 0.0, 0.0}, 4.0};
        REQUIRE(chooser.choose(&wall, 1, camera_at, plane));
        CHECK_NEAR(plane.normal[0], -1.0, 1e-12);
        CHECK_NEAR(plane.d, 5.0, 1e-12);
    }
}

TEST_CASE("the mirror's matrix") {
    // A camera 10 above a pool at y = 0, looking down 30 degrees.
    const double at[3] = {0.0, 10.0, 20.0};
    const sl_mat34 view = camera(at, 0.5235987755982988);
    const sl_mat44 projection = perspective(1.0f, 16.0f / 9.0f, 0.1f, 1000.0f);
    const sl_mat44 clip = clip_of(view, projection);
    ReflectPlane plane;
    plane.normal[0] = 0.0, plane.normal[1] = 1.0, plane.normal[2] = 0.0;
    plane.d = 0.0;
    float m[4][4];
    REQUIRE(sonar::render::mirror_matrix(plane, clip, m));

    // A point on the plane: the same x, y and w as in the view, at the near plane's depth, 0.
    {
        const double p[4] = {1.0, 0.0, -5.0, 1.0};
        double c[4], mirrored[4];
        times(clip, p, c);
        times(m, c, mirrored);
        CHECK_NEAR(mirrored[0], c[0], 1e-3);
        CHECK_NEAR(mirrored[1], c[1], 1e-3);
        CHECK_NEAR(mirrored[3], c[3], 1e-3);
        CHECK_NEAR(mirrored[2], 0.0, 1e-3);
    }
    // A point above it: its reflection's clip, in front of the near plane.
    {
        const double p[4] = {2.0, 3.0, -8.0, 1.0};
        const double reflected[4] = {2.0, -3.0, -8.0, 1.0};
        double c[4], r[4], mirrored[4];
        times(clip, p, c);
        times(clip, reflected, r);
        times(m, c, mirrored);
        CHECK_NEAR(mirrored[0], r[0], 1e-3);
        CHECK_NEAR(mirrored[1], r[1], 1e-3);
        CHECK_NEAR(mirrored[3], r[3], 1e-3);
        CHECK(mirrored[2] > 0.0);
    }
    // A point under it, which the mirror would put over the water: behind the near plane, clipped.
    {
        const double p[4] = {2.0, -3.0, -8.0, 1.0};
        double c[4], mirrored[4];
        times(clip, p, c);
        times(m, c, mirrored);
        CHECK(mirrored[2] < 0.0);
    }
    // A far point above the plane stays within the far plane.
    {
        const double p[4] = {0.0, 50.0, -500.0, 1.0};
        double c[4], mirrored[4];
        times(clip, p, c);
        times(m, c, mirrored);
        CHECK(mirrored[2] > 0.0);
        CHECK(mirrored[2] <= mirrored[3] * (1.0 + 1e-5));
    }
}

TEST_CASE("the surface's block") {
    const double at[3] = {0.0, 10.0, 20.0};
    const sl_mat34 view = camera(at, 0.5235987755982988);
    const sl_mat44 projection = perspective(1.0f, 16.0f / 9.0f, 0.1f, 1000.0f);
    ReflectPlane plane;
    ReflectUniforms u;
    sonar::render::reflect_uniforms(&plane, view, projection, 1920, 1080, 1.0f, u);
    // The camera, the eye's origin, is 10 above the plane.
    CHECK_NEAR(u.plane[3], 10.0, 1e-4);
    // A point of the world on the plane lies on it in eye space.
    const double p[3] = {3.0, 0.0, -4.0};
    double e[3];
    for (int r = 0; r < 3; ++r)
        e[r] = view.m[r][0] * p[0] + view.m[r][1] * p[1] + view.m[r][2] * p[2] + view.m[r][3];
    CHECK_NEAR(u.plane[0] * e[0] + u.plane[1] * e[1] + u.plane[2] * e[2] + u.plane[3], 0.0, 1e-4);
    CHECK_NEAR(u.mirror[0], 1.0 / 1920.0, 1e-9);
    CHECK_NEAR(u.mirror[1], 1.0 / 1080.0, 1e-9);
    CHECK_NEAR(u.mirror[2], 1.0, 0.0);
    CHECK_NEAR(u.mirror[3], 0.02, 1e-7);
    // No plane: no share.
    sonar::render::reflect_uniforms(nullptr, view, projection, 1920, 1080, 1.0f, u);
    CHECK_NEAR(u.mirror[2], 0.0, 0.0);
}
