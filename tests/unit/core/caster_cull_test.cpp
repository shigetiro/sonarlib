// SPDX-License-Identifier: GPL-3.0-or-later
// The shadow pass's cull of casters by cascade (render/caster_cull.hpp): a cascade's reach of a box, the boxes a
// draw's vertices stay in at any alpha of the blend between ticks, and a mesh's bounds.
#include "render/caster_cull.hpp"
#include "render/frame.hpp"
#include "render/shadows.hpp"

#include <sonar/render.h>

#include "sl_test.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>

namespace {

using namespace sonar;
using namespace sonar::render;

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

// The eye from the world of a camera at a place, turned by yaw about y and then pitched about x.
sl_mat34 camera(const double (&at)[3], double yaw, double pitch) {
    const double cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
    const double axes[3][3] = {{cy, 0.0, -sy}, {sy * sp, cp, cy * sp}, {sy * cp, -sp, cy * cp}};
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

// A box of a point and a half side around it, in the world.
CullBox cube(const double (&at)[3], double half) {
    const float lo[3] = {static_cast<float>(at[0] - half), static_cast<float>(at[1] - half),
                         static_cast<float>(at[2] - half)};
    const float hi[3] = {static_cast<float>(at[0] + half), static_cast<float>(at[1] + half),
                         static_cast<float>(at[2] + half)};
    return finish_box(local_box(lo, hi));
}

// Numbers the same each run.
struct Random {
    uint64_t state = 0x9e3779b97f4a7c15ull;
    double next() {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<double>(state >> 11) / 9007199254740992.0;
    }
    double between(double lo, double hi) { return lo + (hi - lo) * next(); }
};

void transform(const sl_mat34& w, const double (&p)[3], double (&out)[3]) {
    for (int j = 0; j < 3; ++j)
        out[j] = w.m[j][0] * p[0] + w.m[j][1] * p[1] + w.m[j][2] * p[2] + w.m[j][3];
}

bool holds(const CullBox& box, const double (&p)[3]) {
    return box.bounded && p[0] >= box.lo[0] && p[0] <= box.hi[0] && p[1] >= box.lo[1] && p[1] <= box.hi[1] &&
           p[2] >= box.lo[2] && p[2] <= box.hi[2];
}

// Whether each corner of a local box, and its middle, lies in `box` by each transform `at` gives from alpha 0 to 1.
template <class At>
bool sweeps_into(const CullBox& box, const float (&lo)[3], const float (&hi)[3], At at) {
    for (int step = 0; step <= 128; ++step) {
        const sl_mat34 w = at(static_cast<float>(step) / 128.0f);
        for (int corner = 0; corner < 9; ++corner) {
            double p[3], q[3];
            for (int k = 0; k < 3; ++k)
                p[k] = corner == 8 ? 0.5 * (double{lo[k]} + hi[k]) : (corner >> k & 1) ? hi[k] : lo[k];
            transform(w, p, q);
            if (!holds(box, q))
                return false;
        }
    }
    return true;
}

Trs make_trs(float tx, float ty, float tz, float ax, float ay, float az, float angle, float sx, float sy, float sz) {
    Trs t;
    t.translation = Vec3(tx, ty, tz);
    t.rotation = Quat::from_axis_angle(Vec3(ax, ay, az), angle);
    t.scale = Vec3(sx, sy, sz);
    return t;
}

sl_mat34 product(const sl_mat34& a, const sl_mat34& b) {
    sl_mat34 out{};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c) {
            double s = c == 3 ? a.m[r][3] : 0.0;
            for (int k = 0; k < 3; ++k)
                s += double{a.m[r][k]} * b.m[k][c];
            out.m[r][c] = static_cast<float>(s);
        }
    return out;
}

// A box's size, the largest of its sides.
double size_of(const CullBox& box) {
    return std::fmax(std::fmax(box.hi[0] - box.lo[0], box.hi[1] - box.lo[1]), box.hi[2] - box.lo[2]);
}

} // namespace

