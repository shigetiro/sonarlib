// SPDX-License-Identifier: GPL-3.0-or-later
// emu64's materials (material.h): the state emu64_init leaves, the setters' dirty flags as emu64's dl_ handlers set
// them, dirty_check's texture block, colors, fog, combine mode, render state and lighting channels, texture_matrix
// and texture_gen, set_position's decal offset, and what fill_rectangle and draw_rectangle set before they draw, from
// src/static/libforest/emu64/emu64.c in the Animal Crossing decompilation (ac-decomp). GX's state is kept as a
// combiner description, a render state, combiner parameters and coordinate generators 0 and 1 (combine.hpp,
// render_mode.hpp); each draw's material is that state with its coordinate generators and lighting channels as core
// describes them, found in the material cache (render.h).
#include "material.h"

#include "combine.hpp"
#include "material.hpp"
#include "render_mode.hpp"
#include "texture.hpp"

#include <sonar/base/memory.hpp>

#include <cstdint>
#include <cstring>

namespace {

namespace emu64 = sonar::emu64;

// emu64's dirty flags, as dirty_check reads them: the fill color's two are read together, and the blend color's and
// G_TEXTURE's, which dirty_check never reads, and the projection's, which belongs to the draw path, are left out.
// The tiles' are the textures' (texture.hpp), and the texture matrices' is the materials' own.
enum Dirty : uint32_t {
    PRIM = 1u << 0,
    ENV = 1u << 1,
    FOG = 1u << 2,
    FILL = 1u << 3,
    COMBINE = 1u << 4,
    OTHERMODE_HIGH = 1u << 5,
    OTHERMODE_LOW = 1u << 6,
    GEOMETRY = 1u << 7,
    LIGHTS = 1u << 8,
    LIGHTING = 1u << 9,
    ALL = (1u << 10) - 1
};

// gbi.h's cycle types and texture filter in othermode high, its decal mode in othermode low, and its bits in the
// geometry mode.
constexpr uint32_t G_MDSFT_CYCLETYPE = 20, G_CYC_COPY = 2u << G_MDSFT_CYCLETYPE, G_TF_BILERP = 0x2000;
constexpr uint32_t ZMODE_DEC = 0xC00;
constexpr uint32_t G_ZBUFFER = 0x1, G_DECAL_GEQUAL = 0x10, G_DECAL_EQUAL = 0x20, G_DECAL_ALWAYS = 0x30;
constexpr uint32_t G_FOG = 0x10000, G_LIGHTING = 0x20000, G_TEXTURE_GEN = 0x40000, G_LIGHTING_POSITIONAL = 0x400000;
constexpr uint32_t G_TA_DOLPHIN = 1;

// dl_G_TEXTURE's scale for a scale word of 0, and the word's numerator (TEXTURE_SCALE, TEXTURE_SCALE_CONV).
constexpr float texture_scale = 32.0f, texture_scale_conv = texture_scale * 65536.0f;

// set_position's move of a decal's depth.
constexpr float decal_offset = 0.0001f;

// texture_matrix's and texture_gen's shift_tbl: a G_SETTILE shift's scale.
constexpr float shift_tbl[16] = {1.0f,         2.0f,        4.0f,        8.0f,       16.0f,   32.0f,
                                 64.0f,        128.0f,      256.0f,      512.0f,     1024.0f, 1.0f / 32.0f,
                                 1.0f / 16.0f, 1.0f / 8.0f, 1.0f / 4.0f, 1.0f / 2.0f};

// What coordinate generator 0 or 1 reads, as GX keeps it: TEX0 through no matrix, TEX0 through its 2x4 texture
// matrix (texture_matrix), or the normal through its 3x4 one (texture_gen).
enum class Generator : uint8_t { IDENTITY, MATRIX, NORMAL };

constexpr uint8_t default_tex_edge_alpha = 144;

// GXSetChanCtrl's channel, as core describes one.
sl_combiner_lighting channel(bool lit, sl_channel_source material, uint8_t lights, sl_diffuse diffuse,
                             sl_attenuation attenuation) {
    sl_combiner_lighting l{};
    l.lit = lit;
    l.material_source = static_cast<uint8_t>(material);
    l.ambient_source = SL_CHANNEL_FROM_REGISTER;
    l.lights = lit ? lights : 0;
    l.diffuse = static_cast<uint8_t>(lit ? diffuse : SL_DIFFUSE_NONE);
    l.attenuation = static_cast<uint8_t>(lit ? attenuation : SL_ATTENUATION_NONE);
    return l;
}
sl_combiner_lighting unlit(sl_channel_source material) {
    return channel(false, material, 0, SL_DIFFUSE_NONE, SL_ATTENUATION_NONE);
}

void set_color(int16_t (&reg)[4], uint32_t rgba) {
    for (int i = 0; i < 4; ++i)
        reg[i] = static_cast<int16_t>(rgba >> (24 - 8 * i) & 0xFF);
}

// A unit of nothing but d, with emu64's operation: added, no bias, a scale of 1, clamped, to PREV.
void set_copy_unit(sl_combiner_unit& u, uint8_t zero, uint8_t d) {
    u.a = u.b = u.c = zero;
    u.d = d;
    u.op = SL_TEV_ADD;
    u.bias = SL_TB_ZERO;
    u.scale = SL_CS_SCALE_1;
    u.clamp = 1;
    u.dest = SL_TEVPREV;
}

// The stage fill_rectangle and draw_rectangle set stage 0 to in copy mode.
void set_copy_stage(sl_combiner_stage& s, uint8_t color, uint8_t alpha) {
    set_copy_unit(s.color, SL_CC_ZERO, color);
    set_copy_unit(s.alpha, SL_CA_ZERO, alpha);
}

// GXSetTevOrder's texture, coordinates and color.
void set_order(sl_combiner_stage& s, uint8_t texture, uint8_t texcoord, uint8_t color) {
    s.texture = texture;
    s.texcoord = texcoord;
    s.channel = color;
}

} // namespace

