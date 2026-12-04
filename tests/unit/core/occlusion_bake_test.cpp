// SPDX-License-Identifier: GPL-3.0-or-later
// The still world's ambient occlusion baked on the CPU (render/occlusion_bake.hpp): the scene's rays against every
// triangle tried in turn, and the openness a bake gives ground in the open, by a wall and under a lid, by the sides it
// samples, the same at each bake.
#include "render/occlusion_bake.hpp"

#include "sl_test.hpp"

#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <vector>

namespace {

using sonar::render::bake_occlusion;
using sonar::render::CutoutRecord;
using sonar::render::occlusion_back;
using sonar::render::occlusion_both;
using sonar::render::occlusion_front;
using sonar::render::occlusion_uncut;
using sonar::render::OcclusionBake;
using sonar::render::OcclusionCutouts;
using sonar::render::OcclusionScene;
using sonar::render::OcclusionStats;

// A meter's settings: pre:burst's (1.5 m, 16 rays, 0.75 m apart, 32 a triangle, 2.5 cm off).
OcclusionBake meter_bake() {
    OcclusionBake how;
    how.radius = 1.5f;
    how.rays = 16;
    how.spacing = 0.75f;
    how.most_points = 32;
    how.lift = 0.025f;
    return how;
}

// Vertices and triangles, which give the scene's nine floats a triangle.
struct Mesh {
    std::vector<float> positions;
    std::vector<uint32_t> triangles;

    uint32_t vertex(float x, float y, float z) {
        positions.insert(positions.end(), {x, y, z});
        return static_cast<uint32_t>(positions.size() / 3 - 1);
    }
    // A quad of its corners counter-clockwise from the side it faces.
    void quad(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { triangles.insert(triangles.end(), {a, b, c, a, c, d}); }
    uint32_t vertex_count() const { return static_cast<uint32_t>(positions.size() / 3); }
    uint32_t triangle_count() const { return static_cast<uint32_t>(triangles.size() / 3); }
    std::vector<float> soup() const {
        std::vector<float> out;
        for (const uint32_t i : triangles)
            out.insert(out.end(), positions.begin() + i * 3, positions.begin() + i * 3 + 3);
        return out;
    }
};

// The ground at z = 0 from x0 to x1 by steps of 1 along x, from y = -5 to 5, facing up; the vertex at x0 + i, y = 0
// is ground[i].
std::vector<uint32_t> add_ground(Mesh& m, int x0, int x1) {
    std::vector<uint32_t> middle;
    uint32_t last[3] = {};
    for (int x = x0; x <= x1; ++x) {
        const float fx = static_cast<float>(x);
        const uint32_t now[3] = {m.vertex(fx, -5.0f, 0.0f), m.vertex(fx, 0.0f, 0.0f), m.vertex(fx, 5.0f, 0.0f)};
        if (x > x0) {
            m.quad(last[0], now[0], now[1], last[1]);
            m.quad(last[1], now[1], now[2], last[2]);
        }
        std::memcpy(last, now, sizeof last);
        middle.push_back(now[1]);
    }
    return middle;
}

std::vector<float> bake(const Mesh& receivers, const Mesh& world, const std::vector<uint8_t>* sides = nullptr,
                        OcclusionStats* stats = nullptr) {
    OcclusionScene scene;
    const std::vector<float> soup = world.soup();
    REQUIRE(scene.build(soup.data(), world.triangle_count()));
    std::vector<float> out(receivers.vertex_count(), -1.0f);
    REQUIRE(bake_occlusion(scene, receivers.positions.data(), receivers.vertex_count(), receivers.triangles.data(),
                           sides ? sides->data() : nullptr, receivers.triangle_count(), meter_bake(), out.data(),
                           stats));
    return out;
}

// The nearest hit of the ray from o along d before tmax, every triangle tried.
float brute_nearest(const std::vector<float>& soup, const float (&o)[3], const float (&d)[3], float tmax) {
    for (size_t t = 0; t + 9 <= soup.size(); t += 9) {
        const float* v = soup.data() + t;
        const double e1[3] = {v[3] - v[0], v[4] - v[1], v[5] - v[2]}, e2[3] = {v[6] - v[0], v[7] - v[1], v[8] - v[2]};
        const double p[3] = {d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0]};
        const double det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
        if (std::fabs(det) < 1e-12)
            continue;
        const double s[3] = {o[0] - v[0], o[1] - v[1], o[2] - v[2]};
        const double u = (s[0] * p[0] + s[1] * p[1] + s[2] * p[2]) / det;
        const double q[3] = {s[1] * e1[2] - s[2] * e1[1], s[2] * e1[0] - s[0] * e1[2], s[0] * e1[1] - s[1] * e1[0]};
        const double w = (d[0] * q[0] + d[1] * q[1] + d[2] * q[2]) / det;
        const double hit = (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]) / det;
        if (u >= 0.0 && w >= 0.0 && u + w <= 1.0 && hit > 0.0 && hit < tmax)
            tmax = static_cast<float>(hit);
    }
    return tmax;
}

} // namespace

