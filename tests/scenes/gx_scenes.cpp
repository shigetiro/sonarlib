// GX streams through the transitional front end (gx_frontend.h) on the GPU sink. Each stream sets up GX itself
// from every register 0, as a game does after GXInit: the EFB's viewport, scissor and offset, the projection, the
// matrices in XF memory, the vertex format and the pixel state, so the scene checks what the front end makes of
// GX's numbers as well as what the sink draws.
#include <sonar/gx_frontend.h>

#include "scene.hpp"

#include <bit>
#include <cstdint>
#include <initializer_list>
#include <vector>

using namespace sonar::scenes;

namespace {

// GX command bytes, big-endian.
struct Stream {
    std::vector<uint8_t> bytes;

    Stream& u8(uint32_t v) {
        bytes.push_back(static_cast<uint8_t>(v));
        return *this;
    }
    Stream& u16(uint32_t v) { return u8(v >> 8).u8(v); }
    Stream& u32(uint32_t v) { return u16(v >> 16).u16(v); }
    Stream& f32(float v) { return u32(std::bit_cast<uint32_t>(v)); }
    Stream& bp(uint32_t reg, uint32_t value) { return u8(0x61).u32(reg << 24 | value); }
    Stream& cp(uint32_t reg, uint32_t value) { return u8(0x08).u8(reg).u32(value); }
    Stream& xf(uint32_t address, std::initializer_list<uint32_t> values) {
        u8(0x10).u32(static_cast<uint32_t>(values.size() - 1) << 16 | address);
        for (uint32_t v : values)
            u32(v);
        return *this;
    }
    Stream& xf(uint32_t address, std::initializer_list<float> values) {
        u8(0x10).u32(static_cast<uint32_t>(values.size() - 1) << 16 | address);
        for (float v : values)
            f32(v);
        return *this;
    }
    Stream& draw(uint32_t primitive, uint32_t count) { return u8(primitive).u16(count); }
    // A vertex of format 0: an XYZ float position and an RGBA8 color, after its matrix index when the VCD has one.
    Stream& vertex(float x, float y, float z, uint32_t rgba) { return f32(x).f32(y).f32(z).u32(rgba); }
    Stream& vertex(uint32_t matrix, float x, float y, float z, uint32_t rgba) {
        return u8(matrix).vertex(x, y, z, rgba);
    }
};

// The EFB's top-left corner, in the coordinates the scissor and viewport registers use: GX adds 342 to both so
// that guard-band pixels stay positive, and the scissor offset takes it back off.
constexpr uint32_t origin = 342;

// A scissor of EFB pixels x0 to x1 and y0 to y1, inclusive.
Stream& scissor(Stream& s, uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1) {
    return s.bp(0x20, (origin + x0) << 12 | (origin + y0)).bp(0x21, (origin + x1) << 12 | (origin + y1));
}

// A position matrix: rows of x, y and z, each its translation last.
Stream& matrix(Stream& s, uint32_t index, std::initializer_list<float> rows) { return s.xf(index * 4, rows); }

// GXSetZMode(enable, LEQUAL, write) and GXSetBlendMode, with color writes on.
constexpr uint32_t depth_lequal = 1u | 3u << 1 | 1u << 4, depth_off = 0;
constexpr uint32_t opaque = 1u << 3, blend_alpha = 1u | 1u << 3 | 5u << 5 | 4u << 8;

} // namespace