struct sl_emu64_materials {
    sl_material_cache* cache = nullptr;

    // GX's state.
    sl_combiner_desc combiner;
    emu64::RenderState render;
    sl_combiner_params params;
    sl_combiner_lighting color0, alpha0;
    uint8_t texgen_count; // GXSetNumTexGens
    uint8_t combine_path;
    Generator generators[2];
    sl_mat34 generator_mtx[2]; // a MATRIX generator's 2x4 in rows 0 and 1, with row 2 (0, 0, 1, 0); a NORMAL's 3x4

    // emu64's.
    uint32_t combine_w0, combine_w1;
    uint32_t othermode_high, othermode_low, geometry_mode;
    uint32_t prim, env, blend, fog_color, fill;
    uint32_t fill_tev; // fill_tev_color: the fill color's RGB, the primitive color's LOD fraction as alpha
    int16_t zmult, zoffset;
    sl_emu64_projection projection;
    uint32_t light_count, ambient;
    uint8_t tex_edge_alpha;
    uint32_t texture_w0, texture_w1; // texture_gfx: G_TEXTURE's words
    float scale_s, scale_t;          // texture_scale_s and texture_scale_t
    uint8_t adjust;                  // texture_adjust_mode
    int8_t look_at[2][3];            // lookAt: x, then y
    bool texture_mtx_dirty;          // EMU64_DIRTY_FLAG_TEX_MTX
    uint32_t dirty;

    sl_emu64_textures* textures = nullptr;

    // The last draw's material, while the frame has not changed.
    bool last_valid = false;
    bool out_valid = false;
    sl_material last;
    sl_material_desc last_desc;
    sl_combiner_desc last_combiner;
    sl_emu64_draw_material last_out{};
};

namespace {

void reset(sl_emu64_materials& m) {
    emu64::combiner_init(&m.combiner);
    m.render = emu64::RenderState{};
    emu64::render_init(&m.render, &m.combiner);
    m.params = sl_combiner_params{};
    // GXInit's channel colors, which emu64 never changes but for channel 0's ambient color.
    for (int c = 0; c < 2; ++c)
        std::memset(m.params.material[c], 255, 4);
    m.color0 = m.alpha0 = unlit(SL_CHANNEL_FROM_REGISTER);
    m.texgen_count = 2;
    m.combine_path = SL_EMU64_COMBINE_TEV;
    for (int n = 0; n < 2; ++n) {
        m.generators[n] = Generator::IDENTITY;
        m.generator_mtx[n] = sl_mat34_identity();
    }

    m.combine_w0 = m.combine_w1 = 0;
    m.othermode_high = m.othermode_low = m.geometry_mode = 0;
    m.prim = m.env = m.blend = m.fog_color = m.fill = m.fill_tev = 0;
    m.zmult = m.zoffset = 0;
    m.projection = sl_emu64_projection{};
    for (int i = 0; i < 4; ++i)
        m.projection.mtx[i][i] = 1.0f;
    m.light_count = m.ambient = 0;
    m.tex_edge_alpha = default_tex_edge_alpha;
    m.texture_w0 = m.texture_w1 = 0;
    m.scale_s = m.scale_t = texture_scale;
    m.adjust = 0;
    std::memset(m.look_at, 0, sizeof m.look_at);
    m.texture_mtx_dirty = false;
    m.dirty = ALL;
    m.out_valid = false;
}

bool texture_on(const sl_emu64_materials& m) { return (m.texture_w0 & 0xFF) != 0; }

// MTXConcat's a times b, 3x4 matrices with a fourth row (0, 0, 0, 1).
sl_mat34 concat(const sl_mat34& a, const sl_mat34& b) {
    sl_mat34 r;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j)
            r.m[i][j] =
                a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j] + (j == 3 ? a.m[i][3] : 0.0f);
    return r;
}

