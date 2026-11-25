// SPDX-License-Identifier: GPL-3.0-or-later
// GX streams through the front end (gx_frontend.h) on the GPU sink. Each stream sets up GX itself
// from every register 0, as a game does after GXInit: the EFB's viewport, scissor and offset, the projection, the
// matrices in XF memory, the vertex format and the pixel state, so the scene checks what the front end makes of
// GX's numbers as well as what the sink draws.
#include <sonar/dev/gx_frontend.h>

#include "scene.hpp"

#include <bit>
#include <cmath>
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
    // A vertex of format 0 with texture coordinates 0 after its color, as ST floats.
    Stream& vertex(float x, float y, float z, uint32_t rgba, float s, float t) {
        return vertex(x, y, z, rgba).f32(s).f32(t);
    }
};

// The EFB's top-left corner, in the coordinates the scissor and viewport registers use: GX adds 342 to both so
// that guard-band pixels stay positive, and the scissor offset takes it back off.
constexpr uint32_t origin = 342;

// The TEV state GXInit sets that zeroed registers lack: the swap tables RGBA, RRRA, GGGA and BBBA, each table's red
// and green in one konst selection register and its blue and alpha in the next, and an alpha compare of ALWAYS and
// ALWAYS.
Stream& tev_defaults(Stream& s) {
    for (uint32_t t = 0; t < 4; ++t) {
        const uint32_t r = t ? t - 1 : 0, g = t ? t - 1 : 1, b = t ? t - 1 : 2;
        s.bp(0xF6 + 2 * t, r | g << 2).bp(0xF7 + 2 * t, b | 3u << 2);
    }
    constexpr uint32_t always = SL_GX_ALWAYS;
    return s.bp(0xF3, always << 16 | always << 19);
}

// A scissor of EFB pixels x0 to x1 and y0 to y1, inclusive.
Stream& scissor(Stream& s, uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1) {
    return s.bp(0x20, (origin + x0) << 12 | (origin + y0)).bp(0x21, (origin + x1) << 12 | (origin + y1));
}

// A position matrix: rows of x, y and z, each its translation last.
Stream& matrix(Stream& s, uint32_t index, std::initializer_list<float> rows) { return s.xf(index * 4, rows); }

// GXSetZMode(enable, LEQUAL, write) and GXSetBlendMode, with color writes on.
constexpr uint32_t depth_lequal = 1u | 3u << 1 | 1u << 4, depth_off = 0;
constexpr uint32_t opaque = 1u << 3, blend_alpha = 1u | 1u << 3 | 5u << 5 | 4u << 8;

// TEV stage 0's combiners as GXSetTevOp sets them: the texture's color or alpha times the rasterized one, the
// texture's alone, or the rasterized one alone.
constexpr uint32_t color_modulate = 15u | 10u << 4 | 8u << 8 | 15u << 12,
                   color_replace = 8u | 15u << 4 | 15u << 8 | 15u << 12,
                   color_pass = 10u | 15u << 4 | 15u << 8 | 15u << 12;
constexpr uint32_t alpha_modulate = 7u << 4 | 5u << 7 | 4u << 10 | 7u << 13,
                   alpha_replace = 4u << 4 | 7u << 7 | 7u << 10 | 7u << 13,
                   alpha_pass = 5u << 4 | 7u << 7 | 7u << 10 | 7u << 13;

// Texture map 0 with nearest filters: its wrap modes (0 clamps, 1 repeats, 2 mirrors), size, format and address,
// and coordinates 0's scale set to its size, as GX sets it for the coordinates a stage samples it at.
Stream& texmap(Stream& s, uint32_t wrap_s, uint32_t wrap_t, uint32_t w, uint32_t h, sl_gx_texture_format format,
               uint32_t address) {
    return s.bp(0x80, wrap_s | wrap_t << 2)
        .bp(0x88, (w - 1) | (h - 1) << 10 | static_cast<uint32_t>(format) << 20)
        .bp(0x94, address >> 5)
        .bp(0x30, w - 1)
        .bp(0x31, h - 1);
}

// GameCube memory from base, a physical address as texture map registers hold them, for a stream's textures, each at a
// 32-byte boundary.
struct Memory {
    static constexpr uint32_t base = 0x00100000;
    std::vector<uint8_t> bytes;

