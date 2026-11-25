// SPDX-License-Identifier: GPL-3.0-or-later
// GX mesh building (mesh.h): welding identical vertices across draws, the index list each primitive goes to,
// dropping triangles that welding makes degenerate, bit-exact welding, invalid draws, and failed adds leaving the
// builder as it was.
#include <sonar/fmt/gx/mesh.h>
#include <sonar/base/alloc.h>

#include <sonar/alloc.h>

#include "sl_test.hpp"

#include <cstdint>
#include <vector>

extern "C" int sl_test_gx_mesh_c(void);

namespace {

sl_gx_vertex at(float x, float y, float z = 0.0f) {
    sl_gx_vertex v{};
    v.position[0] = x;
    v.position[1] = y;
    v.position[2] = z;
    return v;
}

sl_gx_draw draw_of(sl_gx_primitive primitive, const std::vector<sl_gx_vertex>& vertices, uint32_t attributes = 0,
                   uint32_t normals = 0) {
    sl_gx_draw d{};
    d.primitive = primitive;
    d.attributes = attributes;
    d.normals = normals;
    d.vertex_count = static_cast<uint32_t>(vertices.size());
    d.vertices = vertices.data();
    return d;
}

std::vector<sl_gx_vertex> vertices_of(const sl_gx_mesh_builder* b) {
    const sl_gx_vertex* v = nullptr;
    const uint32_t count = sl_gx_mesh_builder_vertices(b, &v);
    return std::vector<sl_gx_vertex>(v, v + count);
}

std::vector<uint32_t> indices_of(const sl_gx_mesh_builder* b, sl_gx_mesh_primitive primitive) {
    const uint32_t* i = nullptr;
    const uint32_t count = sl_gx_mesh_builder_indices(b, primitive, &i);
    return std::vector<uint32_t>(i, i + count);
}

// Each index's vertex position, so a check reads as the vertices a primitive uses.
std::vector<float> xs_of(const sl_gx_mesh_builder* b, sl_gx_mesh_primitive primitive) {
    const std::vector<sl_gx_vertex> v = vertices_of(b);
    std::vector<float> xs;
    for (uint32_t i : indices_of(b, primitive))
        xs.push_back(v[i].position[0]);
    return xs;
}

// While alive, sl_mem_alloc succeeds `budget` times, then fails; frees still reach the system allocator.
struct AllocationBudget {
    static void* alloc(void* user, size_t size, size_t align) {
        auto* budget = static_cast<int*>(user);
        if (*budget == 0)
            return nullptr;
        --*budget;
        return sl_allocator_system()->alloc(nullptr, size, align);
    }
    static void release(void*, void* ptr, size_t size, size_t align) {
        sl_allocator_system()->free(nullptr, ptr, size, align);
    }
    int budget;
    const sl_allocator allocator{alloc, release, &budget};
    explicit AllocationBudget(int n) : budget(n) { sl_mem_set_allocator(&allocator); }
    ~AllocationBudget() { sl_mem_set_allocator(nullptr); }
};

} // namespace

TEST_CASE("gx mesh: identical vertices weld across primitives and draws") {
    sl_gx_mesh_builder* b = sl_gx_mesh_builder_create();
    REQUIRE(b != nullptr);
    // Two quads sharing an edge (x 1 and 2), and a triangle reusing one of their corners in a later draw.
    const std::vector<sl_gx_vertex> quads = {at(0, 0), at(1, 0), at(2, 1), at(3, 1),
                                             at(1, 0), at(4, 0), at(5, 1), at(2, 1)};
    const sl_gx_draw q = draw_of(SL_GX_QUADS, quads);
    REQUIRE(sl_gx_mesh_builder_add(b, &q));
    CHECK_EQ(vertices_of(b).size(), 6u);
    CHECK((xs_of(b, SL_GX_MESH_TRIANGLES) == std::vector<float>{0, 1, 2, 0, 2, 3, 1, 4, 5, 1, 5, 2}));

    const std::vector<sl_gx_vertex> triangle = {at(3, 1), at(6, 0), at(7, 0)};
    const sl_gx_draw d = draw_of(SL_GX_TRIANGLES, triangle);
    REQUIRE(sl_gx_mesh_builder_add(b, &d));
    CHECK_EQ(vertices_of(b).size(), 8u);
    CHECK_EQ(indices_of(b, SL_GX_MESH_TRIANGLES)[12], indices_of(b, SL_GX_MESH_TRIANGLES)[5]);

    sl_gx_mesh_builder_clear(b);
    CHECK_EQ(vertices_of(b).size(), 0u);
    CHECK_EQ(indices_of(b, SL_GX_MESH_TRIANGLES).size(), 0u);
    sl_gx_mesh_builder_destroy(b);
    sl_gx_mesh_builder_destroy(nullptr);
}