TEST_CASE("a caster is drawn into a cascade only where its shadow can reach the cascade's map") {
    const sl_mat44 p = perspective(0.9f, 16.0f / 9.0f, 1.0f, 1600.0f);
    const double toward[3] = {0.0, std::sqrt(0.5), std::sqrt(0.5)}; // 45 degrees up, toward +z
    const double at[3] = {120.25, 30.0, -340.5};
    const sl_mat34 view = camera(at, 0.4, -0.3);
    const Mat44 clip = Mat44(p) * Mat34(view);
    for (bool clamp : {true, false}) {
        CascadeFit fit;
        REQUIRE(fit_cascades(view, p, toward, 3, 2048, clamp, 0.0, fit));
        for (uint32_t c = 0; c < fit.count; ++c) {
            const Cascade& cascade = fit.cascades[c];
            float matrix[4][4];
            REQUIRE(caster_matrix(cascade, clip, matrix));
            CascadeCull cull;
            REQUIRE(cascade_cull(clip, matrix, clamp, 2048, cull));
            // The world's point at a place in the map's clip, from its rows (w is 1).
            double rows[4][4] = {}, world[4][4];
            for (int r = 0; r < 3; ++r)
                for (int k = 0; k < 4; ++k)
                    rows[r][k] = cascade.clip[r][k];
            rows[3][3] = 1.0;
            REQUIRE(invert4(rows, world));
            const auto point = [&](double x, double y, double z, double (&out)[3]) {
                for (int k = 0; k < 3; ++k)
                    out[k] = world[k][0] * x + world[k][1] * y + world[k][2] * z + world[k][3];
            };
            const auto depth = [&](const double (&q)[3]) {
                return cascade.clip[2][0] * q[0] + cascade.clip[2][1] * q[1] + cascade.clip[2][2] * q[2] +
                       cascade.clip[2][3];
            };
            // A box's half side of a tenth of a texel, in the world; a texel in the map's clip.
            const double half = 0.1 * cascade.texel, texel = 2.0 / 2048.0;
            double q[3];

            // In the map; and a box around all of it.
            point(0.2, -0.3, 0.5, q);
            CHECK(cascade_reaches(cull, cube(q, half)));
            CHECK(cascade_reaches(cull, cube(q, 3.0 * cascade.half)));
            // Beyond each of its sides, and beyond its far depth, away from the light: drawn nowhere in it.
            const double beyond[][3] = {{1.5, 0.0, 0.5},  {-1.5, 0.0, 0.5}, {0.0, 1.5, 0.5},
                                        {0.0, -1.5, 0.5}, {0.3, 0.2, 1.5},  {1.5, 1.5, -0.5}};
            for (const auto& b : beyond) {
                point(b[0], b[1], b[2], q);
                CHECK(!cascade_reaches(cull, cube(q, half)));
            }
            // A caster far toward the light, beside the cascade's sphere, whose shadow falls into its square: with
            // depth clamping, drawn at the near depth; without, drawn while the depth's reach toward the light holds
            // it, and clipped beyond.
            for (const double up : {0.5, 3.0, 20.0}) {
                point(0.2, -0.3, 0.5, q);
                for (int k = 0; k < 3; ++k)
                    q[k] += toward[k] * up * cascade.radius;
                double off[3];
                for (int k = 0; k < 3; ++k)
                    off[k] = q[k] - cascade.sphere[k];
                if (up >= 3.0)
                    CHECK(std::sqrt(off[0] * off[0] + off[1] * off[1] + off[2] * off[2]) > 2.0 * cascade.radius);
                const double z = depth(q);
                CHECK_EQ(cascade_reaches(cull, cube(q, half)), clamp || z >= 0.0);
            }
            // At the map's side: a point half a texel beyond it is drawn into its edge's texels' reach, and one
            // beyond that by its margin is not. The margin, for the GPU's rounding, stays below a twentieth of the
            // side.
            point(1.0 + 0.5 * texel, 0.0, 0.5, q);
            CHECK(cascade_reaches(cull, cube(q, 0.0)));
            const CullBox there = cube(q, 0.0);
            const double margin = cull.scale[0] * there.g + cull.fixed[0];
            CHECK(margin < 0.1);
            point(1.0 + margin + 4.0 * texel, 0.0, 0.5, q);
            CHECK(!cascade_reaches(cull, cube(q, 0.0)));
            point(0.0, -1.0 - margin - 4.0 * texel, 0.5, q);
            CHECK(!cascade_reaches(cull, cube(q, 0.0)));
            // A box without bounds is drawn everywhere.
            CHECK(cascade_reaches(cull, CullBox{}));
        }
    }
    // Without clamping, before the near plane clips; with it, it draws.
    CascadeFit fit;
    REQUIRE(fit_cascades(view, p, toward, 2, 1024, false, 0.0, fit));
    float matrix[4][4];
    REQUIRE(caster_matrix(fit.cascades[0], clip, matrix));
    CascadeCull clipped, clamped;
    REQUIRE(cascade_cull(clip, matrix, false, 1024, clipped));
    REQUIRE(cascade_cull(clip, matrix, true, 1024, clamped));
    const Cascade& near = fit.cascades[0];
    double q[3];
    for (int k = 0; k < 3; ++k)
        q[k] = near.sphere[k] + toward[k] * 50.0 * near.radius + 1600.0 * toward[k];
    CHECK(!cascade_reaches(clipped, cube(q, 0.1 * near.texel)));
    CHECK(cascade_reaches(clamped, cube(q, 0.1 * near.texel)));
    // A matrix that is not finite, or no side, makes no cull.
    float bad[4][4];
    std::memcpy(bad, matrix, sizeof bad);
    bad[1][2] = std::nanf("");
    CHECK(!cascade_cull(clip, bad, true, 1024, clipped));
    CHECK(!cascade_cull(clip, matrix, true, 0, clipped));
}