    static const void* read(void* user, uint32_t address, size_t size) {
        const std::vector<uint8_t>& b = static_cast<Memory*>(user)->bytes;
        return address >= base && address - base + size <= b.size() ? b.data() + (address - base) : nullptr;
    }
    // Appends texels and returns their address; 16-bit ones big-endian.
    uint32_t add16(std::initializer_list<uint16_t> texels) {
        const uint32_t address = start();
        for (uint16_t t : texels) {
            bytes.push_back(static_cast<uint8_t>(t >> 8));
            bytes.push_back(static_cast<uint8_t>(t));
        }
        return address;
    }
    uint32_t add16(const std::vector<uint16_t>& texels) {
        const uint32_t address = start();
        for (uint16_t t : texels) {
            bytes.push_back(static_cast<uint8_t>(t >> 8));
            bytes.push_back(static_cast<uint8_t>(t));
        }
        return address;
    }
    uint32_t add8(const std::vector<uint8_t>& texels) {
        const uint32_t address = start();
        bytes.insert(bytes.end(), texels.begin(), texels.end());
        return address;
    }
    uint32_t add8(std::initializer_list<uint8_t> texels) {
        const uint32_t address = start();
        bytes.insert(bytes.end(), texels);
        return address;
    }
    uint32_t start() {
        bytes.resize((bytes.size() + 31) / 32 * 32);
        return base + static_cast<uint32_t>(bytes.size());
    }
};

// Loads count palette entries from address into TMEM at unit (512 bytes each), count a multiple of 16, and points
// texture map 0's palette at them in a palette format.
Stream& palette(Stream& s, uint32_t address, uint32_t count, uint32_t unit, sl_gx_tlut_format format) {
    return s.bp(0x64, address >> 5)
        .bp(0x65, unit | count / 16 << 10)
        .bp(0x98, unit | static_cast<uint32_t>(format) << 10);
}

// The EFB as gx_stream sets it up, with its overlay's orthographic projection and the identity at matrix 6, so
// positions are EFB pixels, and GXInit's TEV defaults.
void overlay_efb(Stream& s) {
    s.bp(0x59, (origin / 2) << 10 | origin / 2);
    scissor(s, 0, 0, 159, 119);
    s.xf(0x101A, {80.0f, -60.0f, 16777215.0f, origin + 80.0f, origin + 60.0f, 16777215.0f});
    s.bp(0x4F, 0xFF20).bp(0x50, 0x2030).bp(0x51, 0xFFFFFF);
    s.xf(0x1020, {2.0f / 160.0f, -1.0f, -2.0f / 120.0f, 1.0f, -1.0f, -1.0f});
    s.xf(0x1026, {1u});
    matrix(s, 6, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0});
    tev_defaults(s);
}

// overlay_efb's EFB for draws whose first TEV stage samples texture map 0 at ST coordinates from each vertex.
void textured_efb(Stream& s) {
    overlay_efb(s);
    // Format 0: direct XYZ float positions, RGBA8 colors and ST float coordinates, the colors from the vertex.
    // Coordinates 0 come from TEX0 through the identity texture matrix at XF memory 120.
    s.cp(0x50, 1u << 9 | 1u << 13).cp(0x60, 1u);
    s.cp(0x70, 1u | 4u << 1 | 1u << 13 | 5u << 14 | 1u << 21 | 4u << 22);
    s.xf(0x1009, {1u}).xf(0x100E, {1u}).xf(0x1010, {1u});
    matrix(s, 30, {1, 0, 0, 0, 0, 1, 0, 0});
    s.xf(0x1018, {6u | 30u << 6}).cp(0x30, 6u | 30u << 6);
    s.xf(0x103F, {1u}).xf(0x1040, {static_cast<uint32_t>(SL_GX_ROW_TEX0) << 7});
    // One generator and one stage, back faces culled; stage 0 reads map 0 at coordinates 0.
    s.bp(0x00, 1u | 1u << 14).bp(0x28, 1u << 6);
    s.bp(0x40, depth_off).bp(0x41, opaque);
}

// Plays the stream through a front end reading memory, and records its frame.
void play(const Stream& s, Memory& memory) {
    sl_gxf_desc desc{};
    desc.user = &memory;
    desc.memory = &Memory::read;
    sl_gxf* gxf = sl_gxf_create(&desc);
    REQUIRE(gxf != nullptr);
    REQUIRE_EQ(sl_gxf_commands(gxf, s.bytes.data(), s.bytes.size(), nullptr), SL_GX_DL_OK);
    frame([gxf](sl_frame* f) { REQUIRE_EQ(sl_gxf_record(gxf, f), SL_OK); });
    sl_gxf_destroy(gxf);
}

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
    // One TEV stage, passing the rasterized color and alpha on.
    tev_defaults(s).bp(0xC0, color_pass).bp(0xC1, alpha_pass);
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