TEST_CASE("gx mesh: triangles welding makes degenerate are dropped") {
    sl_gx_mesh_builder* b = sl_gx_mesh_builder_create();
    REQUIRE(b != nullptr);
    // A strip stitched with a repeated vertex: (0 1 2), (1 2 2) and (2 2 3) degenerate, then (2 4 3).
    const std::vector<sl_gx_vertex> strip = {at(0, 0), at(1, 0), at(2, 0), at(2, 0), at(3, 0), at(4, 0)};
    const sl_gx_draw d = draw_of(SL_GX_TRIANGLE_STRIP, strip);
    REQUIRE(sl_gx_mesh_builder_add(b, &d));
    CHECK_EQ(vertices_of(b).size(), 5u);
    CHECK((xs_of(b, SL_GX_MESH_TRIANGLES) == std::vector<float>{0, 1, 2, 2, 4, 3}));
    sl_gx_mesh_builder_destroy(b);
}

TEST_CASE("gx mesh: each primitive goes to its own index list") {
    sl_gx_mesh_builder* b = sl_gx_mesh_builder_create();
    REQUIRE(b != nullptr);
    const std::vector<sl_gx_vertex> strip = {at(0, 0), at(1, 0), at(2, 0)};
    const std::vector<sl_gx_vertex> points = {at(1, 0), at(9, 0)};
    // Triangles' fourth vertex starts a triangle it cannot finish, so it is not welded in.
    const std::vector<sl_gx_vertex> triangles = {at(0, 0), at(1, 0), at(2, 0), at(8, 0)};
    const sl_gx_draw lines = draw_of(SL_GX_LINE_STRIP, strip, 1u << SL_GX_VA_POS);
    const sl_gx_draw dots = draw_of(SL_GX_POINTS, points, 1u << SL_GX_VA_CLR0, 3);
    const sl_gx_draw tris = draw_of(SL_GX_TRIANGLES, triangles, 1u << SL_GX_VA_POS, 1);
    REQUIRE(sl_gx_mesh_builder_add(b, &lines));
    REQUIRE(sl_gx_mesh_builder_add(b, &dots));
    REQUIRE(sl_gx_mesh_builder_add(b, &tris));
    CHECK((xs_of(b, SL_GX_MESH_LINES) == std::vector<float>{0, 1, 1, 2}));
    CHECK((xs_of(b, SL_GX_MESH_POINTS) == std::vector<float>{1, 9}));
    CHECK((xs_of(b, SL_GX_MESH_TRIANGLES) == std::vector<float>{0, 1, 2}));
    CHECK_EQ(vertices_of(b).size(), 4u);
    uint32_t normals = 0;
    CHECK_EQ(sl_gx_mesh_builder_attributes(b, &normals), (1u << SL_GX_VA_POS) | (1u << SL_GX_VA_CLR0));
    CHECK_EQ(normals, 3u);

    // Too few vertices for a primitive adds nothing, and succeeds.
    const std::vector<sl_gx_vertex> two = {at(0, 0), at(1, 0)};
    const sl_gx_draw short_fan = draw_of(SL_GX_TRIANGLE_FAN, two);
    REQUIRE(sl_gx_mesh_builder_add(b, &short_fan));
    CHECK_EQ(indices_of(b, SL_GX_MESH_TRIANGLES).size(), 3u);
    sl_gx_mesh_builder_destroy(b);
}

