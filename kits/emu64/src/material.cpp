// emu64's materials (material.h): the state emu64_init leaves, the setters' dirty flags as emu64's dl_ handlers set
// them, dirty_check's colors, fog, combine mode, render state and lighting channels, and what fill_rectangle and
// draw_rectangle set before they draw, from src/static/libforest/emu64/emu64.c in the Animal Crossing decompilation
// (ac-decomp). GX's state is kept as a combiner description, a render state and combiner parameters
// (combine.hpp, render_mode.hpp); each draw's material is that state with its coordinate generators and lighting
// channels as core describes them, found in the material cache (render.h).
#include <sonar/emu64/material.h>

#include "combine.hpp"
#include "material.hpp"
#include "render_mode.hpp"

#include <sonar/base/memory.hpp>

#include <cstdint>
#include <cstring>

namespace {

namespace emu64 = sonar::emu64;

// emu64's dirty flags, as dirty_check reads them: the fill color's two are read together, and the blend color's,
// which dirty_check never reads, and the projection's and tiles', which belong to the draw path, are left out.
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

// gbi.h's cycle types in othermode high, and its lighting bits in the geometry mode.
constexpr uint32_t G_MDSFT_CYCLETYPE = 20, G_CYC_COPY = 2u << G_MDSFT_CYCLETYPE;
constexpr uint32_t G_FOG = 0x10000, G_LIGHTING = 0x20000, G_LIGHTING_POSITIONAL = 0x400000;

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
    uint8_t texgen_count; // GXSetNumTexGens; every generator emu64 sets reads TEX0 through a 2x4 matrix
    uint8_t combine_path;

    // emu64's.
    uint32_t combine_w0, combine_w1;
    uint32_t othermode_high, othermode_low, geometry_mode;
    uint32_t prim, env, blend, fog_color, fill;
    uint32_t fill_tev; // fill_tev_color: the fill color's RGB, the primitive color's LOD fraction as alpha
    int16_t zmult, zoffset;
    sl_emu64_projection projection;
    uint32_t light_count, ambient;
    uint8_t tex_edge_alpha;
    uint32_t dirty;

    // The last draw's material, while the frame has not changed.
    bool last_valid = false;
    sl_material last;
    sl_material_desc last_desc;
    sl_combiner_desc last_combiner;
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

    m.combine_w0 = m.combine_w1 = 0;
    m.othermode_high = m.othermode_low = m.geometry_mode = 0;
    m.prim = m.env = m.blend = m.fog_color = m.fill = m.fill_tev = 0;
    m.zmult = m.zoffset = 0;
    m.projection = sl_emu64_projection{};
    for (int i = 0; i < 4; ++i)
        m.projection.mtx[i][i] = 1.0f;
    m.light_count = m.ambient = 0;
    m.tex_edge_alpha = default_tex_edge_alpha;
    m.dirty = ALL;
}

// dirty_check, but for the tiles, texture matrices and projection the draw path keeps.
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
        // Generator 0, and 1 outside copy mode, read TEX0 through the identity, as every generator here does.
        set_order(s[0], tile, 0, SL_COLOR_ZERO);
        if (!copy)
            set_order(s[1], static_cast<uint8_t>((tile + 1) & 7), 1, SL_COLOR_ZERO);
    }
    m.color0 = m.alpha0 = unlit(SL_CHANNEL_FROM_REGISTER);
    m.render.material.cull = SL_CULL_NONE;
    m.render.cull_all = 0;
    m.dirty |= LIGHTING | GEOMETRY;
}

// The draw's combiner: GX's state with the generators its stages read and the lighting channel, if they read one.
uint8_t draw_combiner(const sl_emu64_materials& m, sl_combiner_desc& c) {
    c = m.combiner;
    uint8_t textures = 0, texcoords = 0;
    bool rasterized = false;
    for (uint8_t i = 0; i < c.stage_count && i < SL_COMBINER_MAX_STAGES; ++i) {
        const sl_combiner_stage& s = c.stages[i];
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
    }
    c.channel_count = rasterized ? 1 : 0;
    for (sl_combiner_lighting& l : c.lighting)
        l = sl_combiner_lighting{};
    if (rasterized) {
        c.lighting[0] = m.color0;
        c.lighting[2] = m.alpha0;
    }
    return textures;
}

bool same_desc(const sl_material_desc& a, const sl_material_desc& b) {
    return a.blend == b.blend && a.cull == b.cull && a.flags == b.flags && a.depth_compare == b.depth_compare &&
           std::memcmp(&a.blend_equation, &b.blend_equation, sizeof a.blend_equation) == 0;
}

} // namespace