// Textures through the front end on the same EFB, its positions in pixels through gx_stream's overlay matrix and
// projection. Each samples nearest with texel edges between pixel centers: an 8 x 8 RGB565 checkerboard repeated
// twice each way, times white, over two quads, the lower reading a copy at another address that is the same
// texture; a 4 x 4 I8 ramp mirrored across and times orange; the ramp alone, repeated, in place of black vertex
// colors; and a 4 x 4 RGB5A3 texture, its right half partly transparent, clamped past its edges and blended over a
// vertex-colored quad drawn without the texture.
SCENE(gx_textures) {
    Memory memory;
    // The checkerboard's four 4 x 4 tiles, all alike; its squares are 2 texels wide.
    constexpr uint16_t b = 0x2A7F, o = 0xFC80;                                             // blue, orange
    const uint32_t checker = memory.add16({b, b, o, o, b, b, o, o, o, o, b, b, o, o, b, b, //
                                           b, b, o, o, b, b, o, o, o, o, b, b, o, o, b, b, //
                                           b, b, o, o, b, b, o, o, o, o, b, b, o, o, b, b, //
                                           b, b, o, o, b, b, o, o, o, o, b, b, o, o, b, b});
    const uint32_t copy = memory.add16({b, b, o, o, b, b, o, o, o, o, b, b, o, o, b, b, //
                                        b, b, o, o, b, b, o, o, o, o, b, b, o, o, b, b, //
                                        b, b, o, o, b, b, o, o, o, o, b, b, o, o, b, b, //
                                        b, b, o, o, b, b, o, o, o, o, b, b, o, o, b, b});
    // The ramp: an I8 tile is 8 x 4 texels, of which a texture 4 wide takes the left half.
    const uint32_t ramp = memory.add8({0x20, 0x60, 0xA0, 0xFF, 0, 0, 0, 0, //
                                       0x10, 0x40, 0x80, 0xC0, 0, 0, 0, 0, //
                                       0x20, 0x60, 0xA0, 0xFF, 0, 0, 0, 0, //
                                       0x10, 0x40, 0x80, 0xC0, 0, 0, 0, 0});
    // Opaque white and red (RGB555) on the left, green and blue at alpha 3 of 7 (RGB444) on the right.
    constexpr uint16_t w = 0xFFFF, r = 0xFC00, g = 0x30F0, u = 0x300F;
    const uint32_t glass = memory.add16({w, r, g, u, r, w, u, g, w, r, g, u, r, w, u, g});

    Stream s;
    textured_efb(s);

    // The checkerboard, 4 pixels a texel.
    s.bp(0xC0, color_modulate).bp(0xC1, alpha_replace);
    texmap(s, 1, 1, 8, 8, SL_GX_TF_RGB565, checker);
    s.draw(0x80, 4)
        .vertex(8, 8, 0, 0xFFFFFFFF, 0, 0)
        .vertex(72, 8, 0, 0xFFFFFFFF, 2, 0)
        .vertex(72, 40, 0, 0xFFFFFFFF, 2, 1)
        .vertex(8, 40, 0, 0xFFFFFFFF, 0, 1);
    texmap(s, 1, 1, 8, 8, SL_GX_TF_RGB565, copy);
    s.draw(0x80, 4)
        .vertex(8, 40, 0, 0xFFFFFFFF, 0, 1)
        .vertex(72, 40, 0, 0xFFFFFFFF, 2, 1)
        .vertex(72, 72, 0, 0xFFFFFFFF, 2, 2)
        .vertex(8, 72, 0, 0xFFFFFFFF, 0, 2);
    // The ramp mirrored across and clamped down, 8 pixels a texel.
    s.bp(0xC1, alpha_modulate);
    texmap(s, 2, 0, 4, 4, SL_GX_TF_I8, ramp);
    s.draw(0x80, 4)
        .vertex(88, 8, 0, 0xFFA040FF, 0, 0)
        .vertex(152, 8, 0, 0xFFA040FF, 2, 0)
        .vertex(152, 40, 0, 0xFFA040FF, 2, 1)
        .vertex(88, 40, 0, 0xFFA040FF, 0, 1);
    // The ramp alone, repeated, 4 pixels a texel.
    s.bp(0xC0, color_replace).bp(0xC1, alpha_replace);
    texmap(s, 1, 1, 4, 4, SL_GX_TF_I8, ramp);
    s.draw(0x80, 4)
        .vertex(8, 80, 0, 0x000000FF, 0, 0)
        .vertex(72, 80, 0, 0x000000FF, 4, 0)
        .vertex(72, 112, 0, 0x000000FF, 4, 2)
        .vertex(8, 112, 0, 0x000000FF, 0, 2);
    // The vertex-colored quad, then the RGB5A3 texture over it from -0.5 to 1.5: 6 pixels a texel, its edge texels
    // stretched 12 pixels further on each side.
    s.bp(0x28, 0).bp(0xC0, color_pass).bp(0xC1, alpha_pass);
    s.draw(0x80, 4)
        .vertex(88, 48, 0, 0xFF0000FF, 0, 0)
        .vertex(152, 48, 0, 0x00FF00FF, 0, 0)
        .vertex(152, 112, 0, 0x0000FFFF, 0, 0)
        .vertex(88, 112, 0, 0xFFFF00FF, 0, 0);
    s.bp(0x28, 1u << 6).bp(0xC0, color_modulate).bp(0xC1, alpha_modulate).bp(0x41, blend_alpha);
    texmap(s, 0, 0, 4, 4, SL_GX_TF_RGB5A3, glass);
    s.draw(0x80, 4)
        .vertex(96, 56, 0, 0xFFFFFFFF, -0.5f, -0.5f)
        .vertex(144, 56, 0, 0xFFFFFFFF, 1.5f, -0.5f)
        .vertex(144, 104, 0, 0xFFFFFFFF, 1.5f, 1.5f)
        .vertex(96, 104, 0, 0xFFFFFFFF, -0.5f, 1.5f);

    play(s, memory);
}

