// SPDX-License-Identifier: GPL-3.0-or-later
// JUTResFont's glyphs through the jsys kit (jsys/font.h) on the GPU sink, headless: a 32 x 32 I4 page of
// sixteen 8 x 8 cells, cell k holding level k, its glyphs drawn at 1:1 on a 64 x 64 frame under J2D's port, so each
// pixel center falls on a texel's center, and read back. Each expected pixel is worked by hand from setGX's two
// forms in JUTResFont.cpp (Animal Crossing's decompilation): stage 0 the lerp of color0 and color1 by the texel,
// stage 1 that times the vertex color, blended by its alpha over the clear. At RGBA6 a channel keeps its top 6 bits,
// those repeated below (render.h, sl_combiner_output). No GX front end draws here: it is no test's reference.
// Smoothed text (sl_render_set_smooth_text): at 1:1 the same pixels as unsmoothed, as the cubic meets each texel at
// its center; at twice the size each cell's middle the same, its edges other than unsmoothed. Needs a GPU.
#include <sonar/fmt/gx/texture.h>
#include <sonar/kit/jsys/font.h>
#include <sonar/kit/jsys/j2d.h>
#include <sonar/dev/render.h>
#include <sonar/render.h>
#include <sonar/sonar.h>

#include "sl_test.hpp"

#include <cstdint>
#include <cstdio>
#include <vector>

