// SPDX-License-Identifier: GPL-3.0-or-later
// JUTResFont's glyphs as runs of core's views, frame meshes and draws (jsys/font.h), on J2D's object (j2d.hpp).
#include "j2d.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>

using sonar::jsys::GlyphVertex;
using sonar::jsys::max_vertices;

namespace {

constexpr uint32_t glyph_vertices = 4, glyph_indices = 6;
// A glyph's two triangles, 0-1-2 and 0-2-3.
constexpr uint16_t glyph_triangles[glyph_indices] = {0, 1, 2, 0, 2, 3};

// The page's format as its bits, as C can pass any value (j2d.cpp's known()), when it is one the font can draw: GX's
// formats less the palette ones, which JUTResFont loads no palette for. 0xFFFFFFFF otherwise.
uint32_t page_format(const sl_gx_texture& page) {
    uint32_t value = 0;
    static_assert(sizeof value == sizeof page.format, "a format is a uint32_t's size");
    std::memcpy(&value, &page.format, sizeof value);
    switch (value) {
    case SL_GX_TF_I4:
    case SL_GX_TF_I8:
    case SL_GX_TF_IA4:
    case SL_GX_TF_IA8:
    case SL_GX_TF_RGB565:
    case SL_GX_TF_RGB5A3:
    case SL_GX_TF_RGBA8:
    case SL_GX_TF_CMPR: return value;
    default: return 0xFFFFFFFFu;
    }
}

sl_combiner_unit unit(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
    return {a, b, c, d, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
}

} // namespace

sl_material sonar::jsys::make_font_material(sl_combiner_output output) {
    sl_combiner_desc c{};
    c.stage_count = 2;
    // Stage 0: the colors' lerp by the page's texel, with no channel.
    sl_combiner_stage& s0 = c.stages[0];
    s0.color = unit(SL_CC_C0, SL_CC_C1, SL_CC_TEXC, SL_CC_ZERO);
    s0.alpha = unit(SL_CA_A0, SL_CA_A1, SL_CA_TEXA, SL_CA_ZERO);
    s0.texture = 0;
    s0.texcoord = 0;
    s0.channel = SL_COLOR_ZERO;
    // Stage 1: times the vertex color, with no texture.
    sl_combiner_stage& s1 = c.stages[1];
    s1.color = unit(SL_CC_ZERO, SL_CC_CPREV, SL_CC_RASC, SL_CC_ZERO);
    s1.alpha = unit(SL_CA_ZERO, SL_CA_APREV, SL_CA_RASA, SL_CA_ZERO);
    s1.texture = SL_COMBINER_NO_TEXTURE;
    s1.channel = SL_COLOR0A0;
    for (sl_combiner_stage* s : {&s0, &s1}) {
        s->konst_color = SL_KCSEL_K0;
        s->konst_alpha = SL_KCSEL_1;
    }
    for (auto& table : c.swap)
        for (uint8_t i = 0; i < 4; ++i)
            table[i] = i;
    c.output = static_cast<uint8_t>(output);

    sl_material_desc d{};
    d.blend = SL_BLEND_CUSTOM;
    d.blend_equation = sl_blend_equation{SL_BLEND_FACTOR_SRC_ALPHA, SL_BLEND_FACTOR_INV_SRC_ALPHA, SL_BLEND_OP_ADD,
                                         SL_BLEND_FACTOR_SRC_ALPHA, SL_BLEND_FACTOR_INV_SRC_ALPHA, SL_BLEND_OP_ADD};
    d.cull = SL_CULL_NONE;
    d.flags = SL_MATERIAL_NO_DEPTH_TEST | SL_MATERIAL_NO_DEPTH_WRITE | SL_MATERIAL_UNLIT;
    d.combiner = &c;
    d.debug_name = "jsys font";
    return sl_material_create(&d);
}

sl_result sl_jsys_j2d::close_run() {
    if (!run.open)
        return SL_OK;
    run.open = false;
    const sl_result result = record_run();
    run.vertices.clear();
    run.indices.clear();
    if (result == SL_OK)
        ++stats.runs;
    else
        ++stats.refused;
    return result;
}

sl_result sl_jsys_j2d::record_run() {
    const sl_view_desc d = view(false);
    const sl_view v = sl_frame_view(run.frame, &d);
    if (v.id == 0)
        return SL_ERROR_BUSY;
    const sl_vertex_attribute attributes[3] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, offsetof(GlyphVertex, position)},
                                               {SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, offsetof(GlyphVertex, color)},
                                               {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, offsetof(GlyphVertex, texcoord)}};
    sl_mesh_desc m{};
    m.vertex_count = static_cast<uint32_t>(run.vertices.size());
    m.vertex_stride = sizeof(GlyphVertex);
    m.attributes = attributes;
    m.attribute_count = 3;
    m.index_count = static_cast<uint32_t>(run.indices.size());
    m.index_format = SL_INDEX_U16;
    m.primitive = SL_PRIMITIVE_TRIANGLES;
    m.vertices = run.vertices.begin();
    m.indices = run.indices.begin();
    m.debug_name = "jsys font";
    const sl_mesh mesh = sl_frame_mesh(run.frame, 0, &m);
    if (mesh.id == 0)
        return SL_ERROR_BUSY;
    sl_texture_binding binding{};
    binding.texture = run.texture;
    sl_gx_texmap sampling{};
    sampling.width = run.width;
    sampling.height = run.height;
    sampling.format = static_cast<uint8_t>(run.format);
    sampling.levels = 1;
    sampling.wrap_s = sampling.wrap_t = SL_GX_CLAMP;
    sampling.min_filter = sampling.mag_filter = SL_GX_LINEAR;
    sl_gx_sampler(&sampling, &binding.sampler);
    sl_combiner_params params{};
    for (int i = 0; i < 4; ++i) {
        params.registers[1][i] = colors[0][i];
        params.registers[2][i] = colors[1][i];
    }
    sl_draw_desc draw{};
    draw.mesh = mesh;
    draw.material = font;
    draw.color = sl_vec4{1.0f, 1.0f, 1.0f, 1.0f};
    draw.cls = SL_DRAW_CLASS_UNKNOWN;
    draw.flags = SL_DRAW_TEXT;
    draw.textures = &binding;
    draw.texture_count = 1;
    draw.combiner_params = &params;
    draw.anchor = SL_ANCHOR_CENTER;
    return sl_frame_draw(run.frame, v, &draw) == SL_OK ? SL_OK : SL_ERROR_BUSY;
}

