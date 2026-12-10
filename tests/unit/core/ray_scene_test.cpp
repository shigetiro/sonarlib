// SPDX-License-Identifier: GPL-3.0-or-later
// The scene's ray structures on the CPU (render/ray_place.hpp): which draws rays see by their masks, which meshes are
// traced and how, and the positions, skins and indices their builds read.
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
using sonar::render::ray_kind;
using sonar::render::ray_mask;
using sonar::render::ray_positions;
using sonar::render::ray_skin;
using sonar::render::ray_traceable;
using sonar::render::RayCover;
using sonar::render::RayKind;
using sonar::render::RayPositions;
using sonar::render::RaySkin;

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

// A triangle mesh of count vertices, each a FLOAT3 position, UINT8X4 joints and, where weighted, UNORM8X4 weights
// (20 bytes).
Mesh jointed(uint32_t count, bool weighted) {
    Mesh m;
    m.vertex_count = count;
    m.vertex_stride = 20;
    m.primitive = SL_PRIMITIVE_TRIANGLES;
    m.attribute_count = weighted ? 3 : 2;
    m.attributes[0] = {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0};
    m.attributes[1] = {SL_VERTEX_JOINTS, SL_VERTEX_UINT8X4, 12};
    m.attributes[2] = {SL_VERTEX_WEIGHTS, SL_VERTEX_UNORM8X4, 16};
    m.highest_joint = 1;
    return m;
}

struct JointedVertex {
    float position[3];
    uint8_t joints[4];
    uint8_t weights[4];
};
static_assert(sizeof(JointedVertex) == 20);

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
    // draws (plus blended effects, which reflect without casting shadows) share one each; water has its own; the rest
    // are never seen.
    CHECK(ray_mask(SL_DRAW_CLASS_WORLD, RayCover::opaque) == SL_RAY_MASK_WORLD);
    CHECK(ray_mask(SL_DRAW_CLASS_CHARACTER, RayCover::opaque) == SL_RAY_MASK_CHARACTER);
    CHECK(ray_mask(SL_DRAW_CLASS_UNKNOWN, RayCover::opaque) == SL_RAY_MASK_UNKNOWN);
    for (const RayCover cover : {RayCover::cutout, RayCover::cutout_whole, RayCover::cutout_unseen})
        CHECK(ray_mask(SL_DRAW_CLASS_WORLD, cover) == SL_RAY_MASK_CUTOUT);
    CHECK(ray_mask(SL_DRAW_CLASS_CHARACTER, RayCover::blended) == SL_RAY_MASK_BLENDED);
    CHECK(ray_mask(SL_DRAW_CLASS_EFFECT, RayCover::blended) == SL_RAY_MASK_BLENDED);
    CHECK(ray_mask(SL_DRAW_CLASS_EFFECT, RayCover::opaque) == 0);
    CHECK(ray_mask(SL_DRAW_CLASS_EFFECT, RayCover::cutout) == 0);
    CHECK(ray_mask(SL_DRAW_CLASS_WATER, RayCover::blended) == SL_RAY_MASK_WATER);
    CHECK(ray_mask(SL_DRAW_CLASS_WATER, RayCover::opaque) == SL_RAY_MASK_WATER);
    for (const uint32_t cls :
         {uint32_t{SL_DRAW_CLASS_SKY}, uint32_t{SL_DRAW_CLASS_BLOB_SHADOW}, uint32_t{SL_DRAW_CLASS_HUD}})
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
    // Nor do the marks of what casts and what occludes share a bit with a kind or each other.
    CHECK((all & (SL_RAY_MASK_CASTS_SHADOWS | SL_RAY_MASK_OCCLUDES)) == 0);
    CHECK(SL_RAY_MASK_CASTS_SHADOWS != SL_RAY_MASK_OCCLUDES);
    CHECK((all | SL_RAY_MASK_CASTS_SHADOWS | SL_RAY_MASK_OCCLUDES) <= 0xFFu);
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