// One frame of a GX stream on a 160 x 120 EFB: a perspective view of a vertex-colored quad; two triangles in the
// lighting channel's material color, one wound clockwise on screen (GX's front face) and one counter-clockwise,
// culled; a blended triangle over both; two triangles with their own matrices, transformed on the CPU; then an
// orthographic overlay without the depth test that a smaller scissor cuts down to the top right corner.
SCENE(gx_stream) {
    Stream s;
    // The EFB: the viewport of all 160 x 120 pixels with the full depth range, the matching scissor and offset,
    // the clear color and depth of the EFB copy, back faces culled.
    s.bp(0x59, (origin / 2) << 10 | origin / 2);
    scissor(s, 0, 0, 159, 119);
    s.xf(0x101A, {80.0f, -60.0f, 16777215.0f, origin + 80.0f, origin + 60.0f, 16777215.0f});
    s.bp(0x4F, 0xFF20).bp(0x50, 0x2030).bp(0x51, 0xFFFFFF);
    s.bp(0x00, 1u << 14);
    // C_MTXPerspective(60 degrees, 4:3, 0.1, 10).
    const float cot = 1.7320508f;
    s.xf(0x1020, {cot / (4.0f / 3.0f), 0.0f, cot, 0.0f, -0.1f / 9.9f, -1.0f / 9.9f});
    s.xf(0x1026, {0u});
    // Matrix 0 moves the scene 3 units away; matrix 3 tilts by 30 degrees and moves up and right.
    matrix(s, 0, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, -3});
    matrix(s, 3, {0.8660254f, -0.5f, 0, 1.2f, 0.5f, 0.8660254f, 0, 0.7f, 0, 0, 1, -3});
    s.xf(0x1018, {0u}).cp(0x30, 0);
    // Format 0: direct XYZ float positions and RGBA8 colors, lit by one channel that takes them from the vertex.
    s.cp(0x50, 1u << 9 | 1u << 13).cp(0x70, 1u | 4u << 1 | 1u << 13 | 5u << 14);
    s.xf(0x1009, {1u}).xf(0x100E, {1u}).xf(0x1010, {1u});
    s.bp(0x40, depth_lequal).bp(0x41, opaque);

    // The quad, its corners red, green, blue and yellow, wound clockwise on screen.
    s.draw(0x80, 4)
        .vertex(-1.5f, 1.0f, 0.0f, 0xFF0000FF)
        .vertex(1.5f, 1.0f, 0.0f, 0x00FF00FF)
        .vertex(1.5f, -1.0f, 0.0f, 0x0000FFFF)
        .vertex(-1.5f, -1.0f, 0.0f, 0xFFFF00FF);
    // Colors from the material register: white, with the vertices' black ignored. The left triangle faces the
    // camera; the right one is wound the other way and culled.
    s.xf(0x100C, {0xFFFFFFFFu}).xf(0x100E, {0u}).xf(0x1010, {0u});
    s.draw(0x90, 6)
        .vertex(-1.2f, -0.1f, 0.5f, 0x000000FF)
        .vertex(-0.4f, -0.9f, 0.5f, 0x000000FF)
        .vertex(-1.2f, -0.9f, 0.5f, 0x000000FF)
        .vertex(0.4f, -0.1f, 0.5f, 0x000000FF)
        .vertex(0.4f, -0.9f, 0.5f, 0x000000FF)
        .vertex(1.2f, -0.9f, 0.5f, 0x000000FF);
    // Half-transparent cyan over the quad and the white triangle, nearer still.
    s.xf(0x100E, {1u}).xf(0x1010, {1u}).bp(0x41, blend_alpha);
    s.draw(0x90, 3)
        .vertex(-1.4f, 0.2f, 1.0f, 0x00FFFF80)
        .vertex(-0.2f, -0.6f, 1.0f, 0x00FFFF80)
        .vertex(-1.4f, -0.6f, 1.0f, 0x00FFFF80);
    // Each vertex names its matrix: one black triangle through matrix 0, one white through matrix 3.
    s.bp(0x41, opaque).cp(0x50, 1u | 1u << 9 | 1u << 13);
    s.draw(0x90, 6)
        .vertex(0, -0.2f, 0.3f, 0.5f, 0x000000FF)
        .vertex(0, 0.2f, 0.3f, 0.5f, 0x000000FF)
        .vertex(0, 0.0f, 0.0f, 0.5f, 0x000000FF)
        .vertex(3, -0.3f, 0.2f, 0.5f, 0xFFFFFFFF)
        .vertex(3, 0.3f, 0.2f, 0.5f, 0xFFFFFFFF)
        .vertex(3, 0.0f, -0.3f, 0.5f, 0xFFFFFFFF);
    // The overlay: C_MTXOrtho(0, 120, 0, 160, 0, 1) and the identity matrix, so positions are EFB pixels. Its
    // magenta quad covers the right 60 x 40 pixels at the top; the scissor keeps the right 40 x 30.
    s.cp(0x50, 1u << 9 | 1u << 13);
    matrix(s, 6, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0});
    s.xf(0x1018, {6u}).cp(0x30, 6);
    s.xf(0x1020, {2.0f / 160.0f, -1.0f, -2.0f / 120.0f, 1.0f, -1.0f, -1.0f});
    s.xf(0x1026, {1u});
    scissor(s, 120, 0, 159, 29);
    s.bp(0x40, depth_off);
    s.draw(0x80, 4)
        .vertex(100.0f, 0.0f, -0.5f, 0xFF00FFFF)
        .vertex(160.0f, 0.0f, -0.5f, 0xFF00FFFF)
        .vertex(160.0f, 40.0f, -0.5f, 0xFF00FFFF)
        .vertex(100.0f, 40.0f, -0.5f, 0xFF00FFFF);

    sl_gxf* gxf = sl_gxf_create(nullptr);
    REQUIRE(gxf != nullptr);
    REQUIRE_EQ(sl_gxf_commands(gxf, s.bytes.data(), s.bytes.size(), nullptr), SL_GX_DL_OK);
    frame([gxf](sl_frame* f) { REQUIRE_EQ(sl_gxf_record(gxf, f), SL_OK); });
    sl_gxf_destroy(gxf);
}
