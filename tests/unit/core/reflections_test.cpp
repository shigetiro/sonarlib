// SPDX-License-Identifier: GPL-3.0-or-later
// Planar reflections on the CPU (render/reflections.hpp): the planes merged and chosen, held by a margin, and the
// mirror's matrix that draws the frame again about the chosen one.
#include "render/reflections.hpp"
#include "render/hit_textures.hpp"
#include "render/lights.hpp"
#include "render/shadows.hpp"

#include <sonar/render.h>

#include "sl_test.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace {

using sonar::render::PlacedReflector;
using sonar::render::PlaneChooser;
using sonar::render::ReflectPlane;
using sonar::render::ReflectUniforms;
using sonar::render::Texture;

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

// A level square piece, its side its draw's largest.
PlacedReflector level(double x, double y, double z, double largest, float f0 = sonar::render::reflect_f0) {
    return PlacedReflector{{0.0, 1.0, 0.0}, {x, y, z}, largest, f0, 0, largest * largest, largest * std::sqrt(0.5)};
}

// The clip of a camera at a place looking straight down, its view nearly the half of the world below it.
sl_mat44 looking_down(const double (&at)[3], float fov_y = 3.0f) {
    return clip_of(camera(at, 1.5707963267948966), perspective(fov_y, 1.0f, 0.1f, 1000.0f));
}

Texture texture(uint32_t width, uint32_t height, sl_texture_format format) {
    Texture t;
    t.width = width;
    t.height = height;
    t.format = format;
    return t;
}

} // namespace

TEST_CASE("the planes") {
    const double camera_at[3] = {0.0, 10.0, 0.0};
    const sl_mat44 down = looking_down(camera_at);
    ReflectPlane plane;

    // Two pieces of one pool at one height are one plane, their sizes summed; a normal turned down is turned up.
    {
        PlaneChooser chooser;
        PlacedReflector placed[2] = {level(10.0, 0.0, 0.0, 4.0), level(-10.0, 0.0, 0.0, 4.0)};
        placed[1].normal[1] = -1.0;
        REQUIRE(chooser.choose(placed, 2, camera_at, down, 1.0, plane));
        CHECK_NEAR(plane.normal[1], 1.0, 1e-12);
        CHECK_NEAR(plane.d, 0.0, 1e-12);
        CHECK_NEAR(plane.size, 2.0 * 16.0 / 200.0 * std::sqrt(0.5), 1e-9); // each seen at 45°
        CHECK_NEAR(plane.f0, sonar::render::reflect_f0, 0.0);
    }

    // Two floors a step apart are two planes: the larger is chosen at its own height, not the first's.
    {
        PlaneChooser chooser;
        const PlacedReflector placed[2] = {level(10.0, 2.5, 0.0, 189.0), level(-10.0, 0.0, 0.0, 362.0)};
        REQUIRE(chooser.choose(placed, 2, camera_at, down, 1.0, plane));
        CHECK_NEAR(plane.d, 0.0, 1e-12);
        CHECK_NEAR(plane.largest, 362.0, 0.0);
    }

    // A plane's f0 is its largest draw's: a polished floor with a pool's small piece in it is polished.
    {
        PlaneChooser chooser;
        const PlacedReflector placed[2] = {level(10.0, 0.0, 0.0, 2.0), level(-10.0, 0.0, 0.0, 6.0, 0.04f)};
        REQUIRE(chooser.choose(placed, 2, camera_at, down, 1.0, plane));
        CHECK_NEAR(plane.f0, sonar::render::polished_f0, 0.0);
        const PlacedReflector turned[2] = {placed[1], placed[0]};
        REQUIRE(chooser.choose(turned, 2, camera_at, down, 1.0, plane));
        CHECK_NEAR(plane.f0, sonar::render::polished_f0, 0.0);
    }

    // A plane 1.4 times the held one's size does not take over; one 1.6 times it does.
    {
        PlaneChooser chooser;
        PlacedReflector held = level(0.0, 0.0, 0.0, 4.0); // size 16 / 100
        REQUIRE(chooser.choose(&held, 1, camera_at, down, 1.0, plane));
        CHECK_NEAR(plane.d, 0.0, 1e-12);
        // At y = 5, 5 from the camera: area / 25 = 1.4 × 16 / 100.
        const auto area = [](double share) { return share * 16.0 / 100.0 * 25.0; };
        PlacedReflector both[2] = {held, level(0.0, 5.0, 0.0, 1.0)};
        both[1].area = area(1.4);
        REQUIRE(chooser.choose(both, 2, camera_at, down, 1.0, plane));
        CHECK_NEAR(plane.d, 0.0, 1e-12);
        both[1].area = area(1.6);
        REQUIRE(chooser.choose(both, 2, camera_at, down, 1.0, plane));
        CHECK_NEAR(plane.d, -5.0, 1e-12);
        // Held now, the first does not take it back at its own size.
        both[1].area = area(1.4);
        REQUIRE(chooser.choose(both, 2, camera_at, down, 1.0, plane));
        CHECK_NEAR(plane.d, -5.0, 1e-12);
    }

    // A ledge round a room just under the camera, seen edge on, is a thin line on the screen: the floor below it is
    // chosen, though each piece of the ledge is larger over its distance squared (2500 / 2500.25 against 100 / 125).
    {
        PlaneChooser chooser;
        const PlacedReflector placed[5] = {level(50.0, 9.5, 0.0, 50.0), level(-50.0, 9.5, 0.0, 50.0),
                                           level(0.0, 9.5, 50.0, 50.0), level(0.0, 9.5, -50.0, 50.0),
                                           level(5.0, 0.0, 0.0, 10.0)};
        REQUIRE(chooser.choose(placed, 5, camera_at, down, 1.0, plane));
        CHECK_NEAR(plane.d, 0.0, 1e-12);
        CHECK_NEAR(plane.largest, 10.0, 0.0);
    }

    // A piece the camera is over is seen as a share of the view, its area over itself, and not as a pole.
    {
        PlaneChooser chooser;
        const PlacedReflector under = level(0.0, 0.0, 0.0, 100.0);
        REQUIRE(chooser.choose(&under, 1, camera_at, down, 1.0, plane));
        CHECK_NEAR(plane.size, 1.0, 1e-12);
    }

    // A plane the camera is under is no candidate; with none, nothing is chosen.
    {
        PlaneChooser chooser;
        const PlacedReflector above = level(0.0, 20.0, 0.0, 4.0);
        CHECK(!chooser.choose(&above, 1, camera_at, down, 1.0, plane));
        CHECK(!chooser.choose(nullptr, 0, camera_at, down, 1.0, plane));
    }

    // A wall, not level, faces the camera whatever way its normal was turned.
    {
        PlaneChooser chooser;
        PlacedReflector wall = level(5.0, 0.0, 0.0, 4.0);
        wall.normal[0] = 1.0;
        wall.normal[1] = 0.0;
        REQUIRE(chooser.choose(&wall, 1, camera_at, down, 1.0, plane));
        CHECK_NEAR(plane.normal[0], -1.0, 1e-12);
        CHECK_NEAR(plane.d, 5.0, 1e-12);
    }
}