TEST_CASE("a draw's box holds its vertices at any alpha of the blend between ticks") {
    Random random;
    const float lo[3] = {-1.5f, -0.25f, -3.0f}, hi[3] = {2.0f, 4.5f, 0.75f};
    const SweepBox local = local_box(lo, hi);
    REQUIRE(!local.empty);
    // Placed by a matrix: exactly where its corners go, within the rounding's share.
    for (int n = 0; n < 50; ++n) {
        sl_mat34 w{};
        for (auto& row : w.m)
            for (float& v : row)
                v = static_cast<float>(random.between(-40.0, 40.0));
        const CullBox box = finish_box(place_box(w, local));
        CHECK(sweeps_into(box, lo, hi, [&](float) { return w; }));
        // Tight: each side within the rounding's share of its farthest corner.
        double most[3] = {-1e30, -1e30, -1e30}, least[3] = {1e30, 1e30, 1e30};
        for (int corner = 0; corner < 8; ++corner) {
            double c[3], q[3];
            for (int k = 0; k < 3; ++k)
                c[k] = (corner >> k & 1) ? hi[k] : lo[k];
            transform(w, c, q);
            for (int k = 0; k < 3; ++k) {
                most[k] = std::fmax(most[k], q[k]);
                least[k] = std::fmin(least[k], q[k]);
            }
        }
        for (int k = 0; k < 3; ++k)
            CHECK(box.hi[k] - most[k] < 1e-4 * box.g && least[k] - box.lo[k] < 1e-4 * box.g);
    }
    // Turned: translation and scale lerped and rotation slerped, at any alpha, by turns from none to a half and more,
    // mirrored and scaled to nothing.
    const Trs pairs[][2] = {
        {make_trs(1, 2, 3, 0, 1, 0, 0.0f, 1, 1, 1), make_trs(1, 2, 3, 0, 1, 0, 0.0f, 1, 1, 1)},
        {make_trs(1, 2, 3, 0, 1, 0, 0.1f, 1, 1, 1), make_trs(4, -2, 3, 0, 1, 0, 0.4f, 2, 1, 1)},
        {make_trs(-10, 5, 30, 1, 1, 0, 0.0f, 1, 1, 1), make_trs(12, 5, 30, 1, 1, 0, 2.6f, 1, 1, 1)},
        {make_trs(0, 0, 0, 0, 0, 1, -1.0f, 3, 3, 3), make_trs(5, 0, 0, 1, 0, 0, 3.1f, 0.5f, 2, 1)},
        {make_trs(0, 1, 0, 0, 1, 1, 1.0f, -1, 1, 1), make_trs(0, 1, 2, 0, 1, 1, 2.0f, -1, 1, 1)},
        {make_trs(0, 1, 0, 0, 1, 0, 1.0f, 0, 0, 0), make_trs(0, 1, 2, 0, 1, 0, 2.0f, 1, 1, 1)},
        {make_trs(200, 1, -70, 0.3f, 1, 0.2f, 3.0f, 1, 1, 1), make_trs(201, 1, -70, -0.2f, 1, 0.5f, -3.0f, 1, 1, 1)},
    };
    for (const auto& pair : pairs) {
        const CullBox box = finish_box(turn_box(pair[0], pair[1], local));
        CHECK(sweeps_into(box, lo, hi, [&](float t) { return static_cast<sl_mat34>(blend_trs(pair[0], pair[1], t)); }));
        // Not much larger than the box of what it sweeps: a still one is placed.
        if (&pair == &pairs[0]) {
            const CullBox still = finish_box(place_box(compose(pair[0]), local));
            CHECK(size_of(box) < size_of(still) * 1.001 + 1e-3);
        }
    }
    for (int n = 0; n < 40; ++n) {
        const auto any = [&] {
            return make_trs(static_cast<float>(random.between(-50, 50)), static_cast<float>(random.between(-50, 50)),
                            static_cast<float>(random.between(-50, 50)), static_cast<float>(random.between(-1, 1)),
                            static_cast<float>(random.between(-1, 1)), static_cast<float>(random.between(-1, 1)),
                            static_cast<float>(random.between(-3.2, 3.2)), static_cast<float>(random.between(-3, 3)),
                            static_cast<float>(random.between(0.1, 3)), static_cast<float>(random.between(0.1, 3)));
        };
        const Trs a = any(), c = any();
        const CullBox box = finish_box(turn_box(a, c, local));
        CHECK(sweeps_into(box, lo, hi, [&](float t) { return static_cast<sl_mat34>(blend_trs(a, c, t)); }));
    }

    // A pair's transforms as the GPU's blend shows them (pack_inputs): 0 turned; 1 element by element from its
    // previous moved by a wrapped scroll; 2 a root, and 3 its joint blended by its local transform under it; 4 held
    // at its current pose; 5 a restarted motion in parts; 6 new, at its own.
    constexpr uint32_t count = 7;
    sl_frame previous, current;
    previous.serial = 41;
    current.serial = 42;
    previous.xform_count = current.xform_count = count;
    REQUIRE(previous.xforms.resize(count) && current.xforms.resize(count));
    REQUIRE(previous.trs.resize(count) && current.trs.resize(count));
    REQUIRE(previous.local.resize(count) && current.local.resize(count));
    const Trs a0 = make_trs(3, 0, 1, 0, 1, 0, 0.3f, 1, 1, 1), c0 = make_trs(5, 1, 1, 0, 1, 0, 2.9f, 1.5f, 1, 1);
    const Trs root_a = make_trs(100, 0, 0, 0, 0, 1, 0.2f, 1, 1, 1),
              root_c = make_trs(103, 2, 0, 1, 0, 1, 1.2f, 1, 1, 1);
    const Trs local_a = make_trs(0, 4, 0, 1, 0, 0, -0.5f, 1, 1, 1), local_c = make_trs(0, 4, 1, 1, 0, 0, 1.5f, 1, 1, 1);
    const Trs held = make_trs(-20, 0, 0, 0, 1, 0, 1.0f, 1, 1, 1), was = make_trs(-25, 3, 0, 0, 1, 0, 2.0f, 1, 1, 1);
    const Trs start = make_trs(-40, 0, 0, 0, 1, 0, 0.0f, 1, 1, 1), end = make_trs(-38, 0, 0, 0, 1, 0, 0.5f, 1, 1, 1);
    Restart restart{};
    restart.s1 = 0.3f;
    restart.s2 = 0.6f;
    restart.x1 = make_trs(-30, 0, 0, 0, 1, 0, 3.0f, 1, 1, 1);
    restart.x2 = make_trs(-45, 0, 0, 0, 1, 0, -0.2f, 1, 1, 1);
    const Trs before[count] = {a0, {}, root_a, {}, was, start, {}};
    const Trs after[count] = {c0, {}, root_c, {}, held, end, make_trs(9, 9, 9, 0, 1, 0, 0.7f, 1, 1, 1)};
    for (uint32_t i = 0; i < count; ++i) {
        previous.trs[i] = before[i];
        current.trs[i] = after[i];
        previous.xforms[i] = {compose(before[i]), i + 1, 0, 0};
        current.xforms[i] = {compose(after[i]), i + 1, 0, 0};
    }
    sl_mat34 lerp_a{}, lerp_c{};
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 4; ++k) {
            lerp_a.m[r][k] = static_cast<float>(random.between(-2, 2));
            lerp_c.m[r][k] = static_cast<float>(random.between(-2, 2));
        }
    previous.xforms[1] = {lerp_a, 2, SL_XFORM_LERP, 0};
    current.xforms[1] = {lerp_c, 2, SL_XFORM_LERP, 0};
    previous.local[3] = local_a;
    current.local[3] = local_c;
    previous.xforms[3] = {product(compose(root_a), compose(local_a)), 4, 0, 3};
    current.xforms[3] = {product(compose(root_c), compose(local_c)), 4, 0, 3};
    const uint32_t match[count] = {0, 1, 2, 3, 4, 5, UINT32_MAX};
    const uint8_t relative[count] = {0, 0, 0, 1, 0, 0, 0};
    const uint8_t hold[count] = {0, 0, 0, 0, 1, 2, 0};
    Restart restarts[count] = {};
    restarts[5] = restart;
    const uint32_t restart_list[1] = {5};
    const WrapShift shift{1, 1.0f, -2.0f};
    Pairing pairing;
    pairing.match = match;
    pairing.relative = relative;
    pairing.hold = hold;
    pairing.restarts = restarts;
    pairing.restart_list = restart_list;
    pairing.restart_count = 1;
    pairing.shifts = &shift;
    pairing.shift_count = 1;
    Sweeper sweeper;
    REQUIRE(sweeper.take(current, &previous, pairing));
    CHECK(sweeper.holds(42, 41));
    CHECK(!sweeper.holds(42, 40));
    const auto swept = [&](uint32_t i) {
        SweepBox out;
        return sweeper.sweep(i, local, out) ? finish_box(out) : CullBox{};
    };
    CHECK(sweeps_into(swept(0), lo, hi, [&](float t) { return static_cast<sl_mat34>(blend_trs(a0, c0, t)); }));
    sl_mat34 shifted = lerp_a;
    shifted.m[0][3] += shift.s;
    shifted.m[1][3] += shift.t;
    CHECK(sweeps_into(swept(1), lo, hi, [&](float t) { return lerp_elements(shifted, lerp_c, t); }));
    CHECK(sweeps_into(swept(3), lo, hi,
                      [&](float t) { return product(blend_trs(root_a, root_c, t), blend_trs(local_a, local_c, t)); }));
    CHECK(sweeps_into(swept(4), lo, hi, [&](float) { return static_cast<sl_mat34>(compose(held)); }));
    CHECK(sweeps_into(swept(5), lo, hi,
                      [&](float t) { return static_cast<sl_mat34>(blend_restart(restart, start, end, t)); }));
    CHECK(sweeps_into(swept(6), lo, hi, [&](float) { return current.xforms[6].world; }));
    // Out of the pair, or an empty box: none.
    SweepBox out;
    CHECK(!sweeper.sweep(count, local, out));
    CHECK(!sweeper.sweep(0, SweepBox{}, out));
    sweeper.clear();
    CHECK(!sweeper.holds(42, 41));
    CHECK(!sweeper.sweep(0, local, out));
}

