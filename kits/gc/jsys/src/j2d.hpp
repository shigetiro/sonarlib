// SPDX-License-Identifier: GPL-3.0-or-later
// The kit's object (jsys/j2d.h, jsys/font.h), shared by J2D's draws (j2d.cpp) and the font's glyphs (font.cpp): the
// current port, J2D's two materials, and the font's material, page cache, colors and open run.
#ifndef SONAR_KITS_JSYS_J2D_HPP
#define SONAR_KITS_JSYS_J2D_HPP

#include <sonar/fmt/gx/texture_cache.h>
#include <sonar/kit/jsys/font.h>
#include <sonar/kit/jsys/j2d.h>

#include <sonar/base/vector.hpp>

#include <cstdint>

namespace sonar::jsys {

// A J2D frame mesh's vertex: the position through J2D's position matrix, and the color.
struct Vertex {
    float position[3];
    uint8_t color[4];
};
static_assert(sizeof(Vertex) == 16, "a J2D vertex is 16 bytes");

// A glyph's frame mesh vertex: the position through the position matrix, the color and the page's coordinates.
struct GlyphVertex {
    float position[3];
    uint8_t color[4];
    float texcoord[2];
};
static_assert(sizeof(GlyphVertex) == 24, "a glyph vertex is 24 bytes");

// The most vertices one draw takes: a strip's lines, or a run's glyphs at four each, indexed in 16 bits.
constexpr uint32_t max_vertices = 65536;

// m times (x, y, z, 1).
inline void transform_point(const sl_mat34& m, float x, float y, float z, float out[3]) {
    for (int r = 0; r < 3; ++r)
        out[r] = m.m[r][0] * x + m.m[r][1] * y + m.m[r][2] * z + m.m[r][3];
}

// The font's material at `output` (font.cpp): setGX(color0, color1)'s two stages.
sl_material make_font_material(sl_combiner_output output);

} // namespace sonar::jsys

struct sl_jsys_j2d {
    uint32_t frame_width = 0, frame_height = 0;
    sl_material opaque{}, blend{};
    // The current port: setPort's viewport and scissor, and the ortho's projection once one with area is set.
    sl_viewport viewport{};
    sl_rect scissor{};
    sl_mat44 projection{};
    bool ortho = false;
    sl_jsys_j2d_stats stats{};
    sonar::Vector<sonar::jsys::Vertex> lines; // a strip's vertices, two a line

    // The font: its material, the native textures of its pages, its two colors (sl_jsys_font_colors) and the open
    // run, the glyphs of one frame on one page under the current port and colors, recorded when it closes.
    sl_material font{};
    sl_gx_texture_cache* pages = nullptr;
    uint8_t colors[2][4] = {{0, 0, 0, 0}, {255, 255, 255, 255}};
    struct Run {
        bool open = false;
        sl_frame* frame = nullptr;
        const void* data = nullptr; // the page, by its texels, format and size
        uint32_t format = 0, width = 0, height = 0;
        sl_texture texture{};
        sonar::Vector<sonar::jsys::GlyphVertex> vertices;
        sonar::Vector<uint16_t> indices;
    } run;

    // Whether the port draws: a viewport and scissor of area, and a projection.
    bool drawable() const {
        return ortho && viewport.width > 0.0f && viewport.height > 0.0f && scissor.width != 0 && scissor.height != 0;
    }
    // The port's view: the game's 2D, centered, or a fill's, stretched.
    sl_view_desc view(bool stretch) const;
    // The fill rule (j2d.h).
    bool fills_frame(const sl_view_desc& d, const sl_mat34& m, const sl_jsys_j2d_vertex* corners) const;
    // A view, then a frame mesh of `count` vertices of `primitive`, drawn in the blend's material.
    sl_result record(sl_frame* frame, const sl_view_desc& d, const sonar::jsys::Vertex* vertices, uint32_t count,
                     sl_primitive primitive, sl_jsys_j2d_blend b);
    // Records the open run into its frame under the current port and colors, which are the run's, and closes it:
    // SL_OK, counted in runs, or SL_ERROR_BUSY, counted in refused, when core refuses its view, mesh or draw
    // (font.cpp). SL_OK when no run is open.
    sl_result close_run();
    // The open run's view, mesh and draw: SL_OK or SL_ERROR_BUSY.
    sl_result record_run();
};

#endif