TEST_CASE("only the pieces in view") {
    // A piece out of the camera's view is no candidate, however large: beside the view, or behind the camera. One
    // whose reach comes into the view is.
    const double camera_at[3] = {0.0, 10.0, 0.0};
    const sl_mat44 down = looking_down(camera_at, 1.0f); // 10 down, the view is 5.5 to each side
    ReflectPlane plane;
    {
        PlaneChooser chooser;
        const PlacedReflector placed[2] = {level(5.0, 0.0, 0.0, 2.0), level(100.0, -5.0, 0.0, 100.0)};
        REQUIRE(chooser.choose(placed, 2, camera_at, down, 1.0, plane));
        CHECK_NEAR(plane.d, 0.0, 1e-12);
        CHECK(!chooser.choose(&placed[1], 1, camera_at, down, 1.0, plane));
        PlacedReflector reaching = placed[1];
        reaching.radius = 100.0;
        REQUIRE(chooser.choose(&reaching, 1, camera_at, down, 1.0, plane));
        CHECK_NEAR(plane.d, 5.0, 1e-12);
    }
    {
        // Looking along -z, level: a floor behind the camera is not seen, one ahead is.
        const sl_mat44 ahead = clip_of(camera(camera_at, 0.0), perspective(1.0f, 1.0f, 0.1f, 1000.0f));
        PlaneChooser chooser;
        const PlacedReflector behind = level(0.0, 0.0, 50.0, 4.0), before = level(0.0, 0.0, -50.0, 4.0);
        CHECK(!chooser.choose(&behind, 1, camera_at, ahead, 1.0, plane));
        REQUIRE(chooser.choose(&before, 1, camera_at, ahead, 1.0, plane));
    }
    {
        // An orthographic view sees all that is inside its sides, whatever its distance.
        sl_mat44 ortho{};
        ortho.m[0][0] = 0.1f;
        ortho.m[1][2] = -0.1f;
        ortho.m[2][1] = -0.001f;
        ortho.m[3][3] = 1.0f;
        PlaneChooser chooser;
        const PlacedReflector placed = level(5.0, 0.0, 5.0, 2.0);
        REQUIRE(chooser.choose(&placed, 1, camera_at, ortho, 1.0, plane));
        const PlacedReflector aside = level(50.0, 0.0, 5.0, 2.0);
        CHECK(!chooser.choose(&aside, 1, camera_at, ortho, 1.0, plane));
    }
}