// What TEV stage 0's combiners take of an IA8 texture, its intensity rising to the right and its alpha downwards, 8
// pixels a texel, against orange vertices at alpha 0x80; written opaque to an RGBA6 target, which keeps the alpha
// too, every channel in 6 bits. Top left, both of the texture's channels. Top right, its color and
// the vertex's alpha. Bottom left, the vertex's color and the texture's alpha. Bottom right, the texture's alpha as
// color, times the vertex's color, and the vertex's alpha.
SCENE(gx_texture_channels) {
    Memory memory;
    // One 4 x 4 tile of alpha and intensity pairs.
    const uint32_t ramp = memory.add16({0x1010, 0x1060, 0x10B0, 0x10FF, //
                                        0x6010, 0x6060, 0x60B0, 0x60FF, //
                                        0xB010, 0xB060, 0xB0B0, 0xB0FF, //
                                        0xFF10, 0xFF60, 0xFFB0, 0xFFFF});
    constexpr uint32_t color_texa = 15u | 10u << 4 | 9u << 8 | 15u << 12; // the texture's alpha times the vertex's

    Stream s;
    textured_efb(s);
    s.bp(0x43, SL_GX_PF_RGBA6_Z24).bp(0x41, opaque | 1u << 4); // alpha written
    texmap(s, 0, 0, 4, 4, SL_GX_TF_IA8, ramp);
    const auto quad = [&s](float x, float y, uint32_t color, uint32_t alpha) {
        s.bp(0xC0, color).bp(0xC1, alpha);
        s.draw(0x80, 4)
            .vertex(x, y, 0, 0xFFA04080, 0, 0)
            .vertex(x + 32, y, 0, 0xFFA04080, 1, 0)
            .vertex(x + 32, y + 32, 0, 0xFFA04080, 1, 1)
            .vertex(x, y + 32, 0, 0xFFA04080, 0, 1);
    };
    quad(32, 16, color_modulate, alpha_replace);
    quad(96, 16, color_modulate, alpha_pass);
    quad(32, 72, color_pass, alpha_replace);
    quad(96, 72, color_texa, alpha_pass);
    play(s, memory);
}

