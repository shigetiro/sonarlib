// SPDX-License-Identifier: GPL-3.0-or-later
// The scene's ray structures on the CPU (render/ray_place.hpp): which draws rays see by their masks, which meshes are
// traced, and the positions and indices their builds read.
#include "render/ray_place.hpp"

#include <sonar/dev/render.h>
#include <sonar/render.h>

#include "sl_test.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

namespace {

using sonar::Vector;
using sonar::render::Mesh;
using sonar::render::ray_mask;
using sonar::render::ray_positions;
using sonar::render::ray_traceable;
using sonar::render::RayCover;
using sonar::render::RayPositions;

// A triangle mesh of count vertices, each a FLOAT3 position then a FLOAT2 coordinate (20 bytes).
Mesh triangles(uint32_t count) {
    Mesh m;
    m.vertex_count = count;
    m.vertex_stride = 20;
    m.primitive = SL_PRIMITIVE_TRIANGLES;
    m.attribute_count = 2;
    m.attributes[0] = {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0};
    m.attributes[1] = {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 12};
    return m;
}

float read_float(const Vector<uint8_t>& bytes, size_t at) {
    float f;
    std::memcpy(&f, bytes.data() + at, 4);
    return f;
}

uint32_t read_u32(const Vector<uint8_t>& bytes, size_t at) {
    uint32_t u;
    std::memcpy(&u, bytes.data() + at, 4);
    return u;
}

} // namespace

TEST_CASE("the ray masks") {
    // The world's, the characters' and the unknown's solid draws have a bit of their own; their cut-outs and blended
    // draws share one each, whatever their class; water has its own; the rest are never seen.
    CHECK(ray_mask(SL_DRAW_CLASS_WORLD, RayCover::opaque) == SL_RAY_MASK_WORLD);
    CHECK(ray_mask(SL_DRAW_CLASS_CHARACTER, RayCover::opaque) == SL_RAY_MASK_CHARACTER);
    CHECK(ray_mask(SL_DRAW_CLASS_UNKNOWN, RayCover::opaque) == SL_RAY_MASK_UNKNOWN);
    CHECK(ray_mask(SL_DRAW_CLASS_WORLD, RayCover::cutout) == SL_RAY_MASK_CUTOUT);
    CHECK(ray_mask(SL_DRAW_CLASS_CHARACTER, RayCover::blended) == SL_RAY_MASK_BLENDED);
    CHECK(ray_mask(SL_DRAW_CLASS_WATER, RayCover::blended) == SL_RAY_MASK_WATER);
    CHECK(ray_mask(SL_DRAW_CLASS_WATER, RayCover::opaque) == SL_RAY_MASK_WATER);
    for (const uint32_t cls : {uint32_t{SL_DRAW_CLASS_SKY}, uint32_t{SL_DRAW_CLASS_EFFECT},
                               uint32_t{SL_DRAW_CLASS_BLOB_SHADOW}, uint32_t{SL_DRAW_CLASS_HUD}})
        for (const RayCover cover : {RayCover::opaque, RayCover::cutout, RayCover::blended})
            CHECK(ray_mask(cls, cover) == 0);
    // One bit each, so a query names the kinds it hits by their union, within the instance mask's 8 bits.
    const uint32_t masks[] = {SL_RAY_MASK_WORLD,   SL_RAY_MASK_CHARACTER, SL_RAY_MASK_WATER,
                              SL_RAY_MASK_UNKNOWN, SL_RAY_MASK_CUTOUT,    SL_RAY_MASK_BLENDED};
    uint32_t all = 0;
    for (const uint32_t m : masks) {
        CHECK((m & (m - 1)) == 0);
        CHECK((all & m) == 0);
        all |= m;
    }
    CHECK(all <= 0xFFu);
}