TEST_CASE("how rays see a mesh") {
    CHECK(ray_kind(triangles(3)) == RayKind::rigid);
    // Joints all the first stay rigid, placed by the first transform; past it, skinned.
    {
        Mesh m = jointed(3, false);
        m.highest_joint = 0;
        CHECK(ray_kind(m) == RayKind::rigid);
        m.highest_joint = 1;
        CHECK(ray_kind(m) == RayKind::skinned);
        CHECK(!ray_traceable(m));
        m.attributes[1].format = SL_VERTEX_UNORM8X4; // joints the shaders do not read
        CHECK(ray_kind(m) == RayKind::none);
    }
    // Weights with joints, whatever the highest; without joints, or of a format weights are not, never.
    {
        Mesh m = jointed(3, true);
        CHECK(ray_kind(m) == RayKind::skinned);
        m.highest_joint = 0;
        CHECK(ray_kind(m) == RayKind::skinned);
        m.attributes[2].format = SL_VERTEX_UINT8X4;
        CHECK(ray_kind(m) == RayKind::none);
        m = jointed(3, true);
        m.attributes[1].semantic = SL_VERTEX_TEXCOORD;
        CHECK(ray_kind(m) == RayKind::none);
    }
    // Terms, without a position attribute too; none of them never.
    {
        Mesh m = triangles(3);
        m.attribute_count = 0;
        m.terms = true;
        m.term_count = 3;
        CHECK(ray_kind(m) == RayKind::skinned);
        m.term_count = 0;
        CHECK(ray_kind(m) == RayKind::none);
        m = jointed(3, true);
        m.primitive = SL_PRIMITIVE_LINES;
        CHECK(ray_kind(m) == RayKind::none);
    }
    // Morph targets: skinned, a rigid mesh's too, so the present's morphs move them; seen or not as without them.
    {
        Mesh m = triangles(3);
        m.morph_target_count = 1;
        CHECK(ray_kind(m) == RayKind::skinned);
        CHECK(!ray_traceable(m));
        m = jointed(3, false);
        m.highest_joint = 0;
        m.morph_target_count = 1;
        CHECK(ray_kind(m) == RayKind::skinned);
        m = jointed(3, true);
        m.morph_target_count = 2;
        CHECK(ray_kind(m) == RayKind::skinned);
        m = triangles(3);
        m.attribute_count = 0;
        m.terms = true;
        m.term_count = 3;
        m.morph_target_count = 1;
        CHECK(ray_kind(m) == RayKind::skinned);
        m.term_count = 0;
        CHECK(ray_kind(m) == RayKind::none);
        m = triangles(3);
        m.morph_target_count = 1;
        m.attributes[0].format = SL_VERTEX_UNORM8X4;
        CHECK(ray_kind(m) == RayKind::none);
    }
}