// Vertex lighting through the front end on overlay_efb's EFB, in pixels: a white hemisphere of rings facing the
// viewer, lit by a distant warm light up and to the left over a dark blue ambient color, its diffuse function
// clamped; and a grey plane under a white spotlight 40 pixels above its middle with a 30 degree cutoff, which
// lights a disc of it. Lighting is per vertex, so the light is interpolated across each triangle.
SCENE(gx_lighting) {
    Stream s;
    overlay_efb(s);
    // Format 0: direct XYZ float positions and normals, and RGBA8 colors, through matrix 6 and its normal matrix.
    s.cp(0x50, 1u << 9 | 1u << 11 | 1u << 13);
    s.cp(0x70, 1u | 4u << 1 | 4u << 10 | 1u << 13 | 5u << 14);
    s.xf(0x412, {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f});
    s.xf(0x1018, {6u}).cp(0x30, 6u);
    s.bp(0x00, 1u << 4).bp(0x40, depth_off).bp(0x41, opaque);
    s.bp(0xC0, color_pass).bp(0xC1, alpha_pass);
    // One channel: COLOR0 the vertex's color lit over the ambient register's, ALPHA0 the vertex's.
    s.xf(0x1009, {1u}).xf(0x100A, {0x202040FFu}).xf(0x1010, {1u});
    // Light 0: warm white, far up and to the left in front. Light 1: white, pointing down at the plane, its
    // angle attenuation as GXInitLightSpot(30, GX_SP_COS) sets it and no distance attenuation.
    s.xf(0x603, {0xFFE0C0FFu});
    s.xf(0x60A, {40.0f - 10000.0f, 60.0f - 10000.0f, 14000.0f});
    const float cutoff = 0.8660254f;
    s.xf(0x613, {0xFFFFFFFFu});
    s.xf(0x614, {-cutoff / (1.0f - cutoff), 1.0f / (1.0f - cutoff), 0.0f, 1.0f, 0.0f, 0.0f, 120.0f, 60.0f, 40.0f, 0.0f,
                 0.0f, 1.0f});

    const auto vertex = [&s](float x, float y, float nx, float ny, float nz, uint32_t rgba) {
        s.f32(x).f32(y).f32(0.0f).f32(nx).f32(ny).f32(nz).u32(rgba);
    };
    // The hemisphere: 8 rings of 24 quads around (40, 60), radius 32, each vertex's normal the sphere's there.
    // Light 0, NONE attenuation, CLAMP diffuse.
    s.xf(0x100E, {1u | 1u << 1 | 1u << 2 | 2u << 7});
    constexpr uint32_t rings = 8, segments = 24;
    constexpr float radius = 32.0f, pi = 3.14159265f;
    s.draw(0x80, rings * segments * 4);
    for (uint32_t ring = 0; ring < rings; ++ring)
        for (uint32_t segment = 0; segment < segments; ++segment) {
            const uint32_t corners[4][2] = {
                {ring, segment}, {ring, segment + 1}, {ring + 1, segment + 1}, {ring + 1, segment}};
            for (const auto& c : corners) {
                const float polar = static_cast<float>(c[0]) * (pi / 2.0f) / rings;
                const float around = static_cast<float>(c[1]) * 2.0f * pi / segments;
                const float nx = std::sin(polar) * std::cos(around), ny = std::sin(polar) * std::sin(around);
                vertex(40.0f + radius * nx, 60.0f + radius * ny, nx, ny, std::cos(polar), 0xFFFFFFFF);
            }
        }
    // The plane: a 12 x 12 grid of 6 pixel quads from (84, 24), facing the viewer. Light 1, SPOT attenuation.
    s.xf(0x100E, {1u | 1u << 1 | 1u << 3 | 2u << 7 | 3u << 9});
    constexpr uint32_t cells = 12;
    s.draw(0x80, cells * cells * 4);
    for (uint32_t y = 0; y < cells; ++y)
        for (uint32_t x = 0; x < cells; ++x) {
            const uint32_t corners[4][2] = {{x, y}, {x + 1, y}, {x + 1, y + 1}, {x, y + 1}};
            for (const auto& c : corners)
                vertex(84.0f + 6.0f * static_cast<float>(c[0]), 24.0f + 6.0f * static_cast<float>(c[1]), 0.0f, 0.0f,
                       1.0f, 0xC0C0C0FF);
        }

    Memory memory;
    play(s, memory);
}

// EFB copies through the front end. Four 16-pixel quadrants from (8, 8), in 200, 100, 50, green, blue and white,
// copied as GXCopyTex copies them with GXSetCopyFilter's default filter: as RGB565, then halved as RGBA8, then as
// I8's intensity, then as RGBA8 again with a clear. The copies draw from their addresses after them, in a view of
// their own: RGB565 at 1:1 from (56, 8), 200, 100, 50 kept to 206, 101, 49; the half copy magnified 2 times from
// (104, 8); the intensity copy from (8, 64), Y of 123, 144, 41 and 235 in color, the RGB8 EFB keeping no alpha; and the
// last from (56, 64), the quadrants as drawn. Their source then shows the clear color, 32, 32, 48.
SCENE(gx_copies) {
    Memory memory;
    Stream s;
    textured_efb(s);
    s.bp(0x53, 21u << 12 | 22u << 18).bp(0x54, 21u); // 0, 0, 21, 22, 21, 0, 0

    s.bp(0x28, 0).bp(0xC0, color_pass).bp(0xC1, alpha_pass);
    const auto square = [&](float x, float y, float w, uint32_t rgba) {
        s.draw(0x80, 4)
            .vertex(x, y, 0, rgba, 0, 0)
            .vertex(x + w, y, 0, rgba, 0, 0)
            .vertex(x + w, y + w, 0, rgba, 0, 0)
            .vertex(x, y + w, 0, rgba, 0, 0);
    };
    square(8, 8, 16, 0xC86432FF);
    square(24, 8, 16, 0x00FF00FF);
    square(8, 24, 16, 0x0000FFFF);
    square(24, 24, 16, 0xFFFFFFFF);

    // The copy registers as GXCopyTex writes them: the source's corner and size less one, the address in 32-byte
    // units, a stride and the trigger. Format bits 8 are RGB565, 12 RGBA8 and 1 R8.
    const auto copy = [&](uint32_t address, uint32_t trigger) {
        s.bp(0x49, 8u << 10 | 8u).bp(0x4A, 31u << 10 | 31u).bp(0x4B, address >> 5).bp(0x4D, 8u).bp(0x52, trigger);
    };
    constexpr uint32_t rgb565 = 0x00200000, half = 0x00210000, intensity = 0x00220000, cleared = 0x00230000;
    copy(rgb565, 8u << 3);
    copy(half, 12u << 3 | 1u << 9);
    copy(intensity, 1u << 3 | 1u << 15 | 1u << 16);
    copy(cleared, 12u << 3 | 1u << 11);

    s.bp(0x28, 1u << 6).bp(0xC0, color_replace).bp(0xC1, alpha_replace);
    const auto copied = [&](float x, float y, uint32_t w, sl_gx_texture_format format, uint32_t address) {
        texmap(s, 0, 0, w, w, format, address);
        s.draw(0x80, 4)
            .vertex(x, y, 0, 0xFFFFFFFF, 0, 0)
            .vertex(x + 32, y, 0, 0xFFFFFFFF, 1, 0)
            .vertex(x + 32, y + 32, 0, 0xFFFFFFFF, 1, 1)
            .vertex(x, y + 32, 0, 0xFFFFFFFF, 0, 1);
    };
    copied(56, 8, 32, SL_GX_TF_RGB565, rgb565);
    copied(104, 8, 16, SL_GX_TF_RGBA8, half);
    copied(8, 64, 32, SL_GX_TF_I8, intensity);
    copied(56, 64, 32, SL_GX_TF_RGBA8, cleared);
    play(s, memory);
}