sl_emu64_materials* sl_emu64_materials_create(void) {
    sl_emu64_materials* m = sonar::mem_new<sl_emu64_materials>();
    if (!m)
        return nullptr;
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
    }
}

void sl_emu64_set_othermode_high(sl_emu64_materials* m, uint32_t othermode_high) {
    if (m && othermode_high != m->othermode_high) {
        m->othermode_high = othermode_high;
        m->dirty |= OTHERMODE_HIGH;
    }
}

void sl_emu64_set_othermode_low(sl_emu64_materials* m, uint32_t othermode_low) {
    if (m && othermode_low != m->othermode_low) {
        m->othermode_low = othermode_low;
        m->dirty |= OTHERMODE_LOW | FOG;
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
    m->dirty |= GEOMETRY;
}

void sl_emu64_set_prim_color(sl_emu64_materials* m, uint32_t color, uint8_t lod_fraction) {
    if (!m)
        return;
    if (color != m->prim) {
        m->prim = color;
        m->dirty |= PRIM;
    }
    if ((m->fill_tev & 0xFF) != lod_fraction) {
        m->fill_tev = (m->fill_tev & ~0xFFu) | lod_fraction;
        m->dirty |= FILL;
    }
}

void sl_emu64_set_env_color(sl_emu64_materials* m, uint32_t color) {
    if (m && color != m->env) {
        m->env = color;
        m->dirty |= ENV;
    }
}

// dirty_check never reads the blend color's flag: the alpha test reads the color when othermode low is dirty.
void sl_emu64_set_blend_color(sl_emu64_materials* m, uint32_t color) {
    if (m)
        m->blend = color;
}

void sl_emu64_set_fog_color(sl_emu64_materials* m, uint32_t color) {
    if (m && color != m->fog_color) {
        m->fog_color = color;
        m->dirty |= FOG;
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
}

void sl_emu64_set_tex_edge_alpha(sl_emu64_materials* m, uint8_t alpha) {
    if (!m)
        return;
    m->tex_edge_alpha = alpha;
    m->dirty |= OTHERMODE_LOW;
}

void sl_emu64_set_fog_factors(sl_emu64_materials* m, int16_t zmult, int16_t zoffset) {
    if (!m)
        return;
    m->zmult = zmult;
    m->zoffset = zoffset;
    m->dirty |= FOG;
}

void sl_emu64_set_projection(sl_emu64_materials* m, const sl_emu64_projection* projection) {
    if (!m || !projection)
        return;
    m->projection = *projection;
    m->dirty |= FOG;
}

void sl_emu64_set_lights(sl_emu64_materials* m, uint32_t count, uint32_t ambient) {
    if (!m)
        return;
    m->light_count = count > 7 ? 7 : count;
    m->ambient = ambient;
    m->dirty |= LIGHTS;
}

int sl_emu64_material(sl_emu64_materials* m, uint32_t draw, uint32_t tile, sl_emu64_draw_material* out) {
    if (out)
        *out = sl_emu64_draw_material{};
    if (!m || !out || draw > SL_EMU64_DRAW_TEXTURE_RECTANGLE || (draw == SL_EMU64_DRAW_TEXTURE_RECTANGLE && tile > 7))
        return 0;
    dirty_check(*m);
    if (draw != SL_EMU64_DRAW_TRIANGLES)
        rectangle(*m, draw, static_cast<uint8_t>(tile));

    sl_combiner_desc combiner;
    std::memset(&combiner, 0, sizeof combiner);
    out->textures = draw_combiner(*m, combiner);
    out->params = m->params;
    out->cull_all = m->render.cull_all;
    out->combine_path = m->combine_path;

    sl_material_desc desc = m->render.material;
    desc.alpha_cutoff = 0.0f;
    desc.debug_name = "emu64";
    desc.combiner = &combiner;
    if (m->last_valid && same_desc(desc, m->last_desc) &&
        std::memcmp(&combiner, &m->last_combiner, sizeof combiner) == 0) {
        out->material = m->last;
        return 1;
    }
    m->last_desc = desc;
    m->last_combiner = combiner;
    m->last_desc.combiner = &m->last_combiner;
    out->material = sl_material_cache_get(m->cache, &m->last_desc);
    m->last_valid = out->material.id != 0;
    m->last = out->material;
    return 1;
}

void sl_emu64_materials_frame(sl_emu64_materials* m) {
    if (!m)
        return;
    sl_material_cache_frame(m->cache);
    m->last_valid = false;
}

const sl_material_desc& sonar::emu64::last_description(const sl_emu64_materials& materials) {
    return materials.last_desc;
}