TEST_CASE("a weighted sum's box") {
    Random random;
    const float lo[3] = {-2.0f, 1.0f, -0.5f}, hi[3] = {3.0f, 6.0f, 0.5f};
    const SweepBox box = local_box(lo, hi);
    // Weights summing to 0.9 to 1.1, some negative, their magnitudes to at most 1.6, four at most.
    const CullBox weighed = finish_box(weigh_box(box, 0.9, 1.1, 1.6, 4));
    REQUIRE(weighed.bounded);
    int tried = 0;
    while (tried < 2000) {
        double w[4], sum = 0.0, magnitude = 0.0;
        for (double& v : w) {
            v = random.between(-0.3, 0.8);
            sum += v;
            magnitude += std::fabs(v);
        }
        if (sum < 0.9 || sum > 1.1 || magnitude > 1.6)
            continue;
        ++tried;
        double q[3] = {};
        for (const double v : w)
            for (int k = 0; k < 3; ++k)
                q[k] += v * (random.next() < 0.5 ? lo[k] : hi[k]);
        CHECK(holds(weighed, q));
    }
    // Weights that sum to 1 and are not negative: the box itself, give or take the rounding's share.
    const CullBox convex = finish_box(weigh_box(box, 1.0, 1.0, 1.0, 4));
    for (int k = 0; k < 3; ++k) {
        CHECK(convex.lo[k] <= lo[k] && convex.lo[k] > lo[k] - 1e-4);
        CHECK(convex.hi[k] >= hi[k] && convex.hi[k] < hi[k] + 1e-4);
    }
    CHECK(weigh_box(SweepBox{}, 1.0, 1.0, 1.0, 1).empty);
    // An empty box, or one that is not finite, is not bounded.
    CHECK(!finish_box(SweepBox{}).bounded);
    SweepBox huge = box;
    huge.hi[0] = 1e300;
    CHECK(!finish_box(huge).bounded);
}