TEST_CASE("a plane's height whatever the draws' order") {
    // A floor's pieces a little apart in height are one plane at their mean by area, in any order the draws come: a
    // plane at its first piece's height moved the mirror's whole floor when the draws came in another order.
    const double camera_at[3] = {0.0, 10.0, 0.0};
    const sl_mat44 down = looking_down(camera_at);
    const PlacedReflector pieces[3] = {level(-20.0, 0.0, 0.0, 100.0), level(20.0, 0.1, 0.0, 10.0),
                                       level(0.0, 0.15, 20.0, 50.0)};
    const double mean = -(0.0 * 10000.0 + 0.1 * 100.0 + 0.15 * 2500.0) / 12600.0;
    const int orders[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
    for (const auto& order : orders) {
        PlaneChooser chooser;
        ReflectPlane plane;
        const PlacedReflector placed[3] = {pieces[order[0]], pieces[order[1]], pieces[order[2]]};
        REQUIRE(chooser.choose(placed, 3, camera_at, down, 1.0, plane));
        CHECK_NEAR(plane.d, mean, 1e-12);
        CHECK_NEAR(plane.normal[1], 1.0, 1e-12);
        CHECK_NEAR(plane.area, 12600.0, 1e-9);
        CHECK_NEAR(plane.largest, 100.0, 0.0);
    }
    // Pieces in a chain, each in reach of the next and the ends not, merge from the largest in any order: the two
    // largest are one plane, chosen, and the third its own. Its f0 is the first of its equal sides in that order.
    const PlacedReflector chain[3] = {level(-20.0, 0.0, 0.0, 100.0, 0.04f), level(20.0, 0.15, 0.0, 100.0),
                                      level(0.0, 0.3, 20.0, 90.0)};
    for (const auto& order : orders) {
        PlaneChooser chooser;
        ReflectPlane plane;
        const PlacedReflector placed[3] = {chain[order[0]], chain[order[1]], chain[order[2]]};
        REQUIRE(chooser.choose(placed, 3, camera_at, down, 1.0, plane));
        CHECK_NEAR(plane.d, -0.075, 1e-12);
        CHECK_NEAR(plane.area, 20000.0, 1e-9);
        CHECK_NEAR(plane.f0, sonar::render::reflect_f0, 0.0);
    }
}

TEST_CASE("a plane fades in and out") {
    // Overtaken, the held plane falls to a weight of 0 over mirror_fade_seconds of the game's time before the larger
    // rises from 0: the mirror's share moves no more than the time's share of the fade a present. Taken at once, the
    // one floor turned from the mirror to the screen's reflection and the other back as the camera passed a size.
    const double camera_at[3] = {0.0, 10.0, 0.0};
    const sl_mat44 down = looking_down(camera_at);
    const double tick = sonar::render::mirror_fade_seconds / 8.0;
    ReflectPlane plane;
    PlaneChooser chooser;
    const PlacedReflector held = level(0.0, 0.0, 0.0, 4.0); // size 16 / 100
    REQUIRE(chooser.choose(&held, 1, camera_at, down, tick, plane));
    CHECK_NEAR(plane.weight, 1.0, 0.0); // the first, whole
    PlacedReflector both[2] = {held, level(0.0, 5.0, 0.0, 1.0)};
    both[1].area = 2.0 * 16.0 / 100.0 * 25.0; // twice the held one's size
    // The old plane's weight less the new one's, from 1 to -1.
    float share = 1.0f;
    for (int present = 0; present < 24; ++present) {
        const float before = share;
        if (chooser.choose(both, 2, camera_at, down, tick, plane)) {
            CHECK(plane.weight > 0.0f);
            CHECK(plane.weight <= 1.0f);
            share = plane.d == 0.0 ? plane.weight : -plane.weight;
            CHECK(plane.d == 0.0 || plane.d == -5.0);
        } else {
            share = 0.0f; // at the switch, neither
        }
        CHECK(std::fabs(share - before) <= 0.125f);
        CHECK(!(before < 0.0f && share > 0.0f));
    }
    CHECK_NEAR(share, -1.0, 0.0);

    // No time, no change: a paused game keeps its plane and its weight.
    PlacedReflector larger[2] = {both[1], held};
    larger[1].area = 4.0 * held.area; // 0.64, twice the held one's 0.32
    REQUIRE(chooser.choose(larger, 2, camera_at, down, 0.0, plane));
    CHECK_NEAR(plane.d, -5.0, 1e-12);
    CHECK_NEAR(plane.weight, 1.0, 0.0);

    // Two fades' time or more since the last present: the larger, whole, at once.
    REQUIRE(chooser.choose(larger, 2, camera_at, down, 1.0, plane));
    CHECK_NEAR(plane.d, 0.0, 1e-12);
    CHECK_NEAR(plane.weight, 1.0, 0.0);

    // One taken after none in view rises from 0; the first after reset() is whole.
    CHECK(!chooser.choose(nullptr, 0, camera_at, down, tick, plane));
    REQUIRE(chooser.choose(&held, 1, camera_at, down, tick, plane));
    CHECK_NEAR(plane.weight, 0.125, 0.0);
    chooser.reset();
    REQUIRE(chooser.choose(&held, 1, camera_at, down, tick, plane));
    CHECK_NEAR(plane.weight, 1.0, 0.0);

    // Its weight is the surfaces' block's.
    const sl_mat34 view = camera(camera_at, 1.0);
    const sl_mat44 projection = perspective(1.0f, 16.0f / 9.0f, 0.1f, 1000.0f);
    ReflectUniforms u;
    plane.weight = 0.25f;
    sonar::render::reflect_uniforms(&plane, false, view, projection, 1920, 1080, 1.0f, u);
    CHECK(u.trace[2] == 0.25f);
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
    // With a positive clip bias, points on the mirror plane itself are clipped without shifting reflected coordinates.
    {
        float mb[4][4];
        REQUIRE(sonar::render::mirror_matrix(plane, clip, mb, 0.05));
        const double on_plane[4] = {1.0, 0.0, -5.0, 1.0};
        double c_on[4], m_on[4];
        times(clip, on_plane, c_on);
        times(mb, c_on, m_on);
        CHECK(m_on[2] < 0.0);

        const double above[4] = {2.0, 3.0, -8.0, 1.0};
        const double reflected[4] = {2.0, -3.0, -8.0, 1.0};
        double c_ab[4], r_ab[4], m_ab[4];
        times(clip, above, c_ab);
        times(clip, reflected, r_ab);
        times(mb, c_ab, m_ab);
        CHECK_NEAR(m_ab[0], r_ab[0], 1e-3);
        CHECK_NEAR(m_ab[1], r_ab[1], 1e-3);
        CHECK_NEAR(m_ab[3], r_ab[3], 1e-3);
        CHECK(m_ab[2] > 0.0);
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
    plane.f0 = sonar::render::reflect_f0;
    ReflectUniforms u;
    sonar::render::reflect_uniforms(&plane, false, view, projection, 1920, 1080, 1.0f, u);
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
    // A polished plane's own.
    plane.f0 = sonar::render::polished_f0;
    sonar::render::reflect_uniforms(&plane, false, view, projection, 1920, 1080, 1.0f, u);
    CHECK_NEAR(u.mirror[3], 0.04, 1e-7);
    // No plane: no share.
    sonar::render::reflect_uniforms(nullptr, false, view, projection, 1920, 1080, 1.0f, u);
    CHECK_NEAR(u.mirror[2], 0.0, 0.0);
    CHECK_NEAR(u.trace[0], 0.0, 0.0);
    CHECK(u.eye[0][0] == 0.0f);
}

TEST_CASE("the march's rows") {
    using sonar::render::MarchUniforms;
    using sonar::render::ScreenHistory;
    const double at[3] = {0.0, 10.0, 20.0}, before[3] = {2.0, 11.0, 23.0};
    const sl_mat34 view = camera(at, 0.5235987755982988), previous = camera(before, 0.4);
    const sl_mat44 projection = perspective(1.0f, 16.0f / 9.0f, 0.1f, 1000.0f);
    ScreenHistory history;
    history.kept = true;
    sonar::render::clip_from_world(projection, previous, history.clip_from_world);
    const float screen[4] = {0.25f, 0.25f, -0.25f, 0.25f}, limit[4] = {0.001f, 0.002f, 0.499f, 0.498f};
    std::memcpy(history.screen, screen, sizeof screen);
    std::memcpy(history.limit, limit, sizeof limit);
    MarchUniforms m;
    REQUIRE(sonar::render::march_uniforms(history, view, m));
    CHECK(m.trace[0] == sonar::render::march_steps);
    CHECK(m.trace[1] == sonar::render::march_length);
    CHECK(m.trace[2] == sonar::render::march_thickness);
    CHECK(m.trace[3] == 0.0f);
    for (int k = 0; k < 4; ++k) {
        CHECK(m.screen[k] == screen[k]);
        CHECK(m.limit[k] == limit[k]);
    }
    // A point of the world, from this view's eye space, lands where the previous view's clip has it.
    const double p[3] = {3.0, 1.0, -4.0};
    double e[3];
    for (int r = 0; r < 3; ++r)
        e[r] = view.m[r][0] * p[0] + view.m[r][1] * p[1] + view.m[r][2] * p[2] + view.m[r][3];
    double clip[4], eye_before[4] = {0.0, 0.0, 0.0, 1.0};
    for (int r = 0; r < 3; ++r)
        eye_before[r] = previous.m[r][0] * p[0] + previous.m[r][1] * p[1] + previous.m[r][2] * p[2] + previous.m[r][3];
    for (int r = 0; r < 4; ++r)
        clip[r] = projection.m[r][0] * eye_before[0] + projection.m[r][1] * eye_before[1] +
                  projection.m[r][2] * eye_before[2] + projection.m[r][3];
    const int rows[3] = {0, 1, 3};
    for (int r = 0; r < 3; ++r) {
        const double got = m.march[r][0] * e[0] + m.march[r][1] * e[1] + m.march[r][2] * e[2] + m.march[r][3];
        CHECK_NEAR(got, clip[rows[r]], 1e-3);
    }
    // A history not kept: no march.
    history.kept = false;
    CHECK(!sonar::render::march_uniforms(history, view, m));
    CHECK(m.trace[0] == 0.0f);

    // The surfaces' block where the march was drawn and no plane: its eye rows, its share, the plane of none and the
    // march's result read.
    ReflectUniforms u;
    sonar::render::reflect_uniforms(nullptr, true, view, projection, 1920, 1080, 0.5f, u);
    CHECK_NEAR(u.mirror[2], 0.5, 0.0);
    CHECK_NEAR(u.mirror[3], 0.0, 0.0);
    CHECK(u.eye[0][0] != 0.0f);
    CHECK(u.plane[0] == 0.0f);
    CHECK(u.plane[1] == 0.0f);
    CHECK(u.plane[2] == 0.0f);
    CHECK(u.plane[3] == sonar::render::no_plane_d);
    CHECK(u.trace[0] == 1.0f);
    // A plane and the march: both.
    ReflectPlane plane;
    plane.f0 = sonar::render::reflect_f0;
    sonar::render::reflect_uniforms(&plane, true, view, projection, 1920, 1080, 1.0f, u);
    CHECK_NEAR(u.plane[3], 10.0, 1e-4);
    CHECK(u.trace[0] == 1.0f);
}

TEST_CASE("the rays' block and the added lights a hit takes") {
    using sonar::render::PlacedLight;
    using sonar::render::RayReflectUniforms;
    using sonar::render::ScreenHistory;
    const double at[3] = {0.0, 10.0, 20.0};
    const sl_mat34 view = camera(at, 0.5235987755982988);
    const sl_mat44 projection = perspective(1.0f, 16.0f / 9.0f, 0.1f, 1000.0f);
    ScreenHistory history;
    history.kept = true;
    sonar::render::clip_from_world(projection, view, history.clip_from_world);
    RayReflectUniforms u;
    REQUIRE(sonar::render::ray_reflect_uniforms(history, view, projection, 1000.0, 360, u));
    // The world rows undo the view: the eye's origin is the camera's place.
    for (int r = 0; r < 3; ++r)
        CHECK_NEAR(u.world[r][3], at[r], 1e-4);
    CHECK_NEAR(u.cone[0], 2.0 / (360.0 * (1.0 / std::tan(0.5))), 1e-7);
    CHECK_NEAR(u.cone[1], sonar::render::ray_reach * 1000.0, 1.0);
    CHECK(u.cone[2] == static_cast<float>(sonar::render::hit_copy_size));
    CHECK(u.cone[3] == static_cast<float>(sonar::render::hit_copy_levels));
    CHECK(u.light_count[0] == 0.0f);
    history.kept = false;
    CHECK(!sonar::render::ray_reflect_uniforms(history, view, projection, 1000.0, 360, u));
    history.kept = true;
    REQUIRE(sonar::render::ray_reflect_uniforms(history, view, projection, 1000.0, 360, u));

    // The surfaces' view, one of its lens whose camera stands 5 to the side (a layer drawn apart), and one of another
    // lens.
    sl_view_desc views[3]{};
    for (sl_view_desc& v : views) {
        v.target = SL_TARGET_MAIN;
        v.camera.view = view;
        v.camera.projection = projection;
    }
    views[1].camera.view.m[0][3] -= 5.0f;
    views[2].camera.view.m[0][3] -= 5.0f;
    views[2].camera.projection = perspective(0.8f, 16.0f / 9.0f, 0.1f, 1000.0f);
    const auto light = [](float x, float y, float z, float reach, uint32_t seen_in, uint32_t owner, float kind) {
        PlacedLight l{};
        l.position[0] = x, l.position[1] = y, l.position[2] = z;
        l.reach = reach;
        l.color[0] = 0.5f, l.color[1] = 0.25f, l.color[2] = x;
        l.kind = kind;
        l.view = seen_in;
        l.owner = owner;
        return l;
    };
    std::vector<PlacedLight> lights = {
        light(1.0f, 2.0f, 3.0f, 10.0f, 0, 2, 0.0f),       // an owner's alone: not taken
        light(1.0f, 2.0f, 3.0f, 10.0f, 1, 0, 1.0f),       // by its own view's camera, of the same lens: 5 over
        light(1.0f, 2.0f, 3.0f, 10.0f, 2, 0, 2.0f),       // another lens's: by the surfaces' camera, where it is
        light(0.0f, 10.0f, -1500.0f, 400.0f, 0, 0, 0.0f), // 1520 from the eye, reach 400: past the far plane
        light(0.0f, 10.0f, -1100.0f, 400.0f, 0, 0, 0.0f), // 1120 from it: taken
        light(1.0f, 2.0f, 3.0f, 0.0f, 0, 0, 0.0f),        // no reach
    };
    const auto place = [&](uint32_t i, double x, double y, double z, double reach) {
        CHECK_NEAR(u.lights[i][0][0], x, 1e-3);
        CHECK_NEAR(u.lights[i][0][1], y, 1e-3);
        CHECK_NEAR(u.lights[i][0][2], z, 1e-3);
        CHECK_NEAR(u.lights[i][0][3], reach, 1e-4);
    };
    // With fewer than ray_hit_lights valid lights, all valid ones are taken, ordered by influence near the eye.
    CHECK_EQ(
        sonar::render::place_hit_lights(lights.data(), static_cast<uint32_t>(lights.size()), views, 3, 0, 1000.0, u),
        3u);
    CHECK(u.light_count[0] == 3.0f);
    place(0, 1.0, 2.0, 3.0, 10.0);
    CHECK(u.lights[0][1][0] == 0.5f);
    CHECK(u.lights[0][1][1] == 0.25f);
    CHECK(u.lights[0][1][3] == 2.0f);
    place(1, -4.0, 2.0, 3.0, 10.0);
    CHECK(u.lights[1][1][3] == 1.0f);
    place(2, 0.0, 10.0, -1100.0, 400.0);
    // When more than ray_hit_lights are valid, the most influential around the eye win over distant dim ones.
    for (uint32_t k = 0; k < 10; ++k)
        lights.push_back(light(static_cast<float>(k), 0.0f, 0.0f, 5.0f, 0, 0, 0.0f));
    const uint32_t n =
        sonar::render::place_hit_lights(lights.data(), static_cast<uint32_t>(lights.size()), views, 3, 0, 1000.0, u);
    CHECK_EQ(n, sonar::render::ray_hit_lights);
    CHECK(u.light_count[0] == static_cast<float>(sonar::render::ray_hit_lights));
    // The brightest nearby lights (k = 9..5) and the two close reach-10 lights outrank the far dim one at z = -1100.
    place(0, 9.0, 0.0, 0.0, 5.0);
    place(1, 8.0, 0.0, 0.0, 5.0);
    place(2, 7.0, 0.0, 0.0, 5.0);
    place(3, 6.0, 0.0, 0.0, 5.0);
    place(4, 5.0, 0.0, 0.0, 5.0);
    place(5, 1.0, 2.0, 3.0, 10.0);
    place(6, -4.0, 2.0, 3.0, 10.0);
    place(7, 4.0, 0.0, 0.0, 5.0);
    // None, or a view past the views: none, and the rows zeroed.
    CHECK_EQ(sonar::render::place_hit_lights(lights.data(), 0, views, 3, 0, 1000.0, u), 0u);
    CHECK(u.light_count[0] == 0.0f);
    CHECK(u.lights[0][0][3] == 0.0f);
    CHECK_EQ(sonar::render::place_hit_lights(lights.data(), 5, views, 3, 3, 1000.0, u), 0u);
}

TEST_CASE("the kept surroundings") {
    using sonar::render::MarchUniforms;
    using sonar::render::ScreenHistory;
    using sonar::render::Surroundings;
    using sonar::render::SurroundUniforms;
    const double at[3] = {0.0, 10.0, 20.0};
    const sl_mat34 view = camera(at, 0.5235987755982988);
    const sl_mat44 projection = perspective(1.0f, 16.0f / 9.0f, 0.1f, 1000.0f);
    ScreenHistory history;
    history.kept = true;
    history.around = true;
    std::memcpy(history.eye, at, sizeof at);
    history.far = 1000.0;
    sonar::render::clip_from_world(projection, view, history.clip_from_world);
    const float screen[4] = {0.25f, 0.25f, -0.25f, 0.25f}, limit[4] = {0.001f, 0.002f, 0.499f, 0.498f};
    std::memcpy(history.screen, screen, sizeof screen);
    std::memcpy(history.limit, limit, sizeof limit);

    // None kept: due, and made about the kept camera with none before.
    Surroundings none, kept;
    CHECK(sonar::render::surround_due(history, none));
    SurroundUniforms u;
    REQUIRE(sonar::render::surround_uniforms(history, none, u, kept));
    CHECK(kept.kept);
    for (int k = 0; k < 3; ++k)
        CHECK(kept.center[k] == at[k]);
    CHECK(u.moved[3] == 0.0f);
    CHECK(u.side[0] == static_cast<float>(sonar::render::surround_side));
    CHECK(u.side[1] == 1.0f / static_cast<float>(sonar::render::surround_side));
    CHECK(u.side[2] == 1000.0f);
    for (int k = 0; k < 4; ++k) {
        CHECK(u.screen[k] == screen[k]);
        CHECK(u.limit[k] == limit[k]);
    }
    // A point of the world, as a direction from the center times its distance, lands where the kept clip has it.
    const double p[3] = {3.0, 1.0, -4.0};
    double clip[4];
    const double point[4] = {p[0], p[1], p[2], 1.0};
    times(clip_of(view, projection), point, clip);
    const int rows[3] = {0, 1, 3};
    for (int r = 0; r < 3; ++r) {
        double got = u.kept[r][3];
        for (int k = 0; k < 3; ++k)
            got += u.kept[r][k] * (p[k] - at[k]);
        CHECK_NEAR(got, clip[rows[r]], 1e-3);
    }

    // Held still: due again only after surround_still_presents presents; turned, at once.
    for (uint32_t i = 1; i < sonar::render::surround_still_presents; ++i)
        CHECK(!sonar::render::surround_due(history, kept));
    CHECK(sonar::render::surround_due(history, kept));
    Surroundings again;
    REQUIRE(sonar::render::surround_uniforms(history, kept, u, again));
    CHECK(again.still == 0u);
    CHECK(!sonar::render::surround_due(history, again));
    sonar::render::clip_from_world(projection, camera(at, 0.4), history.clip_from_world);
    CHECK(sonar::render::surround_due(history, again));

    // Moved a little: the ones before read, by the move; moved past surround_jump of the far distance: started again.
    history.eye[0] = 1.5;
    REQUIRE(sonar::render::surround_uniforms(history, kept, u, again));
    CHECK(u.moved[0] == 1.5f);
    CHECK(u.moved[1] == 0.0f);
    CHECK(u.moved[2] == 0.0f);
    CHECK(u.moved[3] == 1.0f);
    history.eye[0] = 150.0;
    REQUIRE(sonar::render::surround_uniforms(history, kept, u, again));
    CHECK(u.moved[3] == 0.0f);
    history.eye[0] = 0.0;

    // The march's rows for them: a point in the surfaces' eye space to its place in the world less the center, then
    // how far a ray goes, its steps, kept and a face's texels.
    MarchUniforms m{};
    REQUIRE(sonar::render::around_rows(kept, view, 1000.0, m));
    double e[3];
    for (int r = 0; r < 3; ++r)
        e[r] = view.m[r][0] * p[0] + view.m[r][1] * p[1] + view.m[r][2] * p[2] + view.m[r][3];
    for (int r = 0; r < 3; ++r)
        CHECK_NEAR(m.around[r][0] * e[0] + m.around[r][1] * e[1] + m.around[r][2] * e[2] + m.around[r][3], p[r] - at[r],
                   1e-4);
    CHECK(m.surround[0] == 1000.0f);
    CHECK(m.surround[1] == sonar::render::surround_steps);
    CHECK(m.surround[2] == 1.0f);
    CHECK(m.surround[3] == static_cast<float>(sonar::render::surround_side));
    // A far beyond half floats' reach: held under it.
    REQUIRE(sonar::render::around_rows(kept, view, 1.0e6, m));
    CHECK(m.surround[0] == static_cast<float>(sonar::render::surround_most_distance));
    // None kept, or no far: none, the rows zeroed.
    CHECK(!sonar::render::around_rows(none, view, 1000.0, m));
    CHECK(m.surround[2] == 0.0f);
    CHECK(m.around[0][0] == 0.0f);
    CHECK(!sonar::render::around_rows(kept, view, 0.0, m));
    // A view without perspective, or no scene kept: no update, the block zeroed and none kept after.
    history.around = false;
    CHECK(!sonar::render::surround_due(history, none));
    CHECK(!sonar::render::surround_uniforms(history, kept, u, again));
    CHECK(!again.kept);
    CHECK(u.side[0] == 0.0f);
    history.around = true;
    history.kept = false;
    CHECK(!sonar::render::surround_uniforms(history, kept, u, again));
    // And the march's own block leaves them unread.
    history.kept = true;
    REQUIRE(sonar::render::march_uniforms(history, view, m));
    CHECK(m.surround[2] == 0.0f);
}

TEST_CASE("the paint's busyness") {
    using sonar::render::detail_unmeasured;
    using sonar::render::paint_detail;
    using sonar::render::polished_detail;

    // One color: no detail.
    {
        std::vector<uint8_t> texels(16 * 16 * 4);
        for (size_t i = 0; i < texels.size(); i += 4)
            texels[i] = 90, texels[i + 1] = 120, texels[i + 2] = 60, texels[i + 3] = 255;
        CHECK(paint_detail(texture(16, 16, SL_TEXTURE_RGBA8), texels.data()) == 0);
        const uint16_t one = 0x8C47;
        std::vector<uint16_t> packed(32 * 8, one);
        CHECK(paint_detail(texture(32, 8, SL_TEXTURE_RGB565), packed.data()) == 0);
    }
    // A gradient across the width, wrapping at its edges: smooth enough to be polished.
    {
        std::vector<uint8_t> texels(64 * 64);
        for (uint32_t y = 0; y < 64; ++y)
            for (uint32_t x = 0; x < 64; ++x)
                texels[y * 64 + x] = static_cast<uint8_t>(x * 4);
        const uint8_t detail = paint_detail(texture(64, 64, SL_TEXTURE_R8), texels.data());
        CHECK(detail <= polished_detail);
    }
    // A checker of one texel, grass at its busiest: the most detail kept.
    {
        std::vector<uint8_t> texels(64 * 64);
        for (uint32_t y = 0; y < 64; ++y)
            for (uint32_t x = 0; x < 64; ++x)
                texels[y * 64 + x] = ((x ^ y) & 1) ? 255 : 0;
        CHECK(paint_detail(texture(64, 64, SL_TEXTURE_R8), texels.data()) == 254);
    }
    // A cutout mostly holes, a format not read, and no texels: unmeasured.
    {
        std::vector<uint8_t> texels(32 * 32 * 2, 0);
        for (uint32_t i = 0; i < 32 * 3; ++i)
            texels[i * 2] = 200, texels[i * 2 + 1] = 255;
        CHECK(paint_detail(texture(32, 32, SL_TEXTURE_RG8), texels.data()) == detail_unmeasured);
        CHECK(paint_detail(texture(32, 32, SL_TEXTURE_BC7), texels.data()) == detail_unmeasured);
        CHECK(paint_detail(texture(32, 32, SL_TEXTURE_R8), nullptr) == detail_unmeasured);
    }
    // A BC1 texture of one block repeated, one color: no detail.
    {
        uint8_t block[8] = {0x47, 0x8C, 0x47, 0x8C, 0, 0, 0, 0};
        std::vector<uint8_t> blocks;
        for (int i = 0; i < 16; ++i)
            blocks.insert(blocks.end(), block, block + 8);
        CHECK(paint_detail(texture(16, 16, SL_TEXTURE_BC1), blocks.data()) == 0);
    }
}

TEST_CASE("the paint's roughness") {
    using sonar::render::detail_unmeasured;
    using sonar::render::paint_roughness;
    using sonar::render::polished_detail;
    using sonar::render::reflect_rough_steps;
    using sonar::render::reflect_roughness;
    using sonar::render::roughness_step;

    // pso-rewritten's paintedRoughness: 0.45 at or under 0.03 of busyness (12), 0.95 at or over 0.15 (60), a
    // smoothstep between, rising; 0.6 unmeasured.
    CHECK(paint_roughness(0) == 0.45f);
    CHECK(paint_roughness(12) == 0.45f);
    CHECK(paint_roughness(60) == 0.95f);
    CHECK(paint_roughness(254) == 0.95f);
    CHECK_NEAR(paint_roughness(36), 0.7, 1e-6);
    CHECK(paint_roughness(detail_unmeasured) == 0.6f);
    for (uint8_t d = 12; d < 60; ++d)
        CHECK(paint_roughness(d) < paint_roughness(static_cast<uint8_t>(d + 1)));
    // Smooth enough to reflect: under 0.75, where pso-rewritten stops reflecting the screen.
    CHECK(paint_roughness(polished_detail) < 0.75f);
    CHECK(paint_roughness(polished_detail + 1) >= 0.75f);
    // Its step, the nearest of the table's three glossy ones to its paint's roughness, which rise, all under
    // pso-rewritten's end of a march through the screen at 0.75: paint alone is never as glossy as a maker's shine
    // (step 1), whatever its smoothness.
    CHECK(reflect_roughness[0] == 0.0f);
    for (uint8_t s = 1; s < reflect_rough_steps; ++s)
        CHECK(reflect_roughness[s] > reflect_roughness[s - 1]);
    CHECK(reflect_roughness[reflect_rough_steps - 1] < 0.75f);
    for (uint8_t d = 0; d <= polished_detail; ++d) {
        const uint8_t s = roughness_step(d);
        REQUIRE(s >= 2);
        REQUIRE(s < reflect_rough_steps);
        for (uint8_t o = 1; o < reflect_rough_steps; ++o)
            CHECK(std::fabs(reflect_roughness[s] - paint_roughness(d)) <=
                  std::fabs(reflect_roughness[o] - paint_roughness(d)) + 1e-6f);
    }
    CHECK(roughness_step(0) == 2);
    CHECK(roughness_step(polished_detail) == 3);
}

TEST_CASE("the levels a reflection makes") {
    using sonar::render::reflect_levels_made;
    using sonar::render::reflect_rough_steps;
    using sonar::render::reflect_roughness;

    // The mirror of a 1280x960 window, 640x480, of a full chain of 10: the roughest reads at 3.6, levels 3 and 4.
    CHECK(reflect_levels_made(10) == 5);
    CHECK(reflect_levels_made(1) == 1);
    CHECK(reflect_levels_made(2) == 2);
    // Every level the roughest reads, the one under its level and the one over, is made, or the whole chain.
    const float last = reflect_roughness[reflect_rough_steps - 1];
    for (uint32_t levels = 1; levels <= 16; ++levels) {
        const uint32_t made = reflect_levels_made(levels);
        CHECK(made >= 1);
        CHECK(made <= levels);
        CHECK((made == levels || static_cast<float>(made - 1) > last * last * static_cast<float>(levels)));
    }
}

TEST_CASE("the roughness a reflective draw reflects at, and its shine word") {
    using sonar::render::reflect_rough_steps;
    using sonar::render::reflect_roughness;
    using sonar::render::reflect_shine;
    using sonar::render::reflective_roughness;

    // A sharp one at 0, whatever its highlight; a floor with its plane at its step's; one with no plane at its
    // highlight's, in 255ths, or its step's where it has none.
    CHECK(reflective_roughness(0, 0, 120) == 0.0f);
    CHECK(reflective_roughness(0, 1, 0) == 0.0f);
    CHECK(reflective_roughness(reflect_rough_steps, 0, 120) == 0.0f);
    for (uint8_t r = 1; r < reflect_rough_steps; ++r) {
        CHECK(reflective_roughness(r, 1, 120) == reflect_roughness[r]);
        CHECK(reflective_roughness(r, 0, 0) == reflect_roughness[r]);
        CHECK(reflective_roughness(r, 0, 115) == 115.0f / 255.0f);
    }
    // f0 in the low half, the roughness in the high, each in 65535ths, clamped to 0 to 1.
    CHECK(reflect_shine(0.0f, 0.0f) == 0u);
    CHECK(reflect_shine(0.04f, 0.45f) == (2621u | 29491u << 16));
    CHECK(reflect_shine(2.0f, -1.0f) == 65535u);
    CHECK(reflect_shine(-1.0f, 1.0f) == 65535u << 16);
}

TEST_CASE("a surface's own shine") {
    using sonar::render::detail_unmeasured;
    using sonar::render::env_textures;
    using sonar::render::grazing_at;
    using sonar::render::grazing_share;
    using sonar::render::maker_gloss;
    using sonar::render::Material;
    using sonar::render::paint_gloss;
    using sonar::render::polished_detail;
    using sonar::render::reflect_rough_steps;
    using sonar::render::specular_channels;
    using sonar::render::TextureMean;
    using sonar::render::visible_share;

    // A paint's gloss: all of a polished surface's reflection at the glossiest paint, none at polished_detail's
    // roughness and past it, falling between; none unmeasured.
    CHECK_NEAR(paint_gloss(0), 1.0, 1e-6);
    CHECK_NEAR(paint_gloss(12), 1.0, 1e-6);
    CHECK(paint_gloss(polished_detail + 1) == 0.0f);
    CHECK(paint_gloss(60) == 0.0f);
    CHECK(paint_gloss(detail_unmeasured) == 0.0f);
    for (uint8_t d = 12; d < polished_detail; ++d)
        CHECK(paint_gloss(d) > paint_gloss(static_cast<uint8_t>(d + 1)));

    // The most a surface reflects, at a grazing angle: all of it sharp, water's or a dielectric's; less as it
    // roughens, a polished dielectric's at its glossiest 0.38 by Karis's terms; still over what is drawn at
    // the roughest step.
    CHECK(grazing_share(0.02f, 0) == 1.0f);
    CHECK(grazing_share(0.04f, 0) == 1.0f);
    CHECK_NEAR(grazing_share(0.04f, 1), 0.3780, 1e-3);
    for (uint8_t r = 1; r + 1 < reflect_rough_steps; ++r)
        CHECK(grazing_share(0.04f, r) > grazing_share(0.04f, static_cast<uint8_t>(r + 1)));
    CHECK(grazing_share(0.04f, reflect_rough_steps - 1) > visible_share);
    CHECK(grazing_share(0.02f, 1) < grazing_share(0.04f, 1));
    // At any roughness, a step's at its own: the glossiest paint's 0.2, 0.6's 0.09; what is drawn only up to about
    // 0.79, so a standing surface of paint rougher than that reflects nothing.
    for (uint8_t r = 0; r < reflect_rough_steps; ++r)
        CHECK(grazing_at(0.04f, sonar::render::reflect_roughness[r]) == grazing_share(0.04f, r));
    CHECK_NEAR(grazing_at(0.04f, 0.45f), 0.1973, 1e-3);
    CHECK_NEAR(grazing_at(0.04f, 0.6f), 0.0909, 1e-3);
    CHECK(grazing_at(0.04f, 0.78f) > visible_share);
    CHECK(grazing_at(0.04f, 0.8f) < visible_share);

    // A floor's paint, grey 96, and an environment map, grey 32, read at coordinates made from the normals and added:
    // a quarter of what it shows is the map's.
    Material floor;
    floor.has_combiner = true;
    sl_combiner_desc& c = floor.combiner;
    for (int t = 0; t < 4; ++t)
        for (int k = 0; k < 4; ++k)
            c.swap[t][k] = static_cast<uint8_t>(k);
    c.texgen_count = 2;
    c.texgens[0] = {SL_TEXGEN_MATRIX, SL_TEXGEN_FROM_TEXCOORD0, 0, 0, 0, 0};
    c.texgens[1] = {SL_TEXGEN_MATRIX, SL_TEXGEN_FROM_NORMAL, 0, 0, 0, 0};
    c.stage_count = 2;
    c.stages[0].color = {SL_CC_ZERO, SL_CC_ZERO,    SL_CC_ZERO, SL_CC_TEXC, SL_TEV_ADD,
                         SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    c.stages[0].texture = 0;
    c.stages[0].texcoord = 0;
    c.stages[0].channel = SL_COLOR_ZERO;
    c.stages[1].color = {SL_CC_TEXC, SL_CC_ZERO,    SL_CC_ZERO, SL_CC_CPREV, SL_TEV_ADD,
                         SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    c.stages[1].texture = 1;
    c.stages[1].texcoord = 1;
    c.stages[1].channel = SL_COLOR_ZERO;
    CHECK(env_textures(floor) == 2u);
    CHECK(specular_channels(floor) == 0u);
    TextureMean means[2];
    means[0].rgb[0] = means[0].rgb[1] = means[0].rgb[2] = 96.0f;
    means[1].rgb[0] = means[1].rgb[1] = means[1].rgb[2] = 32.0f;
    sl_draw_desc d{};
    CHECK_NEAR(maker_gloss(floor, d, means, 2, nullptr), 0.25, 1e-3);
    // A map at coordinates from the position is no environment map: no maker's gloss.
    c.texgens[1].source = SL_TEXGEN_FROM_POSITION;
    CHECK(env_textures(floor) == 0u);
    CHECK(maker_gloss(floor, d, means, 2, nullptr) == 0.0f);

    // A specular channel, grey 32, lit by a light and added to paint 96: a quarter again. Its material color is the
    // draw's; without the draw's colors, or from the mesh's colors, or lit by the diffuse angle alone, none.
    Material shiny;
    shiny.has_combiner = true;
    sl_combiner_desc& sc = shiny.combiner;
    std::memcpy(sc.swap, c.swap, sizeof sc.swap);
    sc.stage_count = 1;
    sc.stages[0].color = {SL_CC_RASC, SL_CC_ZERO,    SL_CC_ZERO, SL_CC_TEXC, SL_TEV_ADD,
                          SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    sc.stages[0].texture = 0;
    sc.stages[0].channel = SL_COLOR0A0;
    sc.channel_count = 1;
    sc.lighting[0] = {1, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                      1, SL_DIFFUSE_CLAMP,         SL_ATTENUATION_SPECULAR};
    sc.lighting[2] = sc.lighting[0];
    CHECK(specular_channels(shiny) == 1u);
    CHECK(env_textures(shiny) == 0u);
    CHECK(maker_gloss(shiny, d, means, 1, nullptr) == 0.0f);
    sl_combiner_params p{};
    const uint8_t grey[4] = {32, 32, 32, 255};
    std::memcpy(p.material[0], grey, sizeof grey);
    d.combiner_params = &p;
    CHECK_NEAR(maker_gloss(shiny, d, means, 1, nullptr), 0.25, 1e-3);
    sc.lighting[0].material_source = SL_CHANNEL_FROM_VERTEX;
    CHECK(specular_channels(shiny) == 0u);
    sc.lighting[0].material_source = SL_CHANNEL_FROM_REGISTER;
    sc.lighting[0].attenuation = SL_ATTENUATION_SPOT;
    CHECK(specular_channels(shiny) == 0u);
    CHECK(maker_gloss(shiny, d, means, 1, nullptr) == 0.0f);
}

TEST_CASE("water by its material") {
    using sonar::render::Material;
    using sonar::render::water_material;

    // A surface whose stage reads its texture 0 at coordinates 0 offset by an indirect lookup of texture 1 at
    // coordinates 1, through matrix 0.
    Material sea;
    sea.has_combiner = true;
    sl_combiner_desc& c = sea.combiner;
    c.stage_count = 1;
    c.stages[0].texture = 0;
    c.stages[0].texcoord = 0;
    c.stages[0].indirect.lookup = 0;
    c.stages[0].indirect.matrix = SL_ITM_0;
    c.indirect_count = 1;
    c.indirects[0] = {1, 1, 0, 0};
    // Still: not water. Either coordinates scrolled: water. The frame copied into the texture it offsets: water; into
    // the lookup's texture alone: not.
    CHECK(!water_material(sea, 0, 0));
    CHECK(water_material(sea, 1u << 0, 0));
    CHECK(water_material(sea, 1u << 1, 0));
    CHECK(water_material(sea, 0, 1u << 0));
    CHECK(!water_material(sea, 0, 1u << 1));
    // An indirect read that offsets nothing: no matrix, a matrix of kind 3, or a lookup past the count.
    c.stages[0].indirect.matrix = SL_ITM_OFF;
    CHECK(!water_material(sea, 3u, 1u));
    c.stages[0].indirect.matrix = static_cast<uint8_t>(3u << 2 | 1u);
    CHECK(!water_material(sea, 3u, 1u));
    c.stages[0].indirect.matrix = SL_ITM_S0;
    CHECK(water_material(sea, 3u, 1u));
    c.indirect_count = 0;
    CHECK(!water_material(sea, 3u, 1u));

    // A copy of the frame read straight, at coordinates projected from the position: the game's own mirror, not
    // water by itself.
    Material mirror;
    mirror.has_combiner = true;
    sl_combiner_desc& m = mirror.combiner;
    m.stage_count = 1;
    m.stages[0].texture = 0;
    m.stages[0].texcoord = 0;
    m.texgen_count = 1;
    m.texgens[0] = {SL_TEXGEN_MATRIX, SL_TEXGEN_FROM_POSITION, 1, 1, 0, 0};
    CHECK(!water_material(mirror, 1u, 1u));
    // No combiner: none.
    CHECK(!water_material(Material{}, 0xFFu, 0xFFu));
}

TEST_CASE("probe matrix maps all six faces to surround_direction with mirrored winding") {
    using sonar::render::probe_matrix;
    const sl_mat44 clip = perspective(1.0f, 1.0f, 1.0f, 100.0f);
    const double cam[3] = {5.0, -3.0, 2.0};
    // Invalid inputs refused.
    float out[4][4];
    CHECK(!probe_matrix(6, cam, 1.0, 100.0, clip, out));
    CHECK(!probe_matrix(0, cam, 0.0, 100.0, clip, out));
    CHECK(!probe_matrix(0, cam, 100.0, 100.0, clip, out));

    // For each face, a point along surround_direction(face, (s, t)) at forward distance d must project to
    // ndc_x = +s, ndc_y = -t (top = +1), depth z = (far*(d-near))/(d*(far-near)), and a front-facing CCW world
    // triangle facing the probe center must reverse to CW in probe NDC so entry.mirrored's flipped culling keeps it.
    const auto surround_dir = [](uint32_t face, double s, double t, double (&d)[3]) {
        switch (face) {
        case 0: d[0] = 1.0, d[1] = -t, d[2] = -s; break;
        case 1: d[0] = -1.0, d[1] = -t, d[2] = s; break;
        case 2: d[0] = s, d[1] = 1.0, d[2] = t; break;
        case 3: d[0] = s, d[1] = -1.0, d[2] = -t; break;
        case 4: d[0] = s, d[1] = -t, d[2] = 1.0; break;
        default: d[0] = -s, d[1] = -t, d[2] = -1.0; break;
        }
    };
    const auto project = [&](const float (&m)[4][4], const double (&w)[3], double (&ndc)[3], double& pw) {
        double mc[4] = {};
        for (int r = 0; r < 4; ++r)
            mc[r] = clip.m[r][0] * w[0] + clip.m[r][1] * w[1] + clip.m[r][2] * w[2] + clip.m[r][3];
        double pc[4] = {};
        for (int r = 0; r < 4; ++r)
            for (int k = 0; k < 4; ++k)
                pc[r] += double{m[r][k]} * mc[k];
        pw = pc[3];
        for (int k = 0; k < 3; ++k)
            ndc[k] = pc[k] / pc[3];
    };
    const double near_p = 1.0, far_p = 100.0;
    for (uint32_t face = 0; face < 6; ++face) {
        REQUIRE(probe_matrix(face, cam, near_p, far_p, clip, out));
        const double d_fwd = 10.0;
        const double s = 0.35, t = -0.45;
        double dir[3];
        surround_dir(face, s, t, dir);
        const double world[3] = {cam[0] + dir[0] * d_fwd, cam[1] + dir[1] * d_fwd, cam[2] + dir[2] * d_fwd};
        double ndc[3], pw = 0.0;
        project(out, world, ndc, pw);
        CHECK_NEAR(pw, d_fwd, 1e-4);
        CHECK_NEAR(ndc[0], s, 1e-4);
        CHECK_NEAR(ndc[1], -t, 1e-4);
        const double expected_z = (far_p * (d_fwd - near_p)) / (d_fwd * (far_p - near_p));
        CHECK_NEAR(ndc[2], expected_z, 1e-4);

        // Front-facing triangle centered in front of the face: normal points toward `cam` (-forward).
        // With right_cam = up x forward = -r_surround, (v0, v0 + right_cam, v0 + up) has CCW normal toward cam.
        double f[3], p_r[3], p_u[3];
        surround_dir(face, 0.0, 0.0, f);
        surround_dir(face, 1.0, 0.0, p_r);
        surround_dir(face, 0.0, -1.0, p_u);
        const double r_sur[3] = {p_r[0] - f[0], p_r[1] - f[1], p_r[2] - f[2]};
        const double u_sur[3] = {p_u[0] - f[0], p_u[1] - f[1], p_u[2] - f[2]};
        const double v0[3] = {cam[0] + f[0] * d_fwd, cam[1] + f[1] * d_fwd, cam[2] + f[2] * d_fwd};
        const double v1[3] = {v0[0] - r_sur[0], v0[1] - r_sur[1], v0[2] - r_sur[2]}; // camera-right
        const double v2[3] = {v0[0] + u_sur[0], v0[1] + u_sur[1], v0[2] + u_sur[2]}; // camera-up
        double q0[3], q1[3], q2[3], w0, w1, w2;
        project(out, v0, q0, w0);
        project(out, v1, q1, w1);
        project(out, v2, q2, w2);
        const double area2 = (q1[0] - q0[0]) * (q2[1] - q0[1]) - (q1[1] - q0[1]) * (q2[0] - q0[0]);
        CHECK(area2 < 0.0); // CW in probe NDC => kept by entry.mirrored's flipped culling
    }
}

TEST_CASE("reflect_uniforms writes world-from-eye and wave parameters") {
    const double at[3] = {12.0, 5.0, -8.0};
    const sl_mat34 view = camera(at, 0.35);
    const sl_mat44 projection = perspective(1.0f, 16.0f / 9.0f, 0.1f, 1000.0f);
    ReflectPlane plane;
    plane.f0 = sonar::render::reflect_f0;

    // Default inv_meter == 0 keeps waves disabled (wave[1] == 0, wave[2] == 0).
    ReflectUniforms off{};
    sonar::render::reflect_uniforms(&plane, true, view, projection, 1280, 720, 1.0f, off);
    CHECK_NEAR(off.wave[0], 0.0, 0.0);
    CHECK_NEAR(off.wave[1], 0.0, 0.0);
    CHECK_NEAR(off.wave[2], 0.0, 0.0);

    // Positive inv_meter populates wave time, inverse meter, and positive amplitude, and world[3][4] inverts view.
    ReflectUniforms on{};
    sonar::render::reflect_uniforms(&plane, true, view, projection, 1280, 720, 1.0f, on, 3.25f, 0.1f);
    CHECK_NEAR(on.wave[0], 3.25, 1e-6);
    CHECK_NEAR(on.wave[1], 0.1, 1e-6);
    CHECK(on.wave[2] > 0.0f);

    // Eye origin (0, 0, 0) maps back to camera world position `at`, and an arbitrary world point round-trips.
    CHECK_NEAR(on.world[0][3], at[0], 1e-4);
    CHECK_NEAR(on.world[1][3], at[1], 1e-4);
    CHECK_NEAR(on.world[2][3], at[2], 1e-4);
    const double p[3] = {-4.0, 2.5, 19.0};
    double e[3];
    for (int r = 0; r < 3; ++r)
        e[r] = view.m[r][0] * p[0] + view.m[r][1] * p[1] + view.m[r][2] * p[2] + view.m[r][3];
    double back[3];
    for (int r = 0; r < 3; ++r)
        back[r] = on.world[r][0] * e[0] + on.world[r][1] * e[1] + on.world[r][2] * e[2] + on.world[r][3];
    CHECK_NEAR(back[0], p[0], 1e-4);
    CHECK_NEAR(back[1], p[1], 1e-4);
    CHECK_NEAR(back[2], p[2], 1e-4);
}
