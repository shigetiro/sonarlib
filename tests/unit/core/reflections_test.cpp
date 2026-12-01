// SPDX-License-Identifier: GPL-3.0-or-later
// Planar reflections on the CPU (render/reflections.hpp): the planes merged and chosen, held by a margin, and the
// mirror's matrix that draws the frame again about the chosen one.
#include "render/reflections.hpp"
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
        REQUIRE(chooser.choose(placed, 2, camera_at, down, plane));
        CHECK_NEAR(plane.normal[1], 1.0, 1e-12);
        CHECK_NEAR(plane.d, 0.0, 1e-12);
        CHECK_NEAR(plane.size, 2.0 * 16.0 / 200.0 * std::sqrt(0.5), 1e-9); // each seen at 45°
        CHECK_NEAR(plane.f0, sonar::render::reflect_f0, 0.0);
    }

    // Two floors a step apart are two planes: the larger is chosen at its own height, not the first's.
    {
        PlaneChooser chooser;
        const PlacedReflector placed[2] = {level(10.0, 2.5, 0.0, 189.0), level(-10.0, 0.0, 0.0, 362.0)};
        REQUIRE(chooser.choose(placed, 2, camera_at, down, plane));
        CHECK_NEAR(plane.d, 0.0, 1e-12);
        CHECK_NEAR(plane.largest, 362.0, 0.0);
    }

    // A plane's f0 is its largest draw's: a polished floor with a pool's small piece in it is polished.
    {
        PlaneChooser chooser;
        const PlacedReflector placed[2] = {level(10.0, 0.0, 0.0, 2.0), level(-10.0, 0.0, 0.0, 6.0, 0.04f)};
        REQUIRE(chooser.choose(placed, 2, camera_at, down, plane));
        CHECK_NEAR(plane.f0, sonar::render::polished_f0, 0.0);
        const PlacedReflector turned[2] = {placed[1], placed[0]};
        REQUIRE(chooser.choose(turned, 2, camera_at, down, plane));
        CHECK_NEAR(plane.f0, sonar::render::polished_f0, 0.0);
    }

    // A plane 1.4 times the held one's size does not take over; one 1.6 times it does.
    {
        PlaneChooser chooser;
        PlacedReflector held = level(0.0, 0.0, 0.0, 4.0); // size 16 / 100
        REQUIRE(chooser.choose(&held, 1, camera_at, down, plane));
        CHECK_NEAR(plane.d, 0.0, 1e-12);
        // At y = 5, 5 from the camera: area / 25 = 1.4 × 16 / 100.
        const auto area = [](double share) { return share * 16.0 / 100.0 * 25.0; };
        PlacedReflector both[2] = {held, level(0.0, 5.0, 0.0, 1.0)};
        both[1].area = area(1.4);
        REQUIRE(chooser.choose(both, 2, camera_at, down, plane));
        CHECK_NEAR(plane.d, 0.0, 1e-12);
        both[1].area = area(1.6);
        REQUIRE(chooser.choose(both, 2, camera_at, down, plane));
        CHECK_NEAR(plane.d, -5.0, 1e-12);
        // Held now, the first does not take it back at its own size.
        both[1].area = area(1.4);
        REQUIRE(chooser.choose(both, 2, camera_at, down, plane));
        CHECK_NEAR(plane.d, -5.0, 1e-12);
    }

    // A ledge round a room just under the camera, seen edge on, is a thin line on the screen: the floor below it is
    // chosen, though each piece of the ledge is larger over its distance squared (2500 / 2500.25 against 100 / 125).
    {
        PlaneChooser chooser;
        const PlacedReflector placed[5] = {level(50.0, 9.5, 0.0, 50.0), level(-50.0, 9.5, 0.0, 50.0),
                                           level(0.0, 9.5, 50.0, 50.0), level(0.0, 9.5, -50.0, 50.0),
                                           level(5.0, 0.0, 0.0, 10.0)};
        REQUIRE(chooser.choose(placed, 5, camera_at, down, plane));
        CHECK_NEAR(plane.d, 0.0, 1e-12);
        CHECK_NEAR(plane.largest, 10.0, 0.0);
    }

    // A piece the camera is over is seen as a share of the view, its area over itself, and not as a pole.
    {
        PlaneChooser chooser;
        const PlacedReflector under = level(0.0, 0.0, 0.0, 100.0);
        REQUIRE(chooser.choose(&under, 1, camera_at, down, plane));
        CHECK_NEAR(plane.size, 1.0, 1e-12);
    }

    // A plane the camera is under is no candidate; with none, nothing is chosen.
    {
        PlaneChooser chooser;
        const PlacedReflector above = level(0.0, 20.0, 0.0, 4.0);
        CHECK(!chooser.choose(&above, 1, camera_at, down, plane));
        CHECK(!chooser.choose(nullptr, 0, camera_at, down, plane));
    }

    // A wall, not level, faces the camera whatever way its normal was turned.
    {
        PlaneChooser chooser;
        PlacedReflector wall = level(5.0, 0.0, 0.0, 4.0);
        wall.normal[0] = 1.0;
        wall.normal[1] = 0.0;
        REQUIRE(chooser.choose(&wall, 1, camera_at, down, plane));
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
        REQUIRE(chooser.choose(placed, 2, camera_at, down, plane));
        CHECK_NEAR(plane.d, 0.0, 1e-12);
        CHECK(!chooser.choose(&placed[1], 1, camera_at, down, plane));
        PlacedReflector reaching = placed[1];
        reaching.radius = 100.0;
        REQUIRE(chooser.choose(&reaching, 1, camera_at, down, plane));
        CHECK_NEAR(plane.d, 5.0, 1e-12);
    }
    {
        // Looking along -z, level: a floor behind the camera is not seen, one ahead is.
        const sl_mat44 ahead = clip_of(camera(camera_at, 0.0), perspective(1.0f, 1.0f, 0.1f, 1000.0f));
        PlaneChooser chooser;
        const PlacedReflector behind = level(0.0, 0.0, 50.0, 4.0), before = level(0.0, 0.0, -50.0, 4.0);
        CHECK(!chooser.choose(&behind, 1, camera_at, ahead, plane));
        REQUIRE(chooser.choose(&before, 1, camera_at, ahead, plane));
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
        REQUIRE(chooser.choose(&placed, 1, camera_at, ortho, plane));
        const PlacedReflector aside = level(50.0, 0.0, 5.0, 2.0);
        CHECK(!chooser.choose(&aside, 1, camera_at, ortho, plane));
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
    using sonar::render::polished_roughness;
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
    // Polished: under 0.75, where pso-rewritten stops reflecting the screen.
    CHECK(paint_roughness(polished_detail) < 0.75f);
    CHECK(paint_roughness(polished_detail + 1) >= 0.75f);
    // A polished floor's: polish, not glass, 0.3 to 0.6 over paint 0.45 to 0.75, rising up to polished_detail.
    CHECK(polished_roughness(0) == 0.3f);
    CHECK(polished_roughness(254) == 0.6f);
    CHECK_NEAR(polished_roughness(detail_unmeasured), 0.45, 1e-6);
    for (uint8_t d = 12; d < polished_detail; ++d)
        CHECK(polished_roughness(d) < polished_roughness(static_cast<uint8_t>(d + 1)));
    // Its step, the nearest of the table's polished three, which rise, all under pso-rewritten's end of a march
    // through the screen at 0.75.
    CHECK(reflect_roughness[0] == 0.0f);
    for (uint8_t s = 1; s < reflect_rough_steps; ++s)
        CHECK(reflect_roughness[s] > reflect_roughness[s - 1]);
    CHECK(reflect_roughness[reflect_rough_steps - 1] < 0.75f);
    for (uint8_t d = 0; d <= polished_detail; ++d) {
        const uint8_t s = roughness_step(d);
        REQUIRE(s >= 1);
        REQUIRE(s < reflect_rough_steps);
        for (uint8_t o = 1; o < reflect_rough_steps; ++o)
            CHECK(std::fabs(reflect_roughness[s] - polished_roughness(d)) <=
                  std::fabs(reflect_roughness[o] - polished_roughness(d)) + 1e-6f);
    }
    CHECK(roughness_step(0) == 1);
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