TEST_CASE("an occlusion scene's rays") {
    // No triangles: nothing is hit.
    OcclusionScene empty;
    REQUIRE(empty.build(nullptr, 0));
    CHECK_EQ(empty.triangle_count(), 0u);
    CHECK_EQ(empty.nearest({0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, -1.0f}, 7.0f), 7.0f);

    // One triangle in the plane z = 0, hit from either side, not past tmax and not behind the ray.
    const float one[9] = {0.0f, 0.0f, 0.0f, 10.0f, 0.0f, 0.0f, 0.0f, 10.0f, 0.0f};
    OcclusionScene scene;
    REQUIRE(scene.build(one, 1));
    CHECK_EQ(scene.triangle_count(), 1u);
    CHECK_NEAR(scene.nearest({1.0f, 1.0f, 5.0f}, {0.0f, 0.0f, -1.0f}, 100.0f), 5.0f, 1e-5f);
    CHECK_NEAR(scene.nearest({1.0f, 1.0f, -2.0f}, {0.0f, 0.0f, 1.0f}, 100.0f), 2.0f, 1e-5f);
    CHECK_EQ(scene.nearest({1.0f, 1.0f, 5.0f}, {0.0f, 0.0f, -1.0f}, 4.0f), 4.0f);
    CHECK_EQ(scene.nearest({1.0f, 1.0f, 5.0f}, {0.0f, 0.0f, 1.0f}, 100.0f), 100.0f);
    CHECK_EQ(scene.nearest({9.0f, 9.0f, 5.0f}, {0.0f, 0.0f, -1.0f}, 100.0f), 100.0f);

    // A city of boxes on the ground, past a leaf's triangles many times over: every ray finds the hit that trying
    // every triangle finds.
    Mesh city;
    add_ground(city, -20, 20);
    for (int bx = -4; bx < 4; ++bx)
        for (int by = -1; by < 1; ++by) {
            const float x = static_cast<float>(bx) * 4.0f + 0.5f, y = static_cast<float>(by) * 4.0f + 0.5f;
            const float h = 1.0f + static_cast<float>((bx * 7 + by * 3) & 3);
            const uint32_t b[4] = {city.vertex(x, y, 0.0f), city.vertex(x + 2, y, 0.0f),
                                   city.vertex(x + 2, y + 2, 0.0f), city.vertex(x, y + 2, 0.0f)};
            const uint32_t t[4] = {city.vertex(x, y, h), city.vertex(x + 2, y, h), city.vertex(x + 2, y + 2, h),
                                   city.vertex(x, y + 2, h)};
            city.quad(t[0], t[1], t[2], t[3]);
            for (int k = 0; k < 4; ++k)
                city.quad(b[k], b[(k + 1) & 3], t[(k + 1) & 3], t[k]);
        }
    const std::vector<float> soup = city.soup();
    OcclusionScene built;
    REQUIRE(built.build(soup.data(), city.triangle_count()));
    CHECK_EQ(built.triangle_count(), city.triangle_count());
    uint32_t state = 12345, hits = 0;
    const auto next = [&state] {
        state = state * 1664525u + 1013904223u;
        return static_cast<float>(state >> 8) / 16777216.0f;
    };
    for (int i = 0; i < 2000; ++i) {
        const float o[3] = {next() * 40.0f - 20.0f, next() * 12.0f - 6.0f, next() * 6.0f + 0.01f};
        float d[3] = {next() * 2.0f - 1.0f, next() * 2.0f - 1.0f, next() * 2.0f - 1.0f};
        const float length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (length < 0.1f)
            continue;
        for (float& c : d)
            c /= length;
        const float want = brute_nearest(soup, o, d, 8.0f);
        const float got = built.nearest(o, d, 8.0f);
        CHECK_NEAR(got, want, 1e-3f);
        if (want < 8.0f)
            ++hits;
    }
    CHECK(hits > 500u);
}