TEST_CASE("gx mesh: only vertices identical bit for bit weld") {
    sl_gx_mesh_builder* b = sl_gx_mesh_builder_create();
    REQUIRE(b != nullptr);
    // Positive and negative zero, a texture matrix index, and a color each keep vertices apart.
    std::vector<sl_gx_vertex> points = {at(0, 0), at(-0.0f, 0), at(0, 0), at(0, 0), at(0, 0)};
    points[2].texture_matrix[7] = 30;
    points[3].color[1][3] = 255;
    const sl_gx_draw d = draw_of(SL_GX_POINTS, points);
    REQUIRE(sl_gx_mesh_builder_add(b, &d));
    CHECK_EQ(vertices_of(b).size(), 4u);
    CHECK((indices_of(b, SL_GX_MESH_POINTS) == std::vector<uint32_t>{0, 1, 2, 3, 0}));
    sl_gx_mesh_builder_destroy(b);
}

TEST_CASE("gx mesh: invalid draws and arguments are refused") {
    sl_gx_mesh_builder* b = sl_gx_mesh_builder_create();
    REQUIRE(b != nullptr);
    sl_gx_draw d{};
    d.primitive = SL_GX_TRIANGLES;
    d.vertex_count = 3;
    CHECK_EQ(sl_gx_mesh_builder_add(b, &d), 0);
    const std::vector<sl_gx_vertex> triangle = {at(0, 0), at(1, 0), at(2, 0)};
    d = draw_of(static_cast<sl_gx_primitive>(0x81), triangle);
    CHECK_EQ(sl_gx_mesh_builder_add(b, &d), 0);
    CHECK_EQ(sl_gx_mesh_builder_add(b, nullptr), 0);
    CHECK_EQ(sl_gx_mesh_builder_add(nullptr, &d), 0);
    CHECK_EQ(vertices_of(b).size(), 0u);
    CHECK_EQ(sl_gx_mesh_builder_indices(b, static_cast<sl_gx_mesh_primitive>(3), nullptr), 0u);
    CHECK_EQ(sl_gx_mesh_builder_vertices(nullptr, nullptr), 0u);
    sl_gx_mesh_builder_destroy(b);
}

TEST_CASE("gx mesh: an add that runs out of memory leaves the builder as it was") {
    const std::vector<sl_gx_vertex> first = {at(0, 0), at(1, 0), at(2, 0), at(3, 0)};
    std::vector<sl_gx_vertex> second;
    for (int i = 0; i < 64; ++i)
        second.push_back(at(static_cast<float>(i % 40), 1));
    const sl_gx_draw a = draw_of(SL_GX_QUADS, first);
    const sl_gx_draw c = draw_of(SL_GX_TRIANGLE_STRIP, second);
    // Every allocation the second add makes fails in turn, until it has enough to succeed.
    bool succeeded = false;
    for (int budget = 0; budget < 64 && !succeeded; ++budget) {
        sl_gx_mesh_builder* b = sl_gx_mesh_builder_create();
        REQUIRE(b != nullptr);
        REQUIRE(sl_gx_mesh_builder_add(b, &a));
        const std::vector<sl_gx_vertex> vertices = vertices_of(b);
        const std::vector<uint32_t> indices = indices_of(b, SL_GX_MESH_TRIANGLES);
        int added;
        {
            AllocationBudget limit(budget);
            added = sl_gx_mesh_builder_add(b, &c);
        }
        if (added) {
            succeeded = true;
            CHECK_EQ(vertices_of(b).size(), 44u);
        } else {
            CHECK_EQ(vertices_of(b).size(), vertices.size());
            CHECK((indices_of(b, SL_GX_MESH_TRIANGLES) == indices));
            // Its welds went with it: adding again, with memory, welds as a fresh builder would.
            REQUIRE(sl_gx_mesh_builder_add(b, &c));
            CHECK_EQ(vertices_of(b).size(), 44u);
        }
        sl_gx_mesh_builder_destroy(b);
    }
    CHECK(succeeded);
}

TEST_CASE("gx mesh: the header is valid C") { CHECK_EQ(sl_test_gx_mesh_c(), 0); }