SCENE_SCALED(gx_copies, 2)

// The texture formats gx_textures and gx_texture_channels leave out, and the palette formats, through the front end:
// each texture across a 32-pixel square over the clear color, 32, 32, 48, sampled nearest with texel edges between
// pixel centers, its color and alpha replacing the vertex's. Top row: I4, its 8 x 8 intensities (2x + y) mod 16,
// drawn opaque; then blended by their alpha, IA4's 8 x 4, alpha 2x + 1 and intensity 15 - 5y in 4 bits; RGBA8's 4 x
// 4, red 80x, green 80y, blue 200 and alpha 255 - 60y; and CMPR's four blocks: red and blue alternating, green and
// transparent, white over black, and blue, yellow and transparent. Its blocks keep to their colors at the ends and
// to the transparent texel of a block of two equal colors, as BC1 decodes the averaged texels a GPU's own way.
// Bottom row: CI4 through 16 RGB565 entries, red 2i, green 63 - 4i and blue 16, drawn opaque; then blended, CI8's
// indices 0x80 and up through IA8 entries, alpha 255 or 100 and intensity 8 per entry; CI14X2's 4 x 4 through
// RGB5A3, its top two index bits ignored, entries 0x100 and up opaque red 8x and green 31, entries 0 to 3 white at
// alpha 3 of 7; and CI4's indices again through another palette, IA8 white at alpha 255 - 16i, which is a texture
// of its own.
SCENE(gx_texture_formats) {
    Memory memory;
    std::vector<uint8_t> i4(32);
    for (uint32_t y = 0; y < 8; ++y)
        for (uint32_t x = 0; x < 8; x += 2)
            i4[y * 4 + x / 2] = static_cast<uint8_t>(((2 * x + y) % 16) << 4 | (2 * (x + 1) + y) % 16);
    const uint32_t intensity4 = memory.add8(i4);
    std::vector<uint8_t> ia4(32);
    for (uint32_t y = 0; y < 4; ++y)
        for (uint32_t x = 0; x < 8; ++x)
            ia4[y * 8 + x] = static_cast<uint8_t>((2 * x + 1) << 4 | (15 - 5 * y));
    const uint32_t intensity_alpha4 = memory.add8(ia4);
    std::vector<uint8_t> rgba8(64);
    for (uint32_t i = 0; i < 16; ++i) {
        const uint32_t x = i % 4, y = i / 4;
        rgba8[2 * i] = static_cast<uint8_t>(255 - 60 * y);
        rgba8[2 * i + 1] = static_cast<uint8_t>(80 * x);
        rgba8[32 + 2 * i] = static_cast<uint8_t>(80 * y);
        rgba8[32 + 2 * i + 1] = 200;
    }
    const uint32_t color8 = memory.add8(rgba8);
    // Each block: its two colors, big-endian, then a byte a row, the leftmost texel's index in the top bits.
    const uint32_t compressed = memory.add8({0xF8, 0x00, 0x00, 0x1F, 0x11, 0x44, 0x11, 0x44,   // red > blue
                                             0x07, 0xE0, 0x07, 0xE0, 0x0F, 0x0F, 0x0F, 0x0F,   // green = green
                                             0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x55, 0x55,   // white > black
                                             0x00, 0x1F, 0xFF, 0xE0, 0x1F, 0x1F, 0xFF, 0x00}); // blue < yellow
    std::vector<uint8_t> ci4(32);
    for (uint32_t y = 0; y < 8; ++y)
        for (uint32_t x = 0; x < 8; x += 2)
            ci4[y * 4 + x / 2] = static_cast<uint8_t>(((x + y) % 16) << 4 | (x + 1 + y) % 16);
    const uint32_t indices4 = memory.add8(ci4);
    std::vector<uint16_t> rgb565(16);
    for (uint32_t i = 0; i < 16; ++i)
        rgb565[i] = static_cast<uint16_t>((2 * i) << 11 | (63 - 4 * i) << 5 | 16);
    const uint32_t palette565 = memory.add16(rgb565);
    std::vector<uint8_t> ci8(32);
    for (uint32_t i = 0; i < 32; ++i)
        ci8[i] = static_cast<uint8_t>(0x80 + i);
    const uint32_t indices8 = memory.add8(ci8);
    std::vector<uint16_t> ia8(0xA0);
    for (uint32_t k = 0; k < 32; ++k)
        ia8[0x80 + k] = static_cast<uint16_t>((k % 8 < 4 ? 255u : 100u) << 8 | 8 * k);
    const uint32_t palette_ia8 = memory.add16(ia8);
    const uint32_t indices14 = memory.add16({0x0100, 0x0101, 0x0102, 0x0103, //
                                             0xC100, 0xC101, 0xC102, 0xC103, //
                                             0x0000, 0x0001, 0x0002, 0x0003, //
                                             0x4103, 0x8002, 0x4101, 0x8000});
    std::vector<uint16_t> rgb5a3(0x110);
    for (uint32_t x = 0; x < 4; ++x) {
        rgb5a3[0x100 + x] = static_cast<uint16_t>(0x8000u | (8 * x) << 10 | 31u << 5);
        rgb5a3[x] = static_cast<uint16_t>(3u << 12 | 0xFFFu);
    }
    const uint32_t palette5a3 = memory.add16(rgb5a3);
    std::vector<uint16_t> white(16);
    for (uint32_t i = 0; i < 16; ++i)
        white[i] = static_cast<uint16_t>((255 - 16 * i) << 8 | 255);
    const uint32_t palette_white = memory.add16(white);

    Stream s;
    textured_efb(s);
    s.bp(0xC0, color_replace).bp(0xC1, alpha_replace);
    const auto square = [&s](float x, float y, uint32_t blend) {
        s.bp(0x41, blend);
        s.draw(0x80, 4)
            .vertex(x, y, 0, 0xFFFFFFFF, 0, 0)
            .vertex(x + 32, y, 0, 0xFFFFFFFF, 1, 0)
            .vertex(x + 32, y + 32, 0, 0xFFFFFFFF, 1, 1)
            .vertex(x, y + 32, 0, 0xFFFFFFFF, 0, 1);
    };
    texmap(s, 0, 0, 8, 8, SL_GX_TF_I4, intensity4);
    square(8, 12, opaque);
    texmap(s, 0, 0, 8, 4, SL_GX_TF_IA4, intensity_alpha4);
    square(48, 12, blend_alpha);
    texmap(s, 0, 0, 4, 4, SL_GX_TF_RGBA8, color8);
    square(88, 12, blend_alpha);
    texmap(s, 0, 0, 8, 8, SL_GX_TF_CMPR, compressed);
    square(128, 12, blend_alpha);

    texmap(s, 0, 0, 8, 8, SL_GX_TF_CI4, indices4);
    palette(s, palette565, 16, 0x300, SL_GX_TL_RGB565);
    square(8, 60, opaque);
    texmap(s, 0, 0, 8, 4, SL_GX_TF_CI8, indices8);
    palette(s, palette_ia8, 0xA0, 0x310, SL_GX_TL_IA8);
    square(48, 60, blend_alpha);
    texmap(s, 0, 0, 4, 4, SL_GX_TF_CI14X2, indices14);
    palette(s, palette5a3, 0x110, 0x320, SL_GX_TL_RGB5A3);
    square(88, 60, blend_alpha);
    texmap(s, 0, 0, 8, 8, SL_GX_TF_CI4, indices4);
    palette(s, palette_white, 16, 0x330, SL_GX_TL_IA8);
    square(128, 60, blend_alpha);

    play(s, memory);
}

