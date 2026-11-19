// Made normals (render/normals.hpp; rendering.md, Classic materials, Made normals; step 17i): a cube of split faces
// keeps its faces' normals, a sphere of shared vertices gets smooth ones, a seam of texture coordinates at one
// position is smoothed, and a crease past 60 degrees is kept; and what a mesh without one is given.
#include "render/normals.hpp"

#include <sonar/render.h>

#include "sl_test.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace {

using sonar::Vector;
using sonar::render::make_normals;
using sonar::render::Mesh;

struct V3 {
    float x, y, z;
};

V3 unit(V3 v) {
    const float l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    return {v.x / l, v.y / l, v.z / l};
}

float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

// A mesh of triangles of FLOAT3 positions at offset 0 and texture coordinates after them, indexed by u16 unless
// indices is empty.
Mesh mesh_of(uint32_t vertex_count, uint32_t stride, uint32_t index_count) {
    Mesh m;
    m.vertex_count = vertex_count;
    m.vertex_stride = stride;
    m.index_count = index_count;
    m.index_format = index_count ? SL_INDEX_U16 : SL_INDEX_NONE;
    m.primitive = SL_PRIMITIVE_TRIANGLES;
    m.attribute_count = 1;
    m.attributes[0] = {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0};
    return m;
}

V3 normal_at(const Vector<float>& out, uint32_t v) { return {out[v * 3], out[v * 3 + 1], out[v * 3 + 2]}; }

bool near(V3 a, V3 b, float within) {
    return std::fabs(a.x - b.x) <= within && std::fabs(a.y - b.y) <= within && std::fabs(a.z - b.z) <= within;
}

// A sphere of radius 2 by rings: its poles single vertices, each ring's vertices shared around it, or with seam a
// last column at the first's positions, which a texture's coordinates would wrap at.
struct Sphere {
    std::vector<float> vertices; // x, y, z, u, v
    std::vector<uint16_t> indices;
    uint32_t columns = 0;
};

Sphere sphere(bool seam) {
    constexpr uint32_t rings = 12, slices = 24;
    constexpr float pi = 3.14159265358979f;
    Sphere s;
    s.columns = seam ? slices + 1 : slices;
    const auto add = [&s](float x, float y, float z, float u, float v) {
        s.vertices.insert(s.vertices.end(), {x, y, z, u, v});
    };
    add(0.0f, 2.0f, 0.0f, 0.5f, 0.0f); // 0: the top
    for (uint32_t r = 1; r < rings; ++r) {
        const float polar = pi * static_cast<float>(r) / rings;
        for (uint32_t c = 0; c < s.columns; ++c) {
            const float around = 2.0f * pi * static_cast<float>(c % slices) / slices;
            add(2.0f * std::sin(polar) * std::cos(around), 2.0f * std::cos(polar),
                2.0f * std::sin(polar) * std::sin(around), static_cast<float>(c) / slices,
                static_cast<float>(r) / rings);
        }
    }
    const auto bottom = static_cast<uint16_t>(s.vertices.size() / 5);
    add(0.0f, -2.0f, 0.0f, 0.5f, 1.0f);
    const auto at = [&s](uint32_t r, uint32_t c) { return static_cast<uint16_t>(1 + (r - 1) * s.columns + c); };
    for (uint32_t c = 0; c < slices; ++c) {
        const uint32_t next = seam ? c + 1 : (c + 1) % slices;
        s.indices.insert(s.indices.end(), {0, at(1, next), at(1, c)});
        for (uint32_t r = 1; r + 1 < rings; ++r)
            s.indices.insert(s.indices.end(),
                             {at(r, c), at(r, next), at(r + 1, c), at(r, next), at(r + 1, next), at(r + 1, c)});
        s.indices.insert(s.indices.end(), {at(rings - 1, c), at(rings - 1, next), bottom});
    }
    return s;
}

} // namespace