// MTXScale's and MTXTrans's matrices.
sl_mat34 scale(float x, float y, float z) {
    return {{{x, 0.0f, 0.0f, 0.0f}, {0.0f, y, 0.0f, 0.0f}, {0.0f, 0.0f, z, 0.0f}}};
}
sl_mat34 trans(float x, float y, float z) {
    return {{{1.0f, 0.0f, 0.0f, x}, {0.0f, 1.0f, 0.0f, y}, {0.0f, 0.0f, 1.0f, z}}};
}

// texture_gen: generator tex reads the normal through the look-at, G_TEXTURE's scale and the tile's shift, corner
// and size. emu64's model-view matrix there is never used.
void texture_gen(sl_emu64_materials& m, uint32_t tex, const emu64::TileState& tile) {
    sl_mat34 ml{};
    for (int r = 0; r < 2; ++r)
        for (int c = 0; c < 3; ++c)
            ml.m[r][c] = static_cast<float>(m.look_at[r][c]) / 128.0f;
    ml.m[2][2] = 1.0f;
    const sl_mat34 mn = concat(trans(0.5f, 0.5f, 1.0f), scale(0.5f, 0.5f, 0.0f));
    sl_mat34 mf = concat(mn, ml);
    const float x = ((64.0f * 32768.0f) / m.scale_s) / 64.0f;
    const float y = ((64.0f * 32768.0f) / m.scale_t) / 64.0f;
    mf = concat(scale(x, y, 1.0f), mf);
    mf = concat(scale(1.0f / shift_tbl[tile.shifts & 0xF], 1.0f / shift_tbl[tile.shiftt & 0xF], 1.0f), mf);
    const float x0 = static_cast<float>(tile.sl) / 16.0f;
    const float y0 = static_cast<float>(tile.tl) / 16.0f;
    mf = concat(trans(-x0, -y0, 0.0f), mf);
    const float x1 = 1.0f / static_cast<float>(tile.width);
    const float y1 = 1.0f / static_cast<float>(tile.height);
    mf = concat(scale(x1, y1, 1.0f), mf);
    m.generators[tex] = Generator::NORMAL;
    m.generator_mtx[tex] = mf;
}

// C_MTXLightOrtho's matrix, as a 2x4 GX loads: rows 0 and 1, with row 2 (0, 0, 1, 0).
sl_mat34 light_ortho(float t, float b, float l, float r, float scale_s, float scale_t, float trans_s, float trans_t) {
    sl_mat34 m{};
    float tmp = 1 / (r - l);
    m.m[0][0] = 2 * tmp * scale_s;
    m.m[0][3] = trans_s + scale_s * (tmp * -(r + l));
    tmp = 1 / (t - b);
    m.m[1][1] = 2 * tmp * scale_t;
    m.m[1][3] = trans_t + scale_t * (tmp * -(t + b));
    m.m[2][2] = 1.0f;
    return m;
}