TEST_CASE("a mesh's bounds for the cull") {
    struct Vertex {
        float position[3];
        uint8_t joints[4];
        float weights[4];
    };
    const Vertex vertices[4] = {
        {{1.0f, 2.0f, 3.0f}, {0, 1, 0, 0}, {1.0f, 0.0f, 0.0f, 0.0f}},
        {{-1.0f, 0.5f, 0.0f}, {1, 2, 9, 0}, {0.5f, 0.5f, 0.0f, 0.0f}},
        {{4.0f, -2.0f, 1.0f}, {2, 0, 0, 0}, {1.25f, -0.25f, 0.0f, 0.0f}},
        {{0.0f, 0.0f, -6.0f}, {0, 0, 0, 0}, {1.0f, 0.0f, 0.0f, 0.0f}},
    };
    Mesh mesh;
    mesh.vertex_count = 4;
    mesh.vertex_stride = sizeof(Vertex);
    mesh.attribute_count = 1;
    mesh.attributes[0] = {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0};
    // Rigid: its positions' box.
    MeshBounds bounds;
    REQUIRE(mesh_bounds(mesh, vertices, nullptr, nullptr, bounds));
    CHECK(bounds.boxed);
    CHECK(bounds.joints.empty());
    CHECK(!bounds.weighed);
    CHECK_EQ(bounds.lo[0], -1.0f);
    CHECK_EQ(bounds.hi[0], 4.0f);
    CHECK_EQ(bounds.lo[1], -2.0f);
    CHECK_EQ(bounds.hi[1], 2.0f);
    CHECK_EQ(bounds.lo[2], -6.0f);
    CHECK_EQ(bounds.hi[2], 3.0f);
    // No data, or a morph target without deltas: none.
    CHECK(!mesh_bounds(mesh, nullptr, nullptr, nullptr, bounds));
    CHECK(!bounds.boxed);
    mesh.morph_target_count = 1;
    CHECK(!mesh_bounds(mesh, vertices, nullptr, nullptr, bounds));
    const float morph_deltas[4 * 3] = {
        0.5f, -0.25f, 1.0f, -1.0f, 0.75f, 0.0f, 0.0f, 0.0f, -0.5f, 0.25f, -0.5f, 0.25f,
    };
    REQUIRE(mesh_bounds(mesh, vertices, nullptr, nullptr, bounds, morph_deltas));
    REQUIRE_EQ(bounds.morph_deltas.size(), size_t{6});
    CHECK_EQ(bounds.morph_deltas[0], -1.0f);
    CHECK_EQ(bounds.morph_deltas[1], -0.5f);
    CHECK_EQ(bounds.morph_deltas[2], -0.5f);
    CHECK_EQ(bounds.morph_deltas[3], 0.5f);
    CHECK_EQ(bounds.morph_deltas[4], 0.75f);
    CHECK_EQ(bounds.morph_deltas[5], 1.0f);
    float bad_morph[4 * 3] = {};
    bad_morph[5] = std::nanf("");
    CHECK(!mesh_bounds(mesh, vertices, nullptr, nullptr, bounds, bad_morph));
    mesh.morph_target_count = 0;

    // A joint a vertex: each joint's box of its vertices.
    mesh.attribute_count = 2;
    mesh.attributes[1] = {SL_VERTEX_JOINTS, SL_VERTEX_UINT8X4, offsetof(Vertex, joints)};
    REQUIRE(mesh_bounds(mesh, vertices, nullptr, nullptr, bounds));
    REQUIRE_EQ(bounds.joints.size(), size_t{3 * 6});
    CHECK(!bounds.weighed);
    const float* j0 = bounds.joints.data();
    CHECK(j0[0] == 0.0f && j0[3] == 1.0f && j0[2] == -6.0f && j0[5] == 3.0f); // vertices 0 and 3
    const float* j1 = j0 + 6;
    CHECK(j1[0] == -1.0f && j1[3] == -1.0f); // vertex 1
    const float* j2 = j0 + 12;
    CHECK(j2[0] == 4.0f && j2[3] == 4.0f); // vertex 2

    // Weighted: each joint of nonzero weight, and the sums.
    mesh.attribute_count = 3;
    mesh.attributes[2] = {SL_VERTEX_WEIGHTS, SL_VERTEX_FLOAT4, offsetof(Vertex, weights)};
    REQUIRE(mesh_bounds(mesh, vertices, nullptr, nullptr, bounds));
    REQUIRE_EQ(bounds.joints.size(), size_t{3 * 6}); // joint 9's weight is 0
    CHECK(bounds.weighed);
    CHECK_EQ(bounds.sum_lo, 1.0f);
    CHECK_EQ(bounds.sum_hi, 1.0f);
    CHECK_EQ(bounds.sum_abs, 1.5f);
    CHECK_EQ(bounds.most_terms, 2u);
    j0 = bounds.joints.data();
    CHECK(j0[0] == 0.0f && j0[3] == 4.0f); // vertices 0, 2 and 3
    j1 = j0 + 6;
    CHECK(j1[0] == -1.0f && j1[3] == -1.0f);
    j2 = j0 + 12;
    CHECK(j2[0] == -1.0f && j2[3] == 4.0f); // vertices 1 and 2

    // Terms: each term's joint's box of its positions of nonzero weight.
    Mesh termed;
    termed.vertex_count = 2;
    termed.terms = true;
    termed.term_count = 3;
    const uint32_t starts[3] = {0, 1, 3};
    const sl_mesh_term terms[3] = {
        {4, 1.0f, {1.0f, 1.0f, 1.0f}, {0.0f, 1.0f, 0.0f}},
        {4, 0.75f, {-2.0f, 0.0f, 5.0f}, {0.0f, 1.0f, 0.0f}},
        {1, 0.25f, {7.0f, 7.0f, 7.0f}, {0.0f, 1.0f, 0.0f}},
    };
    REQUIRE(mesh_bounds(termed, nullptr, starts, terms, bounds));
    REQUIRE_EQ(bounds.joints.size(), size_t{5 * 6});
    CHECK(bounds.weighed);
    CHECK(bounds.joints[0] > bounds.joints[3]); // joint 0 takes none
    CHECK(bounds.joints[6] == 7.0f && bounds.joints[9] == 7.0f);
    CHECK(bounds.joints[24] == -2.0f && bounds.joints[27] == 1.0f && bounds.joints[29] == 5.0f);
    CHECK_EQ(bounds.most_terms, 2u);
    // A weight that is not finite: none.
    sl_mesh_term bad[3];
    std::memcpy(bad, terms, sizeof bad);
    bad[1].weight = std::nanf("");
    CHECK(!mesh_bounds(termed, nullptr, starts, bad, bounds));
}