// Lines and points through the front end, drawn as Dolphin expands them, on textured_efb's EFB with back faces
// culled, which leaves them alone. Lines 1, 2, 3 and 6 pixels wide across, and 1, 2 and 3 down; a strip 4 wide
// whose steep segments widen across and whose shallow one widens up and down, its corners red, green, blue and
// yellow; points 1, 2, 3, 4 and 8 pixels across. Then an 8 x 8 RGB565 texture of red, green, blue and white
// quarters on lines 8 wide and points 16 across: the lines' coordinates offset by one across their width, the
// points' by one, by a half from the texture's middle, and not at all for coordinates without the offset.
SCENE(gx_lines_and_points, 2, 0.01) {
    Memory memory;
    std::vector<uint16_t> quarters(64);
    const uint16_t colors[4] = {0xF800, 0x07E0, 0x001F, 0xFFFF};
    for (uint32_t tile = 0; tile < 4; ++tile)
        for (uint32_t i = 0; i < 16; ++i)
            quarters[16 * tile + i] = colors[tile];
    const uint32_t texture = memory.add16(quarters);

    Stream s;
    textured_efb(s);
    s.bp(0xC0, color_pass).bp(0xC1, alpha_pass);
    // GXSetLineWidth and GXSetPointSize, in sixths of a pixel, with their coordinate offsets.
    const auto widths = [&s](uint32_t line, uint32_t point, sl_gx_tex_offset line_offset = SL_GX_TO_ZERO,
                             sl_gx_tex_offset point_offset = SL_GX_TO_ZERO) {
        s.bp(0x22,
             line | point << 8 | static_cast<uint32_t>(line_offset) << 16 | static_cast<uint32_t>(point_offset) << 19);
    };
    const auto line = [&s](float x0, float y0, float x1, float y1, uint32_t rgba) {
        s.draw(0xA8, 2).vertex(x0, y0, 0, rgba, 0, 0).vertex(x1, y1, 0, rgba, 0, 0);
    };
    const auto point = [&s](float x, float y, uint32_t rgba) { s.draw(0xB8, 1).vertex(x, y, 0, rgba, 0, 0); };

    widths(6, 6);
    line(8, 6.5f, 72, 6.5f, 0xFF4040FF);
    line(80.5f, 4, 80.5f, 40, 0xFF4040FF);
    point(10.5f, 52.5f, 0xFFFFFFFF);
    widths(12, 12);
    line(8, 12, 72, 12, 0x40FF40FF);
    line(86, 4, 86, 40, 0x40FF40FF);
    point(20, 52, 0xFFFFFFFF);
    widths(18, 18);
    line(8, 18.5f, 72, 18.5f, 0x4040FFFF);
    line(93.5f, 4, 93.5f, 40, 0x4040FFFF);
    point(30.5f, 52.5f, 0xFFFFFFFF);
    widths(36, 24);
    line(8, 28, 72, 28, 0xFFFF40FF);
    point(42, 52, 0xFFFF40FF);
    widths(24, 48);
    s.draw(0xB0, 4)
        .vertex(102, 8, 0, 0xFF0000FF, 0, 0)
        .vertex(120, 36, 0, 0x00FF00FF, 0, 0)
        .vertex(130, 8, 0, 0x0000FFFF, 0, 0)
        .vertex(156, 20, 0, 0xFFFF00FF, 0, 0);
    point(60, 52, 0x40FFFFFF);

    texmap(s, 1, 1, 8, 8, SL_GX_TF_RGB565, texture);
    s.bp(0x30, 7u | 1u << 18 | 1u << 19);
    s.bp(0xC0, color_replace).bp(0xC1, alpha_pass);
    // Across the width the offset runs s from 0 to 1, top to bottom or left to right; t runs along each line.
    widths(48, 96, SL_GX_TO_ONE, SL_GX_TO_ONE);
    s.draw(0xA8, 2).vertex(96, 64, 0, 0xFFFFFFFF, 0, 0).vertex(152, 64, 0, 0xFFFFFFFF, 0, 7);
    s.draw(0xA8, 2).vertex(124, 76, 0, 0xFFFFFFFF, 0, 0).vertex(124, 116, 0, 0xFFFFFFFF, 0, 5);
    s.draw(0xB8, 1).vertex(24, 80, 0, 0xFFFFFFFF, 0, 0);
    widths(48, 96, SL_GX_TO_ONE, SL_GX_TO_HALF);
    s.draw(0xB8, 1).vertex(48, 80, 0, 0xFFFFFFFF, 0.25f, 0.25f);
    s.bp(0x30, 7u);
    s.draw(0xB8, 1).vertex(72, 80, 0, 0xFFFFFFFF, 0.75f, 0.25f);
    s.draw(0xB8, 1).vertex(72, 104, 0, 0xFFFFFFFF, 0.25f, 0.75f);

    play(s, memory);
}

SCENE_SCALED(gx_lines_and_points, 2, 2, 0.01)