// texture_matrix: generators 0 and 1 read TEX0 through their tiles' corner and size at G_TEXTURE's scale and the
// tiles' shifts, half a texel off for bilinear filtering, or the normal under G_TEXTURE_GEN.
void texture_matrix(sl_emu64_materials& m) {
    if (!texture_on(m))
        return;
    const bool point =
        m.adjust == G_TA_DOLPHIN || (m.othermode_high & G_TF_BILERP) == 0 || (m.othermode_high & G_CYC_COPY) != 0;
    const float bilerp_adjust = point ? 0.0f : 8.0f;
    for (uint32_t tex = 0; tex < 2; ++tex) {
        const emu64::TileState tile = emu64::tile_state(*m.textures, tex);
        if (tile.width == 0 || tile.height == 0)
            continue;
        const float t_uls = m.scale_s * shift_tbl[tile.shifts & 0xF];
        const float t_ult = m.scale_t * shift_tbl[tile.shiftt & 0xF];
        const float uls = t_uls * ((static_cast<float>(tile.sl) - bilerp_adjust) * (1.0f / 16.0f));
        const float ult = t_ult * ((static_cast<float>(tile.tl) - bilerp_adjust) * (1.0f / 16.0f));
        const float lrs = uls + t_uls * static_cast<float>(tile.width);
        const float lrt = ult + t_ult * static_cast<float>(tile.height);
        m.generators[tex] = Generator::MATRIX;
        m.generator_mtx[tex] = light_ortho(ult, lrt, uls, lrs, 0.5f, -0.5f, 0.5f, 0.5f);
        if (m.geometry_mode & G_TEXTURE_GEN)
            texture_gen(m, tex, tile);
    }
}

// set_position's decal offset: the depth a decal moves by.
float decal_depth_offset(const sl_emu64_materials& m) {
    if ((m.othermode_low & ZMODE_DEC) != ZMODE_DEC || (m.geometry_mode & G_ZBUFFER) == 0 ||
        (m.geometry_mode & G_DECAL_EQUAL) != 0)
        return 0.0f;
    const uint32_t decal_mode = m.geometry_mode & G_DECAL_ALWAYS;
    if (decal_mode == 0)
        return -decal_offset;
    return decal_mode == G_DECAL_GEQUAL ? decal_offset : 0.0f;
}

// dirty_check, but for the projection the draw path keeps. Its texture block runs first, in sl_emu64_material.
void dirty_check(sl_emu64_materials& m) {
    sl_combiner_params& p = m.params;
    if (m.dirty & PRIM)
        set_color(p.registers[2], m.prim);
    if (m.dirty & ENV)
        set_color(p.registers[3], m.env);
    m.dirty &= ~(PRIM | ENV);
    // Fog that is off stays dirty, and is set off again at the next check.
    if (m.dirty & FOG)
        if (emu64::fog(&m.combiner, &p, m.othermode_low, m.geometry_mode, m.zmult, m.zoffset, &m.projection,
                       m.fog_color))
            m.dirty &= ~FOG;
    if (m.dirty & FILL) {
        m.dirty &= ~FILL;
        set_color(p.registers[1], m.fill_tev);
    }
    if (m.dirty & (COMBINE | OTHERMODE_HIGH)) {
        m.dirty &= ~(COMBINE | OTHERMODE_HIGH);
        const emu64::CombineResult r =
            emu64::combine(&m.combiner, m.combine_w0, m.combine_w1, m.othermode_high >> G_MDSFT_CYCLETYPE & 3);
        m.texgen_count = r.texgen_count;
        m.combine_path = r.path;
    }
    if (m.dirty & (OTHERMODE_LOW | GEOMETRY)) {
        emu64::zmode(&m.render, m.othermode_low, m.geometry_mode);
        emu64::blend_mode(&m.render, m.othermode_low, m.geometry_mode);
        if (m.dirty & OTHERMODE_LOW)
            emu64::alpha_compare(&m.combiner, m.othermode_low, static_cast<uint8_t>(m.blend), m.tex_edge_alpha);
        if (m.dirty & GEOMETRY)
            emu64::cullmode(&m.render, m.geometry_mode);
        m.dirty &= ~(OTHERMODE_LOW | GEOMETRY);
    }
    if (m.dirty & LIGHTS) {
        // The lights' objects are the draw path's; the light after them is the ambient color.
        m.dirty = (m.dirty & ~LIGHTS) | LIGHTING;
        for (int i = 0; i < 4; ++i)
            p.ambient[0][i] = static_cast<uint8_t>(m.ambient >> (24 - 8 * i));
    }
    if (m.dirty & LIGHTING) {
        m.dirty &= ~LIGHTING;
        if (m.geometry_mode & G_LIGHTING) {
            const auto lights = static_cast<uint8_t>((1u << m.light_count) - 1);
            const sl_attenuation attenuation =
                m.geometry_mode & G_LIGHTING_POSITIONAL ? SL_ATTENUATION_SPOT : SL_ATTENUATION_NONE;
            m.color0 = channel(true, SL_CHANNEL_FROM_REGISTER, lights, SL_DIFFUSE_CLAMP, attenuation);
            m.alpha0 = unlit(SL_CHANNEL_FROM_VERTEX);
        } else {
            m.color0 = m.alpha0 = unlit(SL_CHANNEL_FROM_VERTEX);
        }
    }
}