TEST_CASE("the skins builds read") {
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    Vector<uint8_t> out;
    RaySkin layout;
    // A term at word w: the joint, the weight, the position.
    const auto check_term = [&out](uint32_t w, uint32_t joint, float weight, float x, float y, float z) {
        CHECK(read_u32(out, size_t{w} * 4u) == joint);
        CHECK(read_float(out, size_t{w + 1} * 4u) == weight);
        CHECK(read_float(out, size_t{w + 2} * 4u) == x);
        CHECK(read_float(out, size_t{w + 3} * 4u) == y);
        CHECK(read_float(out, size_t{w + 4} * 4u) == z);
    };

    // Joints alone: a term of weight 1 a vertex, by its first joint; a position not finite all NaN.
    {
        const JointedVertex vertices[3] = {
            {{1.0f, 2.0f, 3.0f}, {1, 0, 0, 0}, {}}, {{4.0f, 5.0f, 6.0f}, {0, 1, 1, 1}, {}}, {{nan, 0, 0}, {1}, {}}};
        const Mesh m = jointed(3, false);
        REQUIRE(ray_skin(m, vertices, nullptr, nullptr, nullptr, out, layout));
        CHECK(layout.vertex_count == 3);
        CHECK(layout.term_count == 3);
        CHECK(layout.terms_at == 4);
        CHECK(layout.index_count == 0);
        REQUIRE(out.size() == (4 + 3 * 5) * 4);
        for (uint32_t v = 0; v <= 3; ++v)
            CHECK(read_u32(out, v * 4u) == v);
        check_term(4, 1, 1.0f, 1.0f, 2.0f, 3.0f);
        check_term(9, 0, 1.0f, 4.0f, 5.0f, 6.0f);
        CHECK(read_u32(out, 14 * 4) == 1);
        for (uint32_t i = 16; i < 19; ++i)
            CHECK(std::isnan(read_float(out, i * 4u)));
        CHECK(!layout.terms);
    }
    // A rigid mesh with morph targets: joint 0 a vertex, with joints or without, its elements its vertices.
    {
        const JointedVertex vertices[3] = {
            {{1.0f, 2.0f, 3.0f}, {7, 0, 0, 0}, {}}, {{4.0f, 5.0f, 6.0f}, {}, {}}, {{7.0f, 8.0f, 9.0f}, {}, {}}};
        Mesh m = jointed(3, false);
        m.highest_joint = 0;
        m.morph_target_count = 1;
        REQUIRE(ray_skin(m, vertices, nullptr, nullptr, nullptr, out, layout));
        CHECK(layout.term_count == 3);
        CHECK(!layout.terms);
        check_term(4, 0, 1.0f, 1.0f, 2.0f, 3.0f);
        check_term(14, 0, 1.0f, 7.0f, 8.0f, 9.0f);
        m = triangles(3);
        m.morph_target_count = 1;
        const float plain[3][5] = {{1.0f, 2.0f, 3.0f, 0, 0}, {4.0f, 5.0f, 6.0f, 0, 0}, {7.0f, 8.0f, 9.0f, 0, 0}};
        REQUIRE(ray_skin(m, plain, nullptr, nullptr, nullptr, out, layout));
        CHECK(layout.term_count == 3);
        check_term(9, 0, 1.0f, 4.0f, 5.0f, 6.0f);
    }
    // Weights: a term for each joint of nonzero weight, none for a vertex weighing nothing, which sits at the origin.
    {
        const JointedVertex vertices[3] = {{{1.0f, 0, 0}, {2, 3, 0, 0}, {255, 0, 0, 0}},
                                           {{0, 1.0f, 0}, {0, 1, 2, 3}, {0, 51, 0, 204}},
                                           {{0, 0, 1.0f}, {1, 1, 1, 1}, {0, 0, 0, 0}}};
        const Mesh m = jointed(3, true);
        REQUIRE(ray_skin(m, vertices, nullptr, nullptr, nullptr, out, layout));
        CHECK(layout.term_count == 3);
        REQUIRE(out.size() == (4 + 3 * 5) * 4);
        CHECK(read_u32(out, 0) == 0);
        CHECK(read_u32(out, 4) == 1);
        CHECK(read_u32(out, 8) == 3);
        CHECK(read_u32(out, 12) == 3);
        check_term(4, 2, 1.0f, 1.0f, 0.0f, 0.0f);
        check_term(9, 1, 0.2f, 0.0f, 1.0f, 0.0f);
        check_term(14, 3, 0.8f, 0.0f, 1.0f, 0.0f);
    }
    // Terms as given; with 16-bit indices after them as 32 bits, one past the vertices naming none.
    {
        Mesh m = triangles(3);
        m.attribute_count = 0;
        m.terms = true;
        m.term_count = 3;
        m.index_format = SL_INDEX_U16;
        m.index_count = 3;
        const uint32_t starts[4] = {0, 2, 2, 3};
        const sl_mesh_term terms[3] = {
            {4, 0.5f, {1.0f, 2.0f, 3.0f}, {}}, {5, -0.5f, {4.0f, 5.0f, 6.0f}, {}}, {6, 2.0f, {nan, 8.0f, 9.0f}, {}}};
        const uint16_t indices[3] = {2, 0, 9};
        REQUIRE(ray_skin(m, nullptr, indices, starts, terms, out, layout));
        CHECK(layout.term_count == 3);
        CHECK(layout.index_count == 3);
        CHECK(layout.index_offset == (4 + 15) * 4);
        REQUIRE(out.size() == (4 + 15 + 3) * 4);
        CHECK(read_u32(out, 4) == 2);
        CHECK(read_u32(out, 8) == 2);
        check_term(4, 4, 0.5f, 1.0f, 2.0f, 3.0f);
        check_term(9, 5, -0.5f, 4.0f, 5.0f, 6.0f);
        CHECK(read_u32(out, 14 * 4) == 6);
        CHECK(std::isnan(read_float(out, 16 * 4)));
        CHECK(std::isnan(read_float(out, 18 * 4)));
        CHECK(read_u32(out, 19 * 4) == 2);
        CHECK(read_u32(out, 20 * 4) == 0);
        CHECK(read_u32(out, 21 * 4) == 3);
        CHECK(layout.terms);

        // Starts that are not the terms'.
        uint32_t bad[4] = {1, 2, 2, 3};
        CHECK(!ray_skin(m, nullptr, indices, bad, terms, out, layout));
        const uint32_t backwards[4] = {0, 2, 1, 3};
        CHECK(!ray_skin(m, nullptr, indices, backwards, terms, out, layout));
        bad[0] = 0;
        bad[3] = 2;
        CHECK(!ray_skin(m, nullptr, indices, bad, terms, out, layout));
        CHECK(!ray_skin(m, nullptr, indices, nullptr, terms, out, layout));
        CHECK(!ray_skin(m, nullptr, nullptr, starts, terms, out, layout));
    }
    // Rigid or not seen, or without vertices.
    {
        CHECK(!ray_skin(triangles(3), nullptr, nullptr, nullptr, nullptr, out, layout));
        const Mesh m = jointed(3, false);
        CHECK(!ray_skin(m, nullptr, nullptr, nullptr, nullptr, out, layout));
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