namespace {

constexpr uint32_t size = 64; // the frame, and the main target
constexpr uint32_t cell = 8;  // a glyph's cell, in texels and in pixels
constexpr uint32_t page_size = 32;

// The clear under the glyphs: an opaque color whose channels are exact in 8 and in 6 bits.
constexpr uint8_t clear[4] = {0x41, 0x82, 0xC3, 0xFF};

class Library {
  public:
    // specialized: each shader specialized and made before the draw that asks for it, as smoothed text needs.
    explicit Library(bool specialized = false) {
        sl_init_desc init{};
        init.app_name = "gpu-jsys-text-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        sl_render_desc desc{};
        desc.sink = SL_RENDER_SINK_GPU;
        desc.width = desc.height = size;
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
        if (specialized) {
            REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
            REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
        }
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

// The page: I4 in GX's tiles of 8 x 8 texels, 32 bytes each, row by row of tiles, so tile k is cell k, at column
// k % 4 and row k / 4. Each holds level k in every texel.
std::vector<uint8_t> make_page() {
    std::vector<uint8_t> texels(size_t{page_size} * page_size / 2);
    for (uint32_t k = 0; k < 16; ++k)
        for (uint32_t b = 0; b < 32; ++b)
            texels[size_t{k} * 32 + b] = static_cast<uint8_t>(k << 4 | k);
    return texels;
}

// A channel at the output: RGBA8's value, or RGBA6's top 6 bits with those repeated below.
uint8_t at(sl_combiner_output output, uint32_t value) {
    if (output == SL_COMBINER_OUTPUT_RGBA8)
        return static_cast<uint8_t>(value);
    const uint32_t six = value >> 2;
    return static_cast<uint8_t>(six << 2 | six >> 4);
}

// A glyph: cell k of the page at (x, y) to (x + 8 * scale, y + 8 * scale) in the frame, its four corners in the
// vertex color.
struct Glyph {
    uint32_t cell;
    uint32_t x, y;
    uint8_t color[4];
    uint32_t scale = 1;
};

// The kit's object at output, in a port of the whole 64 x 64 frame with the ortho of its box, as J2DOrthoGraph's.
class Text {
  public:
    explicit Text(sl_combiner_output output) : page_(make_page()) {
        const sl_jsys_j2d_desc desc{.frame_width = size, .frame_height = size, .output = output};
        j2d_ = sl_jsys_j2d_create(&desc);
        REQUIRE(j2d_ != nullptr);
        sl_jsys_j2d_set_bounds(j2d_, 0.0f, 0.0f, float{size}, float{size}, 0, 0, size, size);
        sl_jsys_j2d_set_ortho(j2d_, 0.0f, 0.0f, float{size}, float{size}, -1.0f, 1.0f);
    }
    ~Text() { sl_jsys_j2d_destroy(j2d_); }
    Text(const Text&) = delete;
    Text& operator=(const Text&) = delete;

    // Clears the frame, draws the glyphs in the font's two colors as one run, and reads the frame back.
    const std::vector<uint8_t>& draw(const uint8_t black[4], const uint8_t white[4], const std::vector<Glyph>& glyphs) {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        sl_view_desc vd{};
        vd.camera.view = sl_mat34_identity();
        vd.camera.projection = sl_mat44_identity();
        vd.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
        vd.clear_color = {clear[0] / 255.0f, clear[1] / 255.0f, clear[2] / 255.0f, clear[3] / 255.0f};
        vd.clear_depth = 1.0f;
        REQUIRE(sl_frame_view(frame, &vd).id != 0);
        sl_jsys_font_colors(j2d_, black, white);
        sl_gx_texture page{};
        page.format = SL_GX_TF_I4;
        page.width = page.height = page_size;
        page.data = page_.data();
        page.size = page_.size();
        const sl_mat34 identity = sl_mat34_identity();
        for (const Glyph& g : glyphs) {
            const float x0 = float(g.x), y0 = float(g.y), x1 = float(g.x + cell * g.scale),
                        y1 = float(g.y + cell * g.scale);
            const float s0 = float(g.cell % 4 * cell) / page_size, t0 = float(g.cell / 4 * cell) / page_size;
            const float s1 = s0 + float{cell} / page_size, t1 = t0 + float{cell} / page_size;
            // drawChar_scale's order: (min x, min y), (max x, min y), (max x, max y), (min x, max y).
            sl_jsys_glyph_vertex corners[4] = {{x0, y0, 0.0f, {}, s0, t0},
                                               {x1, y0, 0.0f, {}, s1, t0},
                                               {x1, y1, 0.0f, {}, s1, t1},
                                               {x0, y1, 0.0f, {}, s0, t1}};
            for (sl_jsys_glyph_vertex& c : corners)
                for (int i = 0; i < 4; ++i)
                    c.color[i] = g.color[i];
            REQUIRE_EQ(sl_jsys_font_glyph(j2d_, frame, &identity, &page, corners), SL_OK);
        }
        sl_jsys_j2d_end_frame(j2d_);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        sl_jsys_j2d_stats stats{};
        CHECK_EQ(sl_jsys_j2d_get_stats(j2d_, &stats), SL_OK);
        CHECK_EQ(stats.refused, 0u);
        CHECK_EQ(stats.empty, 0u);
        pixels_.assign(size_t{size} * size * 4, 0);
        REQUIRE_EQ(sl_render_read_pixels(pixels_.data(), pixels_.size(), 0), SL_OK);
        return pixels_;
    }

  private:
    sl_jsys_j2d* j2d_ = nullptr;
    std::vector<uint8_t> page_;
    std::vector<uint8_t> pixels_;
};

// The pixels of the 8 x 8 box at (x, y) that are not expected, the first of them reported under what.
uint32_t wrong_in(const char* what, const std::vector<uint8_t>& pixels, uint32_t x, uint32_t y,
                  const uint8_t expected[4]) {
    uint32_t wrong = 0;
    for (uint32_t py = y; py < y + cell; ++py)
        for (uint32_t px = x; px < x + cell; ++px) {
            const uint8_t* got = &pixels[(size_t{py} * size + px) * 4];
            bool same = true;
            for (int c = 0; c < 3; ++c)
                same = same && got[c] == expected[c];
            if (!same && wrong++ == 0)
                std::fprintf(stderr, "  %s: pixel (%u, %u) is %d %d %d, expected %d %d %d\n", what, px, py, got[0],
                             got[1], got[2], expected[0], expected[1], expected[2]);
        }
    return wrong;
}

constexpr sl_combiner_output outputs[2] = {SL_COMBINER_OUTPUT_RGBA8, SL_COMBINER_OUTPUT_RGBA6};

const char* name_of(sl_combiner_output output) { return output == SL_COMBINER_OUTPUT_RGBA8 ? "RGBA8" : "RGBA6"; }

} // namespace

TEST_CASE("gpu jsys text: setGX()'s colors give the vertex color under a texel of 15 and the clear under 0") {
    Library library;
    const uint8_t black[4] = {0, 0, 0, 0}, white[4] = {255, 255, 255, 255};
    const Glyph full{15, 8, 8, {200, 100, 50, 255}}, none{0, 24, 8, {200, 100, 50, 255}};
    for (const sl_combiner_output output : outputs) {
        Text text(output);
        const std::vector<uint8_t>& pixels = text.draw(black, white, {full, none});
        const uint8_t vertex[4] = {at(output, 200), at(output, 100), at(output, 50), 255};
        CHECK_EQ(wrong_in(name_of(output), pixels, full.x, full.y, vertex), 0u);
        // Alpha 0: the blend keeps the clear, which the main target holds as written.
        CHECK_EQ(wrong_in(name_of(output), pixels, none.x, none.y, clear), 0u);
        // Outside the glyphs, the clear.
        CHECK_EQ(wrong_in(name_of(output), pixels, 40, 40, clear), 0u);
    }
}

TEST_CASE("gpu jsys text: setGX(color0, color1) gives color0 under a texel of 0 and color1 under 15") {
    Library library;
    const uint8_t color0[4] = {10, 20, 30, 255}, color1[4] = {240, 200, 160, 255};
    const Glyph low{0, 8, 8, {255, 255, 255, 255}}, high{15, 24, 8, {255, 255, 255, 255}};
    for (const sl_combiner_output output : outputs) {
        Text text(output);
        const std::vector<uint8_t>& pixels = text.draw(color0, color1, {low, high});
        const uint8_t want0[4] = {at(output, 10), at(output, 20), at(output, 30), 255};
        const uint8_t want1[4] = {at(output, 240), at(output, 200), at(output, 160), 255};
        CHECK_EQ(wrong_in(name_of(output), pixels, low.x, low.y, want0), 0u);
        CHECK_EQ(wrong_in(name_of(output), pixels, high.x, high.y, want1), 0u);
    }
}

TEST_CASE("gpu jsys text: each glyph's pixels are its cell's level, times 17, under opaque black and white") {
    Library library;
    const uint8_t black[4] = {0, 0, 0, 255}, white[4] = {255, 255, 255, 255};
    std::vector<Glyph> glyphs;
    // The sixteen cells in a 4 x 4 grid from (16, 16), each at a place other than its place on the page.
    for (uint32_t k = 0; k < 16; ++k)
        glyphs.push_back(Glyph{15 - k, 16 + k % 4 * cell, 16 + k / 4 * cell, {255, 255, 255, 255}});
    for (const sl_combiner_output output : outputs) {
        Text text(output);
        const std::vector<uint8_t>& pixels = text.draw(black, white, glyphs);
        for (const Glyph& g : glyphs) {
            const uint8_t v = at(output, g.cell * 17);
            const uint8_t want[4] = {v, v, v, 255};
            char what[32];
            std::snprintf(what, sizeof what, "%s cell %u", name_of(output), g.cell);
            CHECK_EQ(wrong_in(what, pixels, g.x, g.y, want), 0u);
        }
    }
}

TEST_CASE("gpu jsys text: smoothed, at 1:1 the same pixels; at twice the size the same middles, other edges") {
    Library library(true);
    const uint8_t black[4] = {0, 0, 0, 255}, white[4] = {255, 255, 255, 255};
    // Cells 5, 10 and 15 at 1:1 in a row; then cells 5 and 10 at twice the size, beside each other below.
    const std::vector<Glyph> small = {
        {5, 8, 8, {255, 255, 255, 255}}, {10, 16, 8, {255, 255, 255, 255}}, {15, 24, 8, {255, 255, 255, 255}}};
    const std::vector<Glyph> large = {{5, 8, 24, {255, 255, 255, 255}, 2}, {10, 24, 24, {255, 255, 255, 255}, 2}};
    for (const sl_combiner_output output : outputs) {
        Text text(output);
        REQUIRE_EQ(sl_render_set_smooth_text(0), SL_OK);
        const std::vector<uint8_t> plain_small = text.draw(black, white, small);
        const std::vector<uint8_t> plain_large = text.draw(black, white, large);
        REQUIRE_EQ(sl_render_set_smooth_text(1), SL_OK);
        const std::vector<uint8_t> smooth_small = text.draw(black, white, small);
        const std::vector<uint8_t> smooth_large = text.draw(black, white, large);
        CHECK(smooth_small == plain_small);
        uint32_t edges = 0;
        for (const Glyph& g : large) {
            const uint8_t v = at(output, g.cell * 17);
            const uint8_t want[4] = {v, v, v, 255};
            char what[48];
            std::snprintf(what, sizeof what, "%s cell %u, smoothed", name_of(output), g.cell);
            // Pixels 3 to 12 of the 16 each way read only their own cell's texels by the cubic, as 1 to 14 do
            // bilinearly: the 8 by 8 boxes at 3 and at 5 cover them.
            for (const uint32_t o : {3u, 5u})
                for (const uint32_t q : {3u, 5u}) {
                    CHECK_EQ(wrong_in(what, smooth_large, g.x + o, g.y + q, want), 0u);
                    CHECK_EQ(wrong_in(what, plain_large, g.x + o, g.y + q, want), 0u);
                }
            for (uint32_t py = g.y; py < g.y + 2 * cell; ++py)
                for (uint32_t px = g.x; px < g.x + 2 * cell; ++px) {
                    const size_t i = (size_t{py} * size + px) * 4;
                    edges += plain_large[i] != smooth_large[i] ? 1u : 0u;
                }
        }
        std::printf("  %s: %u pixels of the large glyphs smoothed other than unsmoothed\n", name_of(output), edges);
        CHECK(edges > 0);
    }
}