// GXSetZMode(GX_FALSE, GX_NEVER, GX_FALSE), as render_mode.cpp describes it.
void depth_off(sl_material_desc& d) {
    d.flags |= SL_MATERIAL_NO_DEPTH_TEST | SL_MATERIAL_NO_DEPTH_WRITE;
    d.depth_compare = SL_DEPTH_LEQUAL;
}

// What fill_rectangle and draw_rectangle set before they draw, which later draws keep.
void rectangle(sl_emu64_materials& m, uint32_t draw, uint8_t tile) {
    sl_combiner_stage* s = m.combiner.stages;
    const bool copy = (m.othermode_high & G_CYC_COPY) != 0;
    if (copy) {
        m.combiner.stage_count = 1;
        if (draw == SL_EMU64_DRAW_FILL_RECTANGLE)
            set_copy_stage(s[0], SL_CC_C0, SL_CA_KONST);
        else
            set_copy_stage(s[0], SL_CC_TEXC, SL_CA_TEXA);
        depth_off(m.render.material);
        m.dirty |= COMBINE | OTHERMODE_HIGH | OTHERMODE_LOW;
    }
    if (draw == SL_EMU64_DRAW_FILL_RECTANGLE) {
        if (copy) {
            set_order(s[0], SL_COMBINER_NO_TEXTURE, 0, SL_COLOR_ZERO);
        } else {
            set_order(s[0], SL_COMBINER_NO_TEXTURE, 0, SL_COLOR0A0);
            set_order(s[1], SL_COMBINER_NO_TEXTURE, 0, SL_COLOR0A0);
        }
        m.texgen_count = 0;
    } else {
        // Generator 0, and 1 outside copy mode, read TEX0 through the identity.
        set_order(s[0], tile, 0, SL_COLOR_ZERO);
        m.generators[0] = Generator::IDENTITY;
        m.generator_mtx[0] = sl_mat34_identity();
        if (!copy) {
            set_order(s[1], static_cast<uint8_t>((tile + 1) & 7), 1, SL_COLOR_ZERO);
            m.generators[1] = Generator::IDENTITY;
            m.generator_mtx[1] = sl_mat34_identity();
        }
    }
    m.color0 = m.alpha0 = unlit(SL_CHANNEL_FROM_REGISTER);
    m.render.material.cull = SL_CULL_NONE;
    m.render.cull_all = 0;
    m.dirty |= LIGHTING | GEOMETRY;
}

bool reads(const sl_combiner_unit& u, uint8_t input) {
    return u.a == input || u.b == input || u.c == input || u.d == input;
}

// Whether a stage reads its texture's sample, as the GX front end has it: an alpha unit's comparisons of color read the
// color unit's inputs, which the color unit's reads cover.
bool reads_texture(const sl_combiner_stage& s) {
    return reads(s.color, SL_CC_TEXC) || reads(s.color, SL_CC_TEXA) || reads(s.alpha, SL_CA_TEXA);
}