void sl_jsys_font_colors(sl_jsys_j2d* j2d, const uint8_t black[4], const uint8_t white[4]) {
    if (!j2d || !black || !white)
        return;
    if (std::memcmp(j2d->colors[0], black, 4) == 0 && std::memcmp(j2d->colors[1], white, 4) == 0)
        return;
    j2d->close_run();
    std::memcpy(j2d->colors[0], black, 4);
    std::memcpy(j2d->colors[1], white, 4);
}

sl_result sl_jsys_font_glyph(sl_jsys_j2d* j2d, sl_frame* frame, const sl_mat34* position, const sl_gx_texture* page,
                             const sl_jsys_glyph_vertex corners[4]) {
    if (!j2d || !frame || !position || !page || !corners)
        return SL_ERROR_INVALID_ARGUMENT;
    const uint32_t format = page_format(*page);
    if (format == 0xFFFFFFFFu || !page->data)
        return SL_ERROR_INVALID_ARGUMENT;
    const size_t bytes = sl_gx_texture_size(static_cast<sl_gx_texture_format>(format), page->width, page->height);
    if (bytes == 0 || page->size < bytes)
        return SL_ERROR_INVALID_ARGUMENT;
    if (!j2d->drawable()) {
        ++j2d->stats.empty;
        return SL_OK;
    }
    sl_jsys_j2d::Run& run = j2d->run;
    const bool same = run.open && run.frame == frame && run.data == page->data && run.format == format &&
                      run.width == page->width && run.height == page->height &&
                      run.vertices.size() + glyph_vertices <= max_vertices;
    if (!same) {
        j2d->close_run();
        // The page's native texture, found by its content: a level of its texels alone.
        sl_gx_texture level{};
        level.format = static_cast<sl_gx_texture_format>(format);
        level.width = page->width;
        level.height = page->height;
        level.data = page->data;
        level.size = bytes;
        const sl_texture texture = sl_gx_texture_cache_get(j2d->pages, &level, 1);
        if (texture.id == 0) {
            ++j2d->stats.refused;
            return SL_ERROR_BUSY;
        }
        run.frame = frame;
        run.data = page->data;
        run.format = format;
        run.width = page->width;
        run.height = page->height;
        run.texture = texture;
        run.open = true;
    }
    if (!run.vertices.reserve(run.vertices.size() + glyph_vertices) ||
        !run.indices.reserve(run.indices.size() + glyph_indices)) {
        // A run left empty is not one.
        run.open = run.open && run.vertices.size() != 0;
        return SL_ERROR_OUT_OF_MEMORY;
    }
    const uint16_t base = static_cast<uint16_t>(run.vertices.size());
    for (uint32_t i = 0; i < glyph_vertices; ++i) {
        const sl_jsys_glyph_vertex& c = corners[i];
        GlyphVertex v{};
        sonar::jsys::transform_point(*position, c.x, c.y, c.z, v.position);
        std::memcpy(v.color, c.color, sizeof v.color);
        v.texcoord[0] = c.s;
        v.texcoord[1] = c.t;
        (void)run.vertices.push_back(v);
    }
    for (const uint16_t i : glyph_triangles)
        (void)run.indices.push_back(static_cast<uint16_t>(base + i));
    ++j2d->stats.glyphs;
    return SL_OK;
}

sl_result sl_jsys_j2d_flush(sl_jsys_j2d* j2d) { return j2d ? j2d->close_run() : SL_ERROR_INVALID_ARGUMENT; }

void sl_jsys_j2d_end_frame(sl_jsys_j2d* j2d) {
    if (!j2d)
        return;
    j2d->close_run();
    sl_gx_texture_cache_frame(j2d->pages);
}