TEST_CASE("the meshes rays see") {
    CHECK(ray_traceable(triangles(3)));
    // Not triangles, empty, or without a position the shapes read.
    {
        Mesh m = triangles(3);
        m.primitive = SL_PRIMITIVE_LINES;
        CHECK(!ray_traceable(m));
        m = triangles(0);
        CHECK(!ray_traceable(m));
        m = triangles(3);
        m.attributes[0].format = SL_VERTEX_UNORM8X4;
        CHECK(!ray_traceable(m));
        m = triangles(3);
        m.attributes[0].semantic = SL_VERTEX_NORMAL;
        CHECK(!ray_traceable(m));
    }
    // Moved on the GPU: joints past the first, weights, terms or morph targets.
    {
        Mesh m = triangles(3);
        m.highest_joint = 2;
        CHECK(!ray_traceable(m));
        m = triangles(3);
        m.attribute_count = 3;
        m.attributes[2] = {SL_VERTEX_WEIGHTS, SL_VERTEX_FLOAT2, 12};
        CHECK(!ray_traceable(m));
        m = triangles(3);
        m.terms = true;
        CHECK(!ray_traceable(m));
        m = triangles(3);
        m.morph_target_count = 1;
        CHECK(!ray_traceable(m));
    }
}

TEST_CASE("the positions builds read") {
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    // Three vertices of 20 bytes, the second's position not finite.
    float vertices[3][5] = {
        {1.0f, 2.0f, 3.0f, 0.5f, 0.5f}, {nan, 0.0f, 0.0f, 0.0f, 0.0f}, {7.0f, 8.0f, 9.0f, 1.0f, 1.0f}};
    Vector<uint8_t> out;
    RayPositions layout;

    // Without indices: three floats a vertex, the one not finite all NaN.
    {
        const Mesh m = triangles(3);
        REQUIRE(ray_positions(m, vertices, nullptr, out, layout));
        CHECK(layout.vertex_count == 3);
        CHECK(layout.index_count == 0);
        REQUIRE(out.size() == 36);
        CHECK(read_float(out, 0) == 1.0f);
        CHECK(read_float(out, 4) == 2.0f);
        CHECK(read_float(out, 8) == 3.0f);
        for (size_t i = 0; i < 3; ++i)
            CHECK(std::isnan(read_float(out, 12 + 4 * i)));
        CHECK(read_float(out, 24) == 7.0f);
        CHECK(read_float(out, 32) == 9.0f);
    }
    // With 16-bit indices: a last vertex all NaN, then the indices as 32 bits from index_offset, one past the mesh's
    // vertices naming that last vertex.
    {
        Mesh m = triangles(3);
        m.index_format = SL_INDEX_U16;
        m.index_count = 6;
        const uint16_t indices[6] = {0, 1, 2, 2, 1, 40};
        REQUIRE(ray_positions(m, vertices, indices, out, layout));
        CHECK(layout.vertex_count == 4);
        CHECK(layout.index_count == 6);
        CHECK(layout.index_offset == 48);
        REQUIRE(out.size() == 48 + 24);
        for (size_t i = 0; i < 3; ++i)
            CHECK(std::isnan(read_float(out, 36 + 4 * i)));
        CHECK(read_u32(out, 48) == 0);
        CHECK(read_u32(out, 56) == 2);
        CHECK(read_u32(out, 60) == 2);
        CHECK(read_u32(out, 68) == 3);
    }
    // 32-bit indices, clamped the same way.
    {
        Mesh m = triangles(3);
        m.index_format = SL_INDEX_U32;
        m.index_count = 3;
        const uint32_t indices[3] = {2, 0, 0xFFFFFFFFu};
        REQUIRE(ray_positions(m, vertices, indices, out, layout));
        CHECK(read_u32(out, 48) == 2);
        CHECK(read_u32(out, 56) == 3);
    }
    // Not traceable, or its data NULL.
    {
        Mesh m = triangles(3);
        CHECK(!ray_positions(m, nullptr, nullptr, out, layout));
        m.index_format = SL_INDEX_U16;
        m.index_count = 3;
        CHECK(!ray_positions(m, vertices, nullptr, out, layout));
        m = triangles(3);
        m.terms = true;
        CHECK(!ray_positions(m, vertices, nullptr, out, layout));
    }
}