// The draw's combiner: GX's state with the generators its stages read and the lighting channel, if they read one. A
// stage that reads no sample has no texture. Sets out's textures, and its texture matrices for generators 0 and 1
// that the stages read below GX's count.
void draw_combiner(const sl_emu64_materials& m, sl_combiner_desc& c, sl_emu64_draw_material& out) {
    c = m.combiner;
    uint8_t textures = 0, texcoords = 0;
    bool rasterized = false;
    for (uint8_t i = 0; i < c.stage_count && i < SL_COMBINER_MAX_STAGES; ++i) {
        sl_combiner_stage& s = c.stages[i];
        if (!reads_texture(s))
            s.texture = SL_COMBINER_NO_TEXTURE;
        if (s.texture != SL_COMBINER_NO_TEXTURE) {
            textures = static_cast<uint8_t>(textures | 1u << (s.texture & 7));
            if (s.texcoord + 1 > texcoords)
                texcoords = static_cast<uint8_t>(s.texcoord + 1);
        }
        rasterized = rasterized || s.channel != SL_COLOR_ZERO;
    }
    c.texgen_count = texcoords;
    for (uint8_t n = 0; n < texcoords; ++n) {
        // One past GX's count reads coordinates 7, which an emu64 mesh never has: 0, as GX gives.
        sl_combiner_texgen& g = c.texgens[n];
        g = sl_combiner_texgen{};
        g.type = SL_TEXGEN_MATRIX;
        g.source = static_cast<uint8_t>(n < m.texgen_count ? SL_TEXGEN_FROM_TEXCOORD0 : SL_TEXGEN_FROM_TEXCOORD0 + 7);
        if (n >= 2 || n >= m.texgen_count || m.generators[n] == Generator::IDENTITY)
            continue;
        if (m.generators[n] == Generator::NORMAL) {
            g.source = SL_TEXGEN_FROM_NORMAL;
            g.projected = 1;
            g.abc1 = 1;
            out.normal_matrices = static_cast<uint8_t>(out.normal_matrices | 1u << n);
        }
        out.texture_matrices = static_cast<uint8_t>(out.texture_matrices | 1u << n);
        out.texture_mtx[n] = m.generator_mtx[n];
    }
    c.channel_count = rasterized ? 1 : 0;
    for (sl_combiner_lighting& l : c.lighting)
        l = sl_combiner_lighting{};
    if (rasterized) {
        c.lighting[0] = m.color0;
        c.lighting[2] = m.alpha0;
    }
    out.textures = textures;
}

bool same_desc(const sl_material_desc& a, const sl_material_desc& b) {
    return a.blend == b.blend && a.cull == b.cull && a.flags == b.flags && a.depth_compare == b.depth_compare &&
           a.depth_offset == b.depth_offset &&
           std::memcmp(&a.blend_equation, &b.blend_equation, sizeof a.blend_equation) == 0;
}

} // namespace

sl_emu64_materials* sl_emu64_materials_create(sl_emu64_textures* textures) {
    if (!textures)
        return nullptr;
    sl_emu64_materials* m = sonar::mem_new<sl_emu64_materials>();
    if (!m)
        return nullptr;
    m->textures = textures;
    m->cache = sl_material_cache_create();
    if (!m->cache) {
        sonar::mem_delete(m);
        return nullptr;
    }
    reset(*m);
    return m;
}

void sl_emu64_materials_destroy(sl_emu64_materials* materials) {
    if (!materials)
        return;
    sl_material_cache_destroy(materials->cache);
    sonar::mem_delete(materials);
}

void sl_emu64_materials_reset(sl_emu64_materials* materials) {
    if (materials)
        reset(*materials);
}

void sl_emu64_set_combine(sl_emu64_materials* m, uint32_t w0, uint32_t w1) {
    if (!m)
        return;
    if (w0 >> 24 != SL_EMU64_G_SETCOMBINE_TEV)
        w0 = SL_EMU64_G_SETCOMBINE << 24 | (w0 & 0xFFFFFF);
    if (w0 != m->combine_w0 || w1 != m->combine_w1) {
        m->combine_w0 = w0;
        m->combine_w1 = w1;
        m->dirty |= COMBINE;
        m->out_valid = false;
    }
}

void sl_emu64_set_othermode_high(sl_emu64_materials* m, uint32_t othermode_high) {
    if (m && othermode_high != m->othermode_high) {
        m->othermode_high = othermode_high;
        m->dirty |= OTHERMODE_HIGH;
        m->out_valid = false;
    }
}

void sl_emu64_set_othermode_low(sl_emu64_materials* m, uint32_t othermode_low) {
    if (m && othermode_low != m->othermode_low) {
        m->othermode_low = othermode_low;
        m->dirty |= OTHERMODE_LOW | FOG;
        m->out_valid = false;
    }
}

void sl_emu64_set_geometry_mode(sl_emu64_materials* m, uint32_t geometry_mode) {
    if (!m || geometry_mode == m->geometry_mode)
        return;
    const uint32_t changed = geometry_mode ^ m->geometry_mode;
    m->geometry_mode = geometry_mode;
    if (changed & (G_LIGHTING | G_LIGHTING_POSITIONAL))
        m->dirty |= LIGHTING;
    if (changed & G_FOG)
        m->dirty |= FOG;
    if (changed & G_TEXTURE_GEN)
        emu64::dirty_tiles(*m->textures);
    m->dirty |= GEOMETRY;
    m->out_valid = false;
}