TEST_CASE("a bake of ground in the open and by a wall") {
    // Ground alone is open everywhere.
    Mesh open;
    add_ground(open, 0, 6);
    for (const float v : bake(open, open))
        CHECK_EQ(v, 1.0f);

    // A wall at x = 0 facing the ground: the vertices at its foot darken, less the farther, none past the reach.
    Mesh ground;
    const std::vector<uint32_t> middle = add_ground(ground, 0, 6);
    Mesh world = ground;
    const uint32_t w[4] = {world.vertex(0.0f, -5.0f, 0.0f), world.vertex(0.0f, 5.0f, 0.0f),
                           world.vertex(0.0f, 5.0f, 5.0f), world.vertex(0.0f, -5.0f, 5.0f)};
    world.quad(w[0], w[1], w[2], w[3]);
    const std::vector<float> by_wall = bake(ground, world);
    const float at[4] = {by_wall[middle[0]], by_wall[middle[1]], by_wall[middle[2]], by_wall[middle[3]]};
    CHECK(at[0] < at[1]);
    CHECK(at[1] < at[2]);
    CHECK(at[2] <= at[3]);
    CHECK_EQ(at[3], 1.0f);
    CHECK_EQ(by_wall[middle[6]], 1.0f);
    CHECK(at[0] > 0.3f); // half the sky stays open at a wall's foot
    CHECK(at[0] < 0.95f);
    for (const float v : by_wall) {
        CHECK(v >= 0.0f);
        CHECK(v <= 1.0f);
    }

    // The same triangles give the same values, bake after bake, and every point casts its rays.
    OcclusionStats stats;
    const std::vector<float> again = bake(ground, world, nullptr, &stats);
    CHECK(std::memcmp(again.data(), by_wall.data(), by_wall.size() * sizeof(float)) == 0);
    CHECK(stats.points > 0u);
    CHECK_EQ(stats.rays, stats.points * meter_bake().rays);
    CHECK_NEAR(stats.area, 60.0, 1e-3);
    CHECK(stats.occluded_area > 0.0);
    CHECK(stats.occluded_area < stats.area);
}

TEST_CASE("a bake's sides") {
    // Ground facing up under a lid half a meter above it: dark from above, open from below, and a triangle of both
    // sides takes the side less occluded.
    Mesh ground;
    add_ground(ground, -10, 10);
    Mesh world = ground;
    const uint32_t l[4] = {world.vertex(-20.0f, -20.0f, 0.5f), world.vertex(-20.0f, 20.0f, 0.5f),
                           world.vertex(20.0f, 20.0f, 0.5f), world.vertex(20.0f, -20.0f, 0.5f)};
    world.quad(l[0], l[1], l[2], l[3]);
    const auto with_sides = [&](uint8_t side) {
        const std::vector<uint8_t> sides(ground.triangle_count(), side);
        return bake(ground, world, &sides);
    };
    const std::vector<float> front = with_sides(occlusion_front), back = with_sides(occlusion_back),
                             both = with_sides(occlusion_both), unsaid = bake(ground, world);
    for (size_t v = 0; v < front.size(); ++v) {
        CHECK(front[v] < 0.75f);
        CHECK(front[v] > 0.2f);
        CHECK_EQ(back[v], 1.0f);
        CHECK_EQ(both[v], 1.0f);
        CHECK_EQ(unsaid[v], front[v]); // no sides: the front's
    }

    // A vertex of no triangle, and one only of a triangle with no area or an index past the vertices, is open.
    Mesh odd;
    const uint32_t a = odd.vertex(0.0f, 0.0f, 0.0f), b = odd.vertex(1.0f, 0.0f, 0.0f);
    const uint32_t c = odd.vertex(2.0f, 0.0f, 0.0f);
    odd.vertex(0.0f, 1.0f, 0.0f);
    odd.triangles = {a, b, c, a, b, 99};
    for (const float v : bake(odd, world))
        CHECK_EQ(v, 1.0f);
}