TEST_CASE("made normals: a cube of split faces keeps its faces' normals") {
    // Each face its own four vertices, counter-clockwise from outside.
    const V3 faces[6][4] = {
        {{1, -1, -1}, {1, 1, -1}, {1, 1, 1}, {1, -1, 1}}, {{-1, -1, 1}, {-1, 1, 1}, {-1, 1, -1}, {-1, -1, -1}},
        {{-1, 1, -1}, {-1, 1, 1}, {1, 1, 1}, {1, 1, -1}}, {{-1, -1, 1}, {-1, -1, -1}, {1, -1, -1}, {1, -1, 1}},
        {{-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}}, {{1, -1, -1}, {-1, -1, -1}, {-1, 1, -1}, {1, 1, -1}},
    };
    const V3 expected[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    std::vector<V3> vertices;
    std::vector<uint16_t> indices;
    for (uint32_t f = 0; f < 6; ++f) {
        const auto first = static_cast<uint16_t>(vertices.size());
        for (const V3& p : faces[f])
            vertices.push_back(p);
        indices.insert(indices.end(), {first, static_cast<uint16_t>(first + 1), static_cast<uint16_t>(first + 2), first,
                                       static_cast<uint16_t>(first + 2), static_cast<uint16_t>(first + 3)});
    }
    const Mesh m = mesh_of(24, sizeof(V3), static_cast<uint32_t>(indices.size()));
    Vector<float> out;
    REQUIRE(make_normals(m, vertices.data(), indices.data(), out));
    REQUIRE_EQ(out.size(), size_t{24 * 3});
    for (uint32_t v = 0; v < 24; ++v)
        CHECK(near(normal_at(out, v), expected[v / 4], 1e-6f));
}

TEST_CASE("made normals: a sphere of shared vertices gets smooth ones") {
    const Sphere s = sphere(false);
    const auto count = static_cast<uint32_t>(s.vertices.size() / 5);
    const Mesh m = mesh_of(count, 5 * sizeof(float), static_cast<uint32_t>(s.indices.size()));
    Vector<float> out;
    REQUIRE(make_normals(m, s.vertices.data(), s.indices.data(), out));
    float worst = 1.0f;
    for (uint32_t v = 0; v < count; ++v) {
        const V3 n = normal_at(out, v);
        CHECK(std::fabs(dot(n, n) - 1.0f) < 1e-5f);
        worst = std::min(worst, dot(n, unit({s.vertices[v * 5], s.vertices[v * 5 + 1], s.vertices[v * 5 + 2]})));
    }
    // Each its point's direction from the center, within a degree: its rings and columns are 15 degrees apart, and
    // each quad's diagonal leans one way.
    std::printf("  the sphere's made normals are within %.3f degrees of its points' directions\n",
                std::acos(std::min(worst, 1.0f)) * 57.29578f);
    CHECK(worst > std::cos(1.0f / 57.29578f));
}

TEST_CASE("made normals: a seam of texture coordinates at one position is smoothed") {
    // The same sphere split at a column: its vertices there, two at each position, each get what the sphere's one
    // vertex did.
    const Sphere whole = sphere(false), split = sphere(true);
    Vector<float> a, b;
    const Mesh mw = mesh_of(static_cast<uint32_t>(whole.vertices.size() / 5), 5 * sizeof(float),
                            static_cast<uint32_t>(whole.indices.size()));
    const Mesh ms = mesh_of(static_cast<uint32_t>(split.vertices.size() / 5), 5 * sizeof(float),
                            static_cast<uint32_t>(split.indices.size()));
    REQUIRE(make_normals(mw, whole.vertices.data(), whole.indices.data(), a));
    REQUIRE(make_normals(ms, split.vertices.data(), split.indices.data(), b));
    uint32_t seam = 0;
    for (uint32_t r = 1; r < 12; ++r) {
        const uint32_t w = 1 + (r - 1) * whole.columns, first = 1 + (r - 1) * split.columns,
                       last = first + split.columns - 1;
        CHECK(near(normal_at(b, first), normal_at(a, w), 1e-6f));
        CHECK(near(normal_at(b, last), normal_at(a, w), 1e-6f));
        ++seam;
    }
    CHECK_EQ(seam, 11u);
}

TEST_CASE("made normals: a crease past 60 degrees is kept, and one within is smoothed") {
    // Two quads hinged along x = 0, split at the hinge: the left flat, facing +z, the right tilted down by an angle
    // about the y axis, so their normals are that angle apart.
    for (const float degrees : {50.0f, 70.0f}) {
        const float t = degrees / 57.29578f;
        const V3 left_n{0, 0, 1}, right_n{std::sin(t), 0, std::cos(t)};
        const V3 vertices[8] = {
            {-1, -1, 0},
            {0, -1, 0},
            {0, 1, 0},
            {-1, 1, 0}, // the left quad
            {0, -1, 0},
            {std::cos(t), -1, -std::sin(t)},
            {std::cos(t), 1, -std::sin(t)},
            {0, 1, 0}, // the right
        };
        const uint16_t indices[12] = {0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
        const Mesh m = mesh_of(8, sizeof(V3), 12);
        Vector<float> out;
        REQUIRE(make_normals(m, vertices, indices, out));
        const V3 between = unit({left_n.x + right_n.x, 0, left_n.z + right_n.z});
        for (uint32_t v = 0; v < 8; ++v) {
            const bool hinge = v == 1 || v == 2 || v == 4 || v == 7;
            const V3 own = v < 4 ? left_n : right_n;
            // At a vertex of the hinge each quad's angles sum to a right angle, so the two weigh the same.
            CHECK(near(normal_at(out, v), hinge && degrees < 60.0f ? between : own, 1e-5f));
        }
    }
}

TEST_CASE("made normals: unindexed and SNORM16 meshes, and what is given none") {
    // A triangle unindexed of SNORM16X4 positions, facing +z, and a degenerate one beside it.
    const int16_t snorm[6][4] = {{0, 0, 0, 0},      {32767, 0, 0, 0},  {0, 32767, 0, 0},
                                 {-32767, 0, 0, 0}, {-32767, 0, 0, 0}, {-32767, 0, 0, 0}};
    Mesh m = mesh_of(6, sizeof snorm[0], 0);
    m.attributes[0].format = SL_VERTEX_SNORM16X4;
    Vector<float> out;
    REQUIRE(make_normals(m, snorm, nullptr, out));
    for (uint32_t v = 0; v < 3; ++v)
        CHECK(near(normal_at(out, v), {0, 0, 1}, 1e-6f));
    // The degenerate triangle's vertices are of no triangle with an area: all three are zero.
    for (uint32_t v = 3; v < 6; ++v)
        CHECK(near(normal_at(out, v), {0, 0, 0}, 0.0f));

    // An index past the vertices, a short last triangle, and a position not finite are passed by.
    const V3 vertices[4] = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {NAN, 0, 0}};
    const uint16_t indices[8] = {0, 1, 2, 0, 1, 9, 0, 3};
    Mesh bad = mesh_of(4, sizeof(V3), 8);
    REQUIRE(make_normals(bad, vertices, indices, out));
    for (uint32_t v = 0; v < 3; ++v)
        CHECK(near(normal_at(out, v), {0, 0, 1}, 1e-6f));
    CHECK(near(normal_at(out, 3), {0, 0, 0}, 0.0f));

    // None for lines, points, particles, a position it cannot read, no vertices or no indices.
    for (const sl_primitive p : {SL_PRIMITIVE_LINES, SL_PRIMITIVE_POINTS, SL_PRIMITIVE_PARTICLES}) {
        Mesh other = mesh_of(4, sizeof(V3), 8);
        other.primitive = p;
        CHECK(!make_normals(other, vertices, indices, out));
        CHECK(out.empty());
    }
    Mesh half = mesh_of(4, sizeof(V3), 8); // bytes, not a position
    half.attributes[0].format = SL_VERTEX_UNORM8X4;
    CHECK(!make_normals(half, vertices, indices, out));
    Mesh none = mesh_of(4, sizeof(V3), 8);
    none.attributes[0].semantic = SL_VERTEX_COLOR;
    CHECK(!make_normals(none, vertices, indices, out));
    CHECK(!make_normals(bad, nullptr, indices, out));
    CHECK(!make_normals(bad, vertices, nullptr, out));
    CHECK(out.empty());
}