void sl_emu64_set_prim_color(sl_emu64_materials* m, uint32_t color, uint8_t lod_fraction) {
    if (!m)
        return;
    if (color != m->prim) {
        m->prim = color;
        m->dirty |= PRIM;
        m->out_valid = false;
    }
    if ((m->fill_tev & 0xFF) != lod_fraction) {
        m->fill_tev = (m->fill_tev & ~0xFFu) | lod_fraction;
        m->dirty |= FILL;
        m->out_valid = false;
    }
}

void sl_emu64_set_env_color(sl_emu64_materials* m, uint32_t color) {
    if (m && color != m->env) {
        m->env = color;
        m->dirty |= ENV;
        m->out_valid = false;
    }
}

// dirty_check never reads the blend color's flag: the alpha test reads the color when othermode low is dirty.
void sl_emu64_set_blend_color(sl_emu64_materials* m, uint32_t color) {
    if (m && color != m->blend) {
        m->blend = color;
        m->out_valid = false;
    }
}

void sl_emu64_set_fog_color(sl_emu64_materials* m, uint32_t color) {
    if (m && color != m->fog_color) {
        m->fog_color = color;
        m->dirty |= FOG;
        m->out_valid = false;
    }
}

void sl_emu64_set_fill_color(sl_emu64_materials* m, uint32_t fill) {
    if (!m || fill == m->fill)
        return;
    m->fill = fill;
    // The high RGBA5551 color's red, green and blue in the top five bits of a byte each.
    const uint32_t c = fill >> 16;
    const uint32_t r = c >> 8 & 0xF8, g = c >> 3 & 0xF8, b = c << 2 & 0xF8;
    m->fill_tev = r << 24 | g << 16 | b << 8 | (m->fill_tev & 0xFF);
    m->dirty |= FILL;
    m->out_valid = false;
}

void sl_emu64_set_tex_edge_alpha(sl_emu64_materials* m, uint8_t alpha) {
    if (!m)
        return;
    m->tex_edge_alpha = alpha;
    m->dirty |= OTHERMODE_LOW;
    m->out_valid = false;
}

void sl_emu64_set_fog_factors(sl_emu64_materials* m, int16_t zmult, int16_t zoffset) {
    if (!m)
        return;
    m->zmult = zmult;
    m->zoffset = zoffset;
    m->dirty |= FOG;
    m->out_valid = false;
}

void sl_emu64_set_projection(sl_emu64_materials* m, const sl_emu64_projection* projection) {
    if (!m || !projection)
        return;
    m->projection = *projection;
    m->dirty |= FOG;
    m->out_valid = false;
}

void sl_emu64_set_lights(sl_emu64_materials* m, uint32_t count, uint32_t ambient) {
    if (!m)
        return;
    m->light_count = count > 7 ? 7 : count;
    m->ambient = ambient;
    m->dirty |= LIGHTS;
    m->out_valid = false;
}

// dl_G_TEXTURE: the scales change with the words, and reach a texture matrix when texture_matrix next runs.
void sl_emu64_set_texture(sl_emu64_materials* m, uint32_t w0, uint32_t w1) {
    if (!m || (w0 == m->texture_w0 && w1 == m->texture_w1))
        return;
    m->texture_w0 = w0;
    m->texture_w1 = w1;
    const auto s = static_cast<uint16_t>(w1 >> 16), t = static_cast<uint16_t>(w1);
    m->scale_s = s == 0 ? texture_scale : texture_scale_conv / static_cast<float>(s);
    m->scale_t = t == 0 ? texture_scale : texture_scale_conv / static_cast<float>(t);
    m->out_valid = false;
}

void sl_emu64_set_texture_adjust(sl_emu64_materials* m, uint32_t mode) {
    if (m && m->adjust != static_cast<uint8_t>(mode)) {
        m->adjust = static_cast<uint8_t>(mode);
        m->out_valid = false;
    }
}

void sl_emu64_set_look_at(sl_emu64_materials* m, uint32_t axis, const int8_t dir[3]) {
    if (!m || axis > 1 || !dir)
        return;
    for (int i = 0; i < 3; ++i)
        m->look_at[axis][i] = dir[i];
    m->out_valid = false;
}