TEST_CASE("a cut-out stops the bake's rays where its alpha passes") {
    // A fence at x = 0 by the ground, of the wall's quad, its texture a 4 by 4 checkerboard of alpha 255 and 0 that
    // repeats each meter (s along y, t along z), kept where its alpha is at least 128.
    Mesh ground;
    const std::vector<uint32_t> middle = add_ground(ground, 0, 6);
    Mesh world = ground;
    const uint32_t w[4] = {world.vertex(0.0f, -5.0f, 0.0f), world.vertex(0.0f, 5.0f, 0.0f),
                           world.vertex(0.0f, 5.0f, 5.0f), world.vertex(0.0f, -5.0f, 5.0f)};
    world.quad(w[0], w[1], w[2], w[3]);
    const std::vector<float> soup = world.soup();
    const uint32_t count = world.triangle_count();
    std::vector<uint32_t> cutouts(count, occlusion_uncut);
    std::vector<float> attributes(size_t{count} * 9, 0.0f);
    for (uint32_t t = count - 2; t < count; ++t) {
        cutouts[t] = 0;
        for (int k = 0; k < 3; ++k) {
            const float* p = soup.data() + size_t{t} * 9 + k * 3;
            float* a = attributes.data() + size_t{t} * 9 + k * 3;
            a[0] = p[1] + 5.0f;
            a[1] = p[2];
            a[2] = 255.0f;
        }
    }
    CutoutRecord record{};
    record.attributes = record.indices = sonar::render::hit_none;
    record.mask = 0;
    record.size = 4u | 4u << 16;
    record.flags = 255u << 8; // repeated both ways, the constant 255, no vertex alpha
    record.matrix[0][0] = record.matrix[1][1] = 1.0f;
    for (uint32_t a = 128; a < 256; ++a)
        record.pass[a >> 5] |= 1u << (a & 31);
    const auto checker = [](uint32_t texel) { return ((texel & 3) + (texel >> 2)) & 1 ? 0u : 255u; };
    const auto mask_of = [](auto alpha_of) {
        std::vector<uint32_t> words(4, 0);
        for (uint32_t texel = 0; texel < 16; ++texel)
            words[texel >> 2] |= alpha_of(texel) << ((texel & 3) * 8);
        return words;
    };
    const auto scene_of = [&](const std::vector<uint32_t>& words, OcclusionScene& scene) {
        OcclusionCutouts cuts;
        cuts.records = &record;
        cuts.record_count = 1;
        cuts.words = words.data();
        cuts.word_count = static_cast<uint32_t>(words.size());
        cuts.triangle_cutouts = cutouts.data();
        cuts.triangle_attributes = attributes.data();
        REQUIRE(scene.build(soup.data(), count, &cuts));
    };
    const auto bake_ground = [&](const std::vector<uint32_t>& words) {
        OcclusionScene scene;
        scene_of(words, scene);
        std::vector<float> out(ground.vertex_count(), -1.0f);
        REQUIRE(bake_occlusion(scene, ground.positions.data(), ground.vertex_count(), ground.triangles.data(), nullptr,
                               ground.triangle_count(), meter_bake(), out.data()));
        return out;
    };

    // A ray stops at a solid texel and goes through a hole.
    const std::vector<uint32_t> holes = mask_of(checker);
    OcclusionScene scene;
    scene_of(holes, scene);
    CHECK_NEAR(scene.nearest({1.0f, 0.125f, 0.125f}, {-1.0f, 0.0f, 0.0f}, 8.0f), 1.0f, 1e-5f);
    CHECK_EQ(scene.nearest({1.0f, 0.375f, 0.125f}, {-1.0f, 0.0f, 0.0f}, 8.0f), 8.0f);
    CHECK_NEAR(scene.nearest({1.0f, 0.375f, 0.375f}, {-1.0f, 0.0f, 0.0f}, 8.0f), 1.0f, 1e-5f);

    // The fence darkens the ground at its foot less than the solid wall does, and more than nothing; one whose every
    // texel passes is the wall, value for value, and one whose every texel fails is not there.
    const std::vector<float> wall = bake(ground, world);
    const std::vector<float> fence = bake_ground(holes);
    const std::vector<float> full = bake_ground(mask_of([](uint32_t) { return 255u; }));
    const std::vector<float> none = bake_ground(mask_of([](uint32_t) { return 0u; }));
    CHECK(std::memcmp(full.data(), wall.data(), wall.size() * sizeof(float)) == 0);
    for (const float v : none)
        CHECK_EQ(v, 1.0f);
    CHECK(wall[middle[0]] < fence[middle[0]]);
    CHECK(fence[middle[0]] < 0.99f);
    CHECK(wall[middle[1]] < fence[middle[1]]);
    CHECK(fence[middle[1]] < 1.0f);
    std::printf("foot: wall %.4f fence %.4f; a meter off: wall %.4f fence %.4f\n", static_cast<double>(wall[middle[0]]),
                static_cast<double>(fence[middle[0]]), static_cast<double>(wall[middle[1]]),
                static_cast<double>(fence[middle[1]]));
}