int sl_emu64_material(sl_emu64_materials* m, uint32_t draw, uint32_t tile, sl_emu64_draw_material* out) {
    if (!m || !out || draw > SL_EMU64_DRAW_TEXTURE_RECTANGLE || (draw == SL_EMU64_DRAW_TEXTURE_RECTANGLE && tile > 7)) {
        if (out)
            *out = sl_emu64_draw_material{};
        return 0;
    }
    // dirty_check's texture block, then texture_matrix for triangles; none for a fill rectangle, emu64's tile -1.
    if (draw == SL_EMU64_DRAW_TRIANGLES) {
        if (emu64::texture_block(*m->textures, static_cast<int>(m->texture_w0 >> 8 & 7),
                                 static_cast<int>(m->texture_w0 >> 11 & 7), m->othermode_high)) {
            m->texture_mtx_dirty = true;
            m->out_valid = false;
        }
        if (m->out_valid && !m->texture_mtx_dirty) {
            *out = m->last_out;
            return 1;
        }
        if (m->texture_mtx_dirty) {
            m->texture_mtx_dirty = false;
            texture_matrix(*m);
        }
    } else {
        m->out_valid = false;
        if (draw == SL_EMU64_DRAW_TEXTURE_RECTANGLE &&
            emu64::texture_block(*m->textures, static_cast<int>(tile), 0, m->othermode_high))
            m->texture_mtx_dirty = true;
    }
    dirty_check(*m);
    if (draw != SL_EMU64_DRAW_TRIANGLES)
        rectangle(*m, draw, static_cast<uint8_t>(tile));

    *out = sl_emu64_draw_material{};
    sl_combiner_desc combiner;
    out->texture_mtx[0] = out->texture_mtx[1] = sl_mat34_identity();
    draw_combiner(*m, combiner, *out);
    out->params = m->params;
    out->cull_all = m->render.cull_all;
    out->combine_path = m->combine_path;

    sl_material_desc desc = m->render.material;
    desc.alpha_cutoff = 0.0f;
    desc.depth_offset = draw == SL_EMU64_DRAW_TRIANGLES ? decal_depth_offset(*m) : 0.0f;
    // Triangles that draw the same in any order among others like them: each fragment lands only where it is
    // nearer, and none writes alpha, which emu64's special decals read.
    constexpr uint32_t writes = SL_MATERIAL_NO_DEPTH_TEST | SL_MATERIAL_NO_DEPTH_WRITE | SL_MATERIAL_NO_COLOR_WRITE |
                                SL_MATERIAL_NO_ALPHA_WRITE;
    out->order_independent = draw == SL_EMU64_DRAW_TRIANGLES && (m->othermode_low & ZMODE_DEC) != ZMODE_DEC &&
                             desc.blend == SL_BLEND_OPAQUE && (desc.flags & writes) == SL_MATERIAL_NO_ALPHA_WRITE &&
                             desc.depth_compare == SL_DEPTH_LESS && desc.depth_offset == 0.0f;
    desc.debug_name = "emu64";
    desc.combiner = &combiner;
    if (m->last_valid && same_desc(desc, m->last_desc) &&
        std::memcmp(&combiner, &m->last_combiner, sizeof combiner) == 0) {
        out->material = m->last;
    } else {
        m->last_desc = desc;
        m->last_combiner = combiner;
        m->last_desc.combiner = &m->last_combiner;
        out->material = sl_material_cache_get(m->cache, &m->last_desc);
        m->last_valid = out->material.id != 0;
        m->last = out->material;
    }
    if (draw == SL_EMU64_DRAW_TRIANGLES && out->material.id != 0) {
        m->last_out = *out;
        m->out_valid = true;
    }
    return 1;
}

void sl_emu64_materials_frame(sl_emu64_materials* m) {
    if (!m)
        return;
    sl_material_cache_advance(m->cache);
    m->last_valid = false;
    m->out_valid = false;
}

const sl_material_desc& sonar::emu64::last_description(const sl_emu64_materials& materials) {
    return materials.last_desc;
}

sonar::emu64::TextureState sonar::emu64::texture_state(const sl_emu64_materials& m) {
    TextureState s{};
    s.on = texture_on(m);
    s.tile = static_cast<uint8_t>(m.texture_w0 >> 8 & 7);
    s.level = static_cast<uint8_t>(m.texture_w0 >> 11 & 7);
    s.scale_s = m.scale_s;
    s.scale_t = m.scale_t;
    s.adjust = m.adjust;
    std::memcpy(s.look_at, m.look_at, sizeof s.look_at);
    s.othermode_high = m.othermode_high;
    s.textures = m.textures;
    return s;
}
