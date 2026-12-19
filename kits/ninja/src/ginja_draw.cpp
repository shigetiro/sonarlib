// SPDX-License-Identifier: GPL-3.0-or-later
// The Ginja draw: a compiled Ginja model recorded into a core frame as Ginja's draw draws it. The run the desc's lists
// pick is followed visit by visit. Each visit's snapshot of Ginja's cache gives its record's lighting channels, TEV
// stages, texture generators and textures; the GX blend and depth mode apply_ginja_material_params sets after the
// record's parameters, followed from desc.start through the visits before it, gives its blend, depth and alpha test,
// and whether draw_ginja_model_lists calls its display list. Each visit's sections draw through one material per
// distinct state. Joints take the console's eye-space matrices to core's world.
#include "draw.hpp"
#include "ginja.hpp"

#include <sonar/base/memory.hpp>
#include <sonar/base/sized.h>
#include <sonar/fmt/gx/material.h>
#include <sonar/fmt/gx/texture.h>

#include <algorithm>
#include <cstring>

namespace sonar::ninja {
namespace {

constexpr uint32_t known_flags = SL_NINJA_DRAW_ALPHA | SL_NINJA_DRAW_MATERIAL_COLOR | SL_NINJA_DRAW_MATERIAL_ADD |
                                 SL_NINJA_DRAW_NO_DEPTH_WRITE | SL_NINJA_DRAW_BLEND_OVERRIDE |
                                 SL_NINJA_DRAW_EXTRA_STAGES | SL_NINJA_DRAW_ENVIRONMENT | SL_NINJA_DRAW_DEPTH_ALWAYS |
                                 SL_NINJA_DRAW_BLEND_DEPTH;
constexpr uint32_t known_lists = SL_NINJA_LISTS_PRIMARY | SL_NINJA_LISTS_SECONDARY;
constexpr uint32_t known_ginja_flags = SL_NINJA_GINJA_SHADOW | SL_NINJA_GINJA_QUEUED;
constexpr uint32_t known_write_flags = SL_NINJA_TEXTURE_WRITE_INDEX | SL_NINJA_TEXTURE_WRITE_REPEAT;
constexpr uint32_t environment_matrix = 4;

// draw_ginja_model_lists' state: the list running, and both lists asked for (a skipped record is drawn anyway).
constexpr uint32_t pass_primary = 0x1, pass_secondary = 0x2, pass_both = 0x8;

// sl_ninja_draw::node_marks: the node's normal matrix, and its environment matrix, are set this draw.
constexpr uint8_t node_normal = 0x1, node_environment = 0x2;

// The kind 2 word's bits set_ginja_channel_ctrl reads: lighting off, the ambient colour and the material colour from
// the vertex.
constexpr uint32_t channel_unlit = 0x100, channel_material_vtx = 0x800, channel_ambient_vtx = 0x1000;

// What a stage word's nibbles name past GX's: no coordinate, no texture map (ginja_texcoord_ids, ginja_texmap_ids).
constexpr uint32_t stage_null = 8;

// Reads the desc's stages and generators into given: false for one GX would misread, or one given twice.
bool given_of(const sl_ninja_ginja_desc& d, Given& given) {
    if (d.extra_stage_count > SL_COMBINER_MAX_STAGES - 1 || d.extra_texgen_count > SL_COMBINER_MAX_TEXGENS ||
        !given_stages(d.stages, d.stage_count, d.texgens, d.texgen_count, given))
        return false;
    // A map no given stage gives a texture holds the first indirect stage's of it.
    for (uint32_t i = 0; i < d.indirect_count; ++i) {
        const sl_ninja_indirect_stage& n = d.indirects[i];
        if (n.texture.texture.id != 0 && !given.maps[n.texture_map])
            given.maps[n.texture_map] = &n.texture;
    }
    return true;
}

Gx gx_of(const sl_ninja_ginja_state& s) {
    Gx gx;
    gx.blend(s.blend_mode, s.blend_source, s.blend_destination, s.logic_op);
    gx.z(s.depth_test, s.depth_compare, s.depth_write);
    gx.early = s.early_depth;
    gx.alpha(s.alpha_compare[0], s.alpha_reference[0], s.alpha_op, s.alpha_compare[1], s.alpha_reference[1]);
    return gx;
}

// What Ginja's cache holds at a visit, of what the blend and depth mode and the textures read.
struct Cache {
    uint32_t blend = 0;   // the cache's blend word
    int32_t texture = -1; // the cache's texture: its index in the list
    uint8_t map = 0, wrap_s = 1, wrap_t = 1;
    uint8_t textured = 0;     // the generator count
    uint8_t material[4] = {}; // COLOR0A0's material colour register
    bool valid = false;       // blend_valid: a blend, texture or counts parameter ran in the draw
};

// The kind 8 word texture map `map` holds at snapshot n, after the desc's writes to the record whose parameter it is:
// set_ginja_model_texture_slot's index, set_ginja_texture_wrap_repeat's wraps (GX_REPEAT in s and in t).
uint32_t map_word(const Snapshot& n, uint32_t map, const sl_ninja_ginja_desc& d, const uint32_t* written) {
    uint32_t w = n.maps[map];
    for (uint32_t i = 0; i < d.texture_write_count; ++i) {
        const sl_ninja_texture_write& t = d.texture_writes[i];
        if (written[i] != n.map_node[map] || t.record != n.map_record[map])
            continue;
        if (t.flags & SL_NINJA_TEXTURE_WRITE_INDEX)
            w = (w & ~0x1FFFu) | t.texture;
        if (t.flags & SL_NINJA_TEXTURE_WRITE_REPEAT)
            w = (w & ~0xF0000u) | 0x50000u;
    }
    return w;
}

// The cache after snapshot n's parameters, or desc.start's where no parameter of a kind ran.
Cache cache_of(const Snapshot* n, const sl_ninja_ginja_desc& d, const uint32_t* written, bool shadow) {
    const sl_ninja_ginja_state& s = d.start;
    const uint8_t set = n ? n->set : 0;
    Cache c;
    c.textured = set & snapshot_counts ? static_cast<uint8_t>((n->counts >> 4) & 0xF) : s.textured;
    if (!(set & snapshot_blend))
        c.blend = s.blend;
    else if (d.flags & SL_NINJA_DRAW_BLEND_OVERRIDE) // set_ginja_blend_param stores the override instead
        c.blend = d.blend_override;
    else
        c.blend = n->blend & 0xFFFFu;
    if (set & snapshot_texture) {
        // The cache's word is its map's: the last texture parameter the run met, as the game wrote it.
        c.map = static_cast<uint8_t>((n->texture >> 13) & 3);
        const uint32_t w = n->map_set & (1u << c.map) ? map_word(*n, c.map, d, written) : n->texture;
        c.texture = static_cast<int32_t>(w & 0x1FFF);
        c.wrap_s = static_cast<uint8_t>((w >> 18) & 3);
        c.wrap_t = static_cast<uint8_t>((w >> 16) & 3);
    } else {
        c.texture = s.texture;
        c.map = s.texture_map;
        c.wrap_s = s.wrap_s;
        c.wrap_t = s.wrap_t;
    }
    if (!(set & snapshot_material)) {
        std::memcpy(c.material, s.material, 4);
    } else if (shadow) {
        std::memcpy(c.material, shadow_material, 4);
    } else if (d.flags & SL_NINJA_DRAW_MATERIAL_COLOR) {
        for (int i = 0; i < 4; ++i)
            c.material[i] = quantize(d.material_color[i]);
    } else if (d.flags & SL_NINJA_DRAW_MATERIAL_ADD) {
        const uint32_t w = n->material;
        const uint8_t bytes[4] = {static_cast<uint8_t>(w >> 24), static_cast<uint8_t>(w >> 16),
                                  static_cast<uint8_t>(w >> 8), static_cast<uint8_t>(w)};
        for (int i = 0; i < 4; ++i)
            c.material[i] = quantize(static_cast<float>(bytes[i]) / 256.0f + d.material_color[i]);
    } else {
        const uint32_t w = n->material;
        c.material[0] = static_cast<uint8_t>(w >> 24);
        c.material[1] = static_cast<uint8_t>(w >> 16);
        c.material[2] = static_cast<uint8_t>(w >> 8);
        c.material[3] = static_cast<uint8_t>(w);
    }
    c.valid = (set & (snapshot_counts | snapshot_blend | snapshot_texture)) != 0;
    return c;
}

const sl_ninja_texture_info* texture_info(const sl_ninja_ginja_desc& d, int32_t texture) {
    return texture >= 0 && static_cast<uint32_t>(texture) < d.texture_count ? &d.textures[texture].info : nullptr;
}

// apply_ginja_material_params' blend and depth mode after a record's parameters, in draw_ginja_model_lists' state
// and under its mask: true when it skips the record (state bit 4), leaving the mode as it was.
bool apply_mode(Gx& gx, const Cache& c, const sl_ninja_ginja_desc& d, bool shadow, uint32_t state) {
    const uint32_t f = d.flags, mask = d.lists;
    if (shadow) {
        gx.blend(SL_GX_BM_NONE, SL_GX_BL_ZERO, SL_GX_BL_ZERO, SL_GX_LO_CLEAR);
        return false;
    }
    if (f & SL_NINJA_DRAW_DEPTH_ALWAYS) {
        gx.early = 0;
        gx.z(1, SL_GX_ALWAYS, 0);
        return false;
    }
    if (c.textured == 0) {
        const uint32_t b = f & SL_NINJA_DRAW_BLEND_OVERRIDE ? d.blend_override : c.blend;
        gx.blend(b);
        gx.early = 0;
        if (gx.blend_mode != SL_GX_BM_NONE)
            gx.z(1, SL_GX_LEQUAL, 0);
        else
            gx.z(1, SL_GX_LESS, 1);
        return false;
    }
    if (!c.valid)
        return false;
    const uint32_t mode = (c.blend & 0xC000u) >> 14, src = (c.blend & 0x3800u) >> 11, dst = (c.blend & 0x700u) >> 8;
    const sl_ninja_texture_info* info = texture_info(d, c.texture);
    const bool cmpr = info && info->format == SL_GX_TF_CMPR;
    const bool alpha_flag = info && (info->flags & SL_NINJA_TEXTURE_ALPHA);
    const bool secondary = (state & pass_secondary) != 0, both = (state & pass_both) != 0;
    if (f & SL_NINJA_DRAW_NO_DEPTH_WRITE) {
        gx.blend(c.blend);
        gx.early = 0;
        gx.z(1, SL_GX_LEQUAL, 0);
        return false;
    }
    if (f & SL_NINJA_DRAW_ALPHA) {
        if (f & SL_NINJA_DRAW_BLEND_OVERRIDE) {
            if (!both && secondary && (mask & SL_NINJA_LISTS_PRIMARY))
                return true;
            const float a = d.material_color[3];
            const bool opaque =
                !((f & SL_NINJA_DRAW_MATERIAL_COLOR) && a != 1.0f) && !((f & SL_NINJA_DRAW_MATERIAL_ADD) && a != 0.0f);
            gx.early = 0;
            if (opaque) {
                gx.z(1, SL_GX_LEQUAL, 0);
                gx.alpha_greater(0);
            } else if (cmpr) {
                gx.z(1, SL_GX_LEQUAL, 1);
                gx.alpha_greater(0);
            } else {
                gx.z(1, SL_GX_LEQUAL, 1);
            }
            gx.blend(c.blend);
            return false;
        }
        if (secondary && (mask & SL_NINJA_LISTS_PRIMARY)) // no check of both lists
            return true;
        gx.blend(c.blend);
        return false;
    }
    if (mode != SL_GX_BM_NONE) {
        if (cmpr && src == SL_GX_BL_SRCALPHA && dst == SL_GX_BL_INVSRCALPHA && alpha_flag) {
            if (!both && secondary && (mask & SL_NINJA_LISTS_SECONDARY))
                return true;
            gx.blend(SL_GX_BM_NONE, SL_GX_BL_SRCALPHA, SL_GX_BL_INVSRCALPHA, SL_GX_LO_SET);
            gx.early = 0;
            gx.z(1, SL_GX_LEQUAL, 1);
            gx.alpha_greater(d.alpha_reference);
            return false;
        }
        if (!both && secondary && (mask & SL_NINJA_LISTS_PRIMARY))
            return true;
        gx.blend(c.blend);
        gx.early = 0;
        if (f & SL_NINJA_DRAW_BLEND_DEPTH) { // the shadow pass returned above
            gx.z(1, SL_GX_LEQUAL, 1);
            gx.alpha_greater(d.alpha_reference);
        } else {
            gx.z(1, SL_GX_LEQUAL, 0);
            gx.alpha_greater(0);
        }
        return false;
    }
    if (cmpr && !alpha_flag) {
        gx.blend(SL_GX_BM_NONE, SL_GX_BL_SRCALPHA, SL_GX_BL_INVSRCALPHA, SL_GX_LO_SET);
        gx.early = 1;
        gx.z(1, SL_GX_LESS, 1);
    } else {
        gx.alpha(SL_GX_ALWAYS, 0, SL_GX_AOP_AND, SL_GX_ALWAYS, 0);
        gx.blend(SL_GX_BM_BLEND, SL_GX_BL_SRCALPHA, SL_GX_BL_INVSRCALPHA, SL_GX_LO_CLEAR);
        gx.early = 0;
        gx.z(1, SL_GX_LEQUAL, 1);
    }
    return false;
}

bool valid_start(const sl_ninja_ginja_state& s) {
    return s.texture >= -1 && s.texture_map <= 3 && s.wrap_s <= 3 && s.wrap_t <= 3 && s.textured <= 15 &&
           s.blend_mode <= 3 && s.blend_source <= 7 && s.blend_destination <= 7 && s.logic_op <= 15 &&
           s.depth_test <= 1 && s.depth_compare <= 7 && s.depth_write <= 1 && s.early_depth <= 1 &&
           s.alpha_compare[0] <= 7 && s.alpha_compare[1] <= 7 && s.alpha_op <= 3;
}

// A desc's texture writes: NULL only with none, each of a node of the model, a list Ginja has and an index a texture
// parameter holds.
bool valid_writes(const sl_ninja_texture_write* writes, uint32_t count, size_t nodes) {
    if (!writes)
        return count == 0;
    for (uint32_t i = 0; i < count; ++i) {
        const sl_ninja_texture_write& w = writes[i];
        if (w.node >= nodes || (w.record >> 16) > 1 || (w.flags & ~known_write_flags) != 0 || w.texture > 0x1FFF ||
            (!(w.flags & SL_NINJA_TEXTURE_WRITE_INDEX) && w.texture != 0))
            return false;
    }
    return true;
}

bool valid_ginja(const sl_ninja_model& model, const sl_ninja_ginja_desc& d) {
    const uint32_t fog_function = d.fog & 7u;
    return d.matrices && d.matrix_count == model.nodes.size() && d.texture_matrix_count <= texture_matrices &&
           (d.texture_matrices || d.texture_matrix_count == 0) && (d.textures || d.texture_count == 0) &&
           (d.lights || d.light_count == 0) && d.light_count <= SL_COMBINER_MAX_LIGHTS && d.cull <= SL_GX_CULL_ALL &&
           d.fog <= (SL_FOG_ORTHO | SL_FOG_REVEXP2) && fog_function != 1 && fog_function != 3 && d.fog_range <= 1 &&
           (d.lists & ~known_lists) == 0 && (d.flags & ~known_flags) == 0 &&
           (d.ginja_flags & ~known_ginja_flags) == 0 && valid_start(d.start) &&
           valid_uv_offsets(d.uv_offsets, d.uv_offset_count, model.nodes.size()) &&
           valid_writes(d.texture_writes, d.texture_write_count, model.nodes.size()) &&
           valid_motion(d.motion_frame, d.motion_frames) && valid_swap(d.swapped, d.ras_swap, d.texture_swap) &&
           valid_indirects(d.indirects, d.indirect_count, d.stage_indirects, d.stage_indirect_count,
                           d.indirect_scale_exp);
}

// GX's normal matrix for an eye-space matrix m, as a motion walk loads it, in world space: the view's inverse
// rotation times m's inverse transpose; zero when m has no inverse.
sl_mat34 normal_matrix(const sl_mat34& inverse_view, const sl_mat34& m) {
    sl_mat34 inv;
    sl_mat34 q = {};
    if (invert(m, inv))
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                q.m[i][j] = inv.m[j][i];
    sl_mat34 rotation = inverse_view;
    rotation.m[0][3] = rotation.m[1][3] = rotation.m[2][3] = 0.0f;
    return multiply(rotation, q);
}

// load_ginja_model_matrices' texture matrix 4 for an eye-space matrix m: m's inverse transpose scaled by -0.5 in s
// and t and moved by 0.5, q 1. PSMTXInverse leaves the matrix unset when m has none: zero here.
sl_mat34 environment_of(const sl_mat34& m) {
    sl_mat34 inv;
    sl_mat34 e = {{{0, 0, 0, 0.5f}, {0, 0, 0, 0.5f}, {0, 0, 0, 1}}};
    if (invert(m, inv))
        for (int i = 0; i < 2; ++i)
            for (int j = 0; j < 3; ++j)
                e.m[i][j] = -0.5f * inv.m[j][i];
    return e;
}

} // namespace

// Given stages and generators, by stage and coordinate.
bool given_stages(const sl_ninja_ginja_stage* stages, uint32_t stage_count, const sl_ninja_ginja_texgen* texgens,
                  uint32_t texgen_count, Given& given) {
    if (stage_count > SL_COMBINER_MAX_STAGES || texgen_count > SL_COMBINER_MAX_TEXGENS || (!stages && stage_count) ||
        (!texgens && texgen_count))
        return false;
    for (uint32_t i = 0; i < stage_count; ++i) {
        const sl_ninja_ginja_stage& s = stages[i];
        if (s.stage >= SL_COMBINER_MAX_STAGES || given.stages[s.stage] || (s.texcoord > 7 && s.texcoord != gx_null) ||
            (s.texture_map > 7 && s.texture_map != gx_null) || (s.channel > 8 && s.channel != gx_null) ||
            s.mode > SL_NINJA_TEV_PASSCLR)
            return false;
        given.stages[s.stage] = &s;
        if (s.texture_map != gx_null && s.texture.texture.id != 0 && !given.maps[s.texture_map])
            given.maps[s.texture_map] = &s.texture;
    }
    for (uint32_t i = 0; i < texgen_count; ++i) {
        const sl_ninja_ginja_texgen& t = texgens[i];
        uint32_t k = 10; // GX_IDENTITY, as a kind 10 word names it
        if (t.matrix != gx_identity) {
            if (t.matrix < gx_texmtx0 || (t.matrix - gx_texmtx0) % 3 != 0 || (t.matrix - gx_texmtx0) / 3 >= 10)
                return false;
            k = (t.matrix - gx_texmtx0) / 3u;
        }
        const uint32_t word = static_cast<uint32_t>(t.texcoord) << 16 | static_cast<uint32_t>(t.function) << 12 |
                              static_cast<uint32_t>(t.source) << 4 | k;
        if (t.texcoord > 7 || t.function > 10 || t.source > 20 || !texgen_valid(word) ||
            (given.texgen_set & (1u << t.texcoord)))
            return false;
        given.texgens[t.texcoord] = word;
        given.texgen_set = static_cast<uint8_t>(given.texgen_set | 1u << t.texcoord);
    }
    return true;
}

// GXSetTexCoordGen2 leaves a function past GX_TG_SRTG regular, of the position's x and y.
void texgen_of(uint32_t word, bool environment, uint32_t texture_matrix_count, uint8_t out[5], uint8_t& matrix) {
    const uint32_t func = texgen_func(word), src = texgen_source(word), k = word & 0xF;
    out[0] = SL_TEXGEN_MATRIX;
    out[1] = out[2] = out[3] = out[4] = 0;
    matrix = matrix_identity;
    if (func >= 2 && func <= 9) { // GX_TG_BUMP0 to GX_TG_BUMP7 of GX_TG_TEXCOORD0 to GX_TG_TEXCOORD6
        out[0] = SL_TEXGEN_EMBOSS;
        out[1] = static_cast<uint8_t>(src - 12);
        out[4] = static_cast<uint8_t>(func - 2);
        return;
    }
    if (func == 10) { // GX_TG_SRTG
        out[0] = src == 19 ? SL_TEXGEN_COLOR0 : SL_TEXGEN_COLOR1;
        return;
    }
    if (func <= 1) {
        out[2] = func == 0; // GX_TG_MTX3x4
        if (src <= 3) {     // GX_TG_POS, GX_TG_NRM, GX_TG_BINRM, GX_TG_TANGENT keep their z
            static constexpr uint8_t sources[4] = {SL_TEXGEN_FROM_POSITION, SL_TEXGEN_FROM_NORMAL,
                                                   SL_TEXGEN_FROM_BINORMAL, SL_TEXGEN_FROM_TANGENT};
            out[1] = sources[src];
            out[3] = 1;
        } else if (src <= 11) { // GX_TG_TEX0 to GX_TG_TEX7
            out[1] = static_cast<uint8_t>(SL_TEXGEN_FROM_TEXCOORD0 + (src - 4));
        } else { // GX_TG_COLOR0 and GX_TG_COLOR1, whose row is color 0's
            out[1] = SL_TEXGEN_FROM_COLOR;
        }
    }
    if (environment && k == environment_matrix)
        matrix = matrix_environment;
    else if (k < texture_matrix_count) // 10 is GX_IDENTITY
        matrix = static_cast<uint8_t>(1 + k);
}

int16_t indirect_entry(float x) {
    const double v = 1024.0 * static_cast<double>(x);
    int64_t i = 0;
    if (v >= 2147483647.0)
        i = 2147483647;
    else if (v <= -2147483648.0)
        i = -2147483648LL;
    else if (v == v)
        i = static_cast<int64_t>(v);
    const int32_t low = static_cast<int32_t>(static_cast<uint64_t>(i) & 0x7FFu);
    return static_cast<int16_t>((low ^ 0x400) - 0x400);
}

bool valid_indirects(const sl_ninja_indirect_stage* indirects, uint32_t indirect_count,
                     const sl_ninja_tev_indirect* uses, uint32_t use_count, const int8_t (&exps)[3]) {
    if (indirect_count > SL_COMBINER_MAX_INDIRECTS || use_count > SL_COMBINER_MAX_STAGES ||
        (!indirects && indirect_count) || (!uses && use_count))
        return false;
    for (uint32_t i = 0; i < indirect_count; ++i) {
        const sl_ninja_indirect_stage& n = indirects[i];
        if (n.texcoord > 7 || n.texture_map > 7 || n.scale_s > 8 || n.scale_t > 8)
            return false;
    }
    uint32_t used = 0;
    for (uint32_t i = 0; i < use_count; ++i) {
        const sl_ninja_tev_indirect& u = uses[i];
        // GX_ITM_OFF, GX_ITM_0 to 2, GX_ITM_S0 to S2 and GX_ITM_T0 to T2.
        const bool matrix = u.matrix <= 11 && u.matrix != 4 && u.matrix != 8;
        if (u.stage >= SL_COMBINER_MAX_STAGES || (used & (1u << u.stage)) || u.ind_stage > 3 || u.format > 3 ||
            u.bias > 7 || !matrix || u.wrap_s > 6 || u.wrap_t > 6 || u.add_prev > 1 || u.utc_lod > 1 ||
            u.bump_alpha > 3)
            return false;
        used |= 1u << u.stage;
    }
    for (const int8_t e : exps)
        if (e < -17 || e > 14)
            return false;
    return true;
}

bool stage_uses(const sl_ninja_tev_indirect* uses, uint32_t use_count, uint32_t stage_count, uint8_t (&out)[16][8]) {
    bool used = false;
    for (uint32_t i = 0; i < use_count; ++i) {
        const sl_ninja_tev_indirect& u = uses[i];
        if (u.stage >= stage_count)
            continue;
        const uint8_t fields[8] = {u.ind_stage, u.format, u.bias,   u.bump_alpha,
                                   u.matrix,    u.wrap_s, u.wrap_t, u.add_prev};
        std::memcpy(out[u.stage], fields, sizeof fields);
        for (const uint8_t f : fields)
            used = used || f != 0;
    }
    return used;
}

void indirect_values(const float (&matrices)[3][2][3], const int8_t (&exps)[3], sl_combiner_params& p) {
    for (uint32_t m = 0; m < 3; ++m) {
        for (uint32_t r = 0; r < 2; ++r)
            for (uint32_t c = 0; c < 3; ++c)
                p.ind_matrix[m][r][c] = indirect_entry(matrices[m][r][c]);
        p.ind_scale_exp[m] = exps[m];
    }
}

// The combiner and material a Ginja key draws with: GXInit's state where Ginja sets none.
void describe(const GinjaKey& k, sl_combiner_desc& c, sl_material_desc& m) {
    c = sl_combiner_desc{};
    c.stage_count = k.stage_count;
    for (uint32_t i = 0; i < k.stage_count; ++i) {
        sl_combiner_stage& s = c.stages[i];
        const uint8_t* from = k.stages[i];
        // GXSetTevOp: stage 0 reads the rasterized colour, the stages after it the previous stage's.
        const uint8_t carg = i == 0 ? SL_CC_RASC : SL_CC_CPREV, aarg = i == 0 ? SL_CA_RASA : SL_CA_APREV;
        uint8_t cc[4] = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, carg}; // GX_PASSCLR
        uint8_t ca[4] = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, aarg};
        switch (from[3]) {
        case key_modulate:
            cc[1] = SL_CC_TEXC, cc[2] = carg, cc[3] = SL_CC_ZERO;
            ca[1] = SL_CA_TEXA, ca[2] = aarg, ca[3] = SL_CA_ZERO;
            break;
        case key_decal: // the texture over the colour before by its alpha; the alpha before
            cc[0] = carg, cc[1] = SL_CC_TEXC, cc[2] = SL_CC_TEXA, cc[3] = SL_CC_ZERO;
            break;
        case key_blend: // the colour before towards white by the texture's colour; alpha as MODULATE
            cc[0] = carg, cc[1] = SL_CC_ONE, cc[2] = SL_CC_TEXC, cc[3] = SL_CC_ZERO;
            ca[1] = SL_CA_TEXA, ca[2] = aarg, ca[3] = SL_CA_ZERO;
            break;
        case key_replace:
            cc[3] = SL_CC_TEXC;
            ca[3] = SL_CA_TEXA;
            break;
        default: break;
        }
        s.color = {cc[0], cc[1], cc[2], cc[3], SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
        s.alpha = {ca[0], ca[1], ca[2], ca[3], SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
        s.texture = from[0];
        s.texcoord = from[1];
        s.channel = from[2];
        s.konst_color = SL_KCSEL_1_4;
        s.konst_alpha = SL_KCSEL_1;
    }
    static constexpr uint8_t swaps[4][4] = {{0, 1, 2, 3}, {0, 0, 0, 3}, {1, 1, 1, 3}, {2, 2, 2, 3}};
    std::memcpy(c.swap, swaps, sizeof c.swap);
    apply_swap(k.swap, c);
    c.alpha_test = k.alpha_test;
    std::memcpy(c.alpha_comp, k.alpha_comp, sizeof c.alpha_comp);
    std::memcpy(c.alpha_ref, k.alpha_ref, sizeof c.alpha_ref);
    c.alpha_op = k.alpha_op;
    c.fog = k.fog;
    c.fog_range = k.fog_range;
    c.write = k.write;
    c.early_depth = k.early;
    c.texgen_count = k.texgen_count;
    for (uint32_t i = 0; i < k.texgen_count; ++i) {
        const uint8_t* from = k.texgens[i];
        c.texgens[i] = {from[0], from[1], from[2], from[3], 0, from[4]};
    }
    c.channel_count = k.channel_count;
    // set_ginja_channel_ctrl: each colour channel lit as the word says, its alpha channel unlit.
    for (int i = 0; i < 2; ++i) {
        c.lighting[i] = {k.lit, k.material_source, k.ambient_source, k.lights, SL_DIFFUSE_CLAMP, SL_ATTENUATION_NONE};
        c.lighting[2 + i] = {0, k.material_source, k.ambient_source, 0, SL_DIFFUSE_CLAMP, SL_ATTENUATION_NONE};
    }
    m = sl_material_desc{};
    m.struct_size = sizeof m;
    m.cull = static_cast<sl_cull>(k.cull);
    // The indirect stages: none here, an indirect key's where the game gives them (describe(IndirectKey)).
    m.flags = k.flags | SL_MATERIAL_INDIRECT_STATED;
    m.debug_name = "ninja ginja";
    m.combiner = &c;
    m.depth_compare = static_cast<sl_depth_compare>(k.depth_compare);
    m.blend = static_cast<sl_blend>(k.blend);
    m.blend_equation = {k.equation[0], k.equation[1], k.equation[2], k.equation[3], k.equation[4], k.equation[5]};
}

// The combiner and material an indirect key draws with: its Ginja key's, with its lookups and each stage's use of
// one. A stage's zero use is GXSetTevDirect's.
void describe(const IndirectKey& k, sl_combiner_desc& c, sl_material_desc& m) {
    describe(k.base, c, m);
    c.indirect_count = k.indirect_count;
    for (uint32_t i = 0; i < k.indirect_count; ++i) {
        const uint8_t* from = k.indirects[i];
        c.indirects[i] = {from[0], from[1], from[2], from[3]};
    }
    for (uint32_t i = 0; i < c.stage_count; ++i) {
        const uint8_t* from = k.stage_indirects[i];
        c.stages[i].indirect = {from[0], from[1], from[2], from[3], from[4], from[5], from[6], from[7]};
    }
    m.debug_name = "ninja indirect";
}

} // namespace sonar::ninja

void sl_ninja_ginja_state_default(sl_ninja_ginja_state* out) {
    if (!out)
        return;
    *out = sl_ninja_ginja_state{};
    std::memset(out->material, 0xFF, sizeof out->material);
    out->texture = -1;
    out->wrap_s = out->wrap_t = SL_GX_REPEAT;
    out->blend_mode = SL_GX_BM_NONE;
    out->blend_source = SL_GX_BL_SRCALPHA;
    out->blend_destination = SL_GX_BL_INVSRCALPHA;
    out->logic_op = SL_GX_LO_CLEAR;
    out->depth_test = 1;
    out->depth_compare = SL_GX_LEQUAL;
    out->depth_write = 1;
    out->early_depth = 1;
    out->alpha_compare[0] = out->alpha_compare[1] = SL_GX_ALWAYS;
    out->alpha_op = SL_GX_AOP_AND;
}

sl_result sl_ninja_draw_ginja(sl_ninja_draw* draw, sl_frame* frame, sl_view view, const sl_ninja_model* model,
                              const sl_ninja_ginja_desc* desc, sl_ninja_ginja_result* result) {
    using namespace sonar::ninja;
    if (!draw || !frame || !model || !desc)
        return SL_ERROR_INVALID_ARGUMENT;
    sl_ninja_ginja_desc scratch;
    if (!(desc = SL_SIZED_READ_GROWN(sl_ninja_ginja_desc, drawn_nodes, desc, &scratch)) ||
        (result && !SL_SIZED_CHECK_GROWN(sl_ninja_ginja_result, hidden_sections, result)) || !model->ginja ||
        !valid_ginja(*model, *desc))
        return SL_ERROR_INVALID_ARGUMENT;
    const sl_ninja_ginja_desc& d = *desc;
    static constexpr Given empty_given{};
    Given local_given;
    const bool has_given = (d.stage_count != 0 || d.texgen_count != 0 || d.indirect_count != 0);
    if (has_given && !given_of(d, local_given))
        return SL_ERROR_INVALID_ARGUMENT;
    const Given& given = has_given ? local_given : empty_given;
    sl_mat34 inverse = identity;
    if (d.view) {
        if (draw->has_cached_view && std::memcmp(&draw->cached_view, d.view, sizeof(sl_mat34)) == 0) {
            inverse = draw->cached_view_inv;
        } else {
            if (!invert(*d.view, inverse))
                return SL_ERROR_INVALID_ARGUMENT;
            draw->cached_view = *d.view;
            draw->cached_view_inv = inverse;
            draw->has_cached_view = true;
        }
    }
    const Ginja& g = *model->ginja;
    const bool shadow = (d.ginja_flags & SL_NINJA_GINJA_SHADOW) != 0;
    // Through the queue (draw_ginja_model_with_motion), a motion walk loads each node's matrix as its normal matrix
    // and its environment matrix, as the static walk does, and nothing resets GX after it.
    const bool queued = (d.ginja_flags & SL_NINJA_GINJA_QUEUED) != 0;
    const bool motion = (model->flags & SL_NINJA_COMPILE_MOTION) && !(model->flags & SL_NINJA_COMPILE_MODEL) && !queued;
    const bool environment = (d.flags & SL_NINJA_DRAW_ENVIRONMENT) && !motion;

    // The run the lists pick: draw_ginja_model_lists runs the primary list under bit 1, then the secondary under
    // either bit but in the shadow pass.
    const sonar::Vector<Visit>* run = nullptr;
    if (shadow)
        run = d.lists & SL_NINJA_LISTS_PRIMARY ? &g.visits[static_cast<uint32_t>(GinjaRun::shadow)] : nullptr;
    else if (d.lists & SL_NINJA_LISTS_PRIMARY)
        run = &g.visits[static_cast<uint32_t>(GinjaRun::both)];
    else if (d.lists == SL_NINJA_LISTS_SECONDARY)
        run = &g.visits[static_cast<uint32_t>(GinjaRun::secondary)];
    const auto grow = [](auto& vec, size_t n) { return vec.size() >= n || vec.resize(n); };
    const uint32_t visit_count = run ? static_cast<uint32_t>(run->size()) : 0;
    if (!grow(draw->visits, visit_count))
        return SL_ERROR_OUT_OF_MEMORY;

    sl_ninja_ginja_result out{};
    out.struct_size = sizeof out;
    Gx gx = gx_of(d.start);
    // The node each write is kept under: the uv offsets', then the texture writes'.
    if (!grow(draw->written_nodes, size_t{d.uv_offset_count} + d.texture_write_count))
        return SL_ERROR_OUT_OF_MEMORY;
    for (uint32_t i = 0; i < d.uv_offset_count; ++i)
        draw->written_nodes[i] = written_node(*model, d.uv_offsets[i].node);
    for (uint32_t i = 0; i < d.texture_write_count; ++i)
        draw->written_nodes[d.uv_offset_count + i] = written_node(*model, d.texture_writes[i].node);
    const uint32_t* const written = draw->written_nodes.data() + d.uv_offset_count;
    Cache last = cache_of(nullptr, d, written, shadow);
    const uint8_t cull = core_cull(d.cull);
    const uint8_t fog = shadow ? static_cast<uint8_t>(SL_FOG_NONE) : d.fog;
    const Swap swap = swap_of(d.swapped, d.ras_swap, d.texture_swap);
    const uint32_t both = d.lists == known_lists ? pass_both : 0;
    // The stages that take a use of an indirect stage, which only a draw with indirect stages reads.
    uint32_t use_mask = 0;
    for (uint32_t i = 0; d.indirect_count != 0 && i < d.stage_indirect_count; ++i) {
        const sl_ninja_tev_indirect& u = d.stage_indirects[i];
        if ((u.ind_stage | u.format | u.bias | u.bump_alpha | u.matrix | u.wrap_s | u.wrap_t | u.add_prev) != 0)
            use_mask |= 1u << u.stage;
    }
    uint32_t drawn_count = 0;
    for (uint32_t vi = 0; vi < visit_count; ++vi) {
        const Visit& v = (*run)[vi];
        const Snapshot& n = g.snapshots[v.snapshot];
        if (!node_drawn(d.drawn_nodes, v.node)) { // the console runs no list of a node its walk does not draw
            out.hidden_sections += v.count;
            continue;
        }
        const Cache c = cache_of(&n, d, written, shadow);
        last = c;
        const bool skip = apply_mode(gx, c, d, shadow, (v.list == 0 ? pass_primary : pass_secondary) | both);
        if (v.count == 0)
            continue;
        if ((skip && !both) || d.cull == SL_GX_CULL_ALL) {
            out.passed_over += v.count;
            continue;
        }
        if (!(n.set & snapshot_counts) || !counts_valid(n.counts)) // the compile counted it
            continue;
        GinjaKey key{};
        bool logic = false;
        const Outcome outcome = blend_depth(gx, key, logic);
        if (outcome == Outcome::never) {
            out.passed_over += v.count;
            continue;
        }
        if (outcome == Outcome::nothing)
            continue;
        GinjaVisitDraw& vd = draw->visits[drawn_count];
        vd.key = key;
        vd.visit = vi;
        vd.material = sl_material{};
        vd.params = sl_combiner_params{};
        std::memset(vd.matrices, 0, sizeof vd.matrices);
        vd.binding_count = 0;
        vd.texture_xform_count = 0;
        vd.lights = 0;
        vd.indirect = 0;
        GinjaKey& k = vd.key;

        // The channels, stages and generators the record's parameters set.
        const uint32_t f = n.counts;
        k.channel_count = static_cast<uint8_t>(f & 3);
        k.texgen_count = static_cast<uint8_t>((f >> 4) & 0xF);
        k.stage_count = static_cast<uint8_t>((f >> 16) & 0xF);
        // set_ginja_channel_counts under the render flag 0x80000: the post counts after the record's.
        const bool extra = (d.flags & SL_NINJA_DRAW_EXTRA_STAGES) != 0;
        const bool added = extra && (d.extra_stage_count != 0 || d.extra_texgen_count != 0) &&
                           k.stage_count + d.extra_stage_count <= SL_COMBINER_MAX_STAGES &&
                           k.texgen_count + d.extra_texgen_count <= SL_COMBINER_MAX_TEXGENS;
        if (added) {
            k.stage_count = static_cast<uint8_t>(k.stage_count + d.extra_stage_count);
            k.texgen_count = static_cast<uint8_t>(k.texgen_count + d.extra_texgen_count);
        }
        if (k.channel_count != 0) {
            if (shadow) { // unlit, both colours from the registers
                k.ambient_source = k.material_source = SL_CHANNEL_FROM_REGISTER;
            } else {
                k.lit = !(f & channel_unlit);
                k.ambient_source = f & channel_ambient_vtx ? SL_CHANNEL_FROM_VERTEX : SL_CHANNEL_FROM_REGISTER;
                k.material_source = (d.flags & (SL_NINJA_DRAW_MATERIAL_COLOR | SL_NINJA_DRAW_MATERIAL_ADD)) ||
                                            !(f & channel_material_vtx)
                                        ? SL_CHANNEL_FROM_REGISTER
                                        : SL_CHANNEL_FROM_VERTEX;
                k.lights = k.lit ? static_cast<uint8_t>(d.light_mask & 0xFF) : 0;
            }
        }

        // Each stage's texture: a binding per texture map, the first stage to sample it making it. The map's texture: a
        // texture parameter's of the draw, else the game's, else the start's; false for none.
        int8_t map_binding[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
        const auto bind = [&](uint32_t map) {
            if (map_binding[map] >= 0)
                return true;
            if (!(map < 4 && (n.map_set & (1u << map))) && given.maps[map]) {
                vd.bindings[vd.binding_count] = *given.maps[map];
            } else {
                if (map >= 4) // no parameter binds it
                    return false;
                int32_t index = -1;
                uint8_t wrap_s = 1, wrap_t = 1;
                if (n.map_set & (1u << map)) {
                    const uint32_t w = map_word(n, map, d, written);
                    index = static_cast<int32_t>(w & 0x1FFF);
                    wrap_s = static_cast<uint8_t>((w >> 18) & 3);
                    wrap_t = static_cast<uint8_t>((w >> 16) & 3);
                } else if (map == d.start.texture_map) {
                    index = d.start.texture;
                    wrap_s = d.start.wrap_s;
                    wrap_t = d.start.wrap_t;
                }
                if (index < 0 || static_cast<uint32_t>(index) >= d.texture_count || d.textures[index].texture.id == 0)
                    return false;
                const sl_ninja_draw_texture& t = d.textures[index];
                sl_texture_binding& b = vd.bindings[vd.binding_count];
                b.texture = t.texture;
                sl_ninja_sampler(&t.info, wrap_s, wrap_t, &b.sampler);
            }
            map_binding[map] = static_cast<int8_t>(vd.binding_count++);
            return true;
        };
        bool missing = false;
        for (uint32_t s = 0; s < k.stage_count && !missing; ++s) {
            uint8_t* st = k.stages[s];
            st[0] = SL_COMBINER_NO_TEXTURE;
            uint32_t map = stage_null;
            if (n.stage_set & (1u << s)) { // set_ginja_tev_order: MODULATE of a map, PASSCLR of none
                const uint32_t p = n.stages[s];
                const uint32_t coord = (p >> 8) & 0xF;
                map = (p >> 4) & 0xF;
                st[1] = static_cast<uint8_t>(coord == stage_null ? 0 : coord);
                st[2] = stage_channel[p & 0xF];
                st[3] = map != stage_null ? key_modulate : key_passclr;
            } else if (const sl_ninja_ginja_stage* gs = given.stages[s]) { // the game's own
                st[1] = static_cast<uint8_t>(gs->texcoord == gx_null ? 0 : gs->texcoord);
                st[2] = gs->channel == gx_null ? static_cast<uint8_t>(SL_COLOR_ZERO) : stage_channel[gs->channel];
                st[3] = mode_key[gs->mode];
                if (gs->texture_map != gx_null && st[3] != key_passclr)
                    map = gs->texture_map;
            } else { // GXInit's order
                st[2] = SL_COLOR0A0;
                continue;
            }
            if (map == stage_null)
                continue;
            if (map >= 8 || !bind(map)) { // no GX map, or no texture at it
                missing = true;
                break;
            }
            st[0] = static_cast<uint8_t>(map_binding[map]);
        }
        // The desc's indirect stages, where a stage of the record takes a use of one: each its map's texture.
        if (!missing && (use_mask & ((1u << k.stage_count) - 1u)) != 0) {
            vd.indirect = 1;
            for (uint32_t i = 0; i < d.indirect_count && !missing; ++i) {
                missing = !bind(d.indirects[i].texture_map);
                vd.indirect_bindings[i] = static_cast<uint8_t>(map_binding[d.indirects[i].texture_map]);
            }
        }
        if (missing) {
            out.missing_textures += v.count;
            continue;
        }
        bool emboss = false;
        for (uint32_t t = 0; t < k.texgen_count; ++t) {
            uint8_t* gen = k.texgens[t];
            const bool own = (n.texgen_set & (1u << t)) != 0;
            if (!own && !(given.texgen_set & (1u << t))) { // GXInit's: GX_TG_MTX2x4 of GX_TG_TEX0 + t, GX_IDENTITY
                gen[0] = SL_TEXGEN_MATRIX;
                gen[1] = static_cast<uint8_t>(SL_TEXGEN_FROM_TEXCOORD0 + t);
                continue;
            }
            texgen_of(own ? n.texgens[t] : given.texgens[t], environment, d.texture_matrix_count, gen, vd.matrices[t]);
            emboss = emboss || gen[0] == SL_TEXGEN_EMBOSS;
        }

        // The alpha test, off where it keeps every fragment; early depth where it can drop one that writes depth.
        if (!keeps_all_alpha(gx)) {
            k.alpha_test = 1;
            std::memcpy(k.alpha_comp, gx.alpha_compare, sizeof k.alpha_comp);
            std::memcpy(k.alpha_ref, gx.alpha_reference, sizeof k.alpha_ref);
            k.alpha_op = gx.alpha_op;
        }
        k.early = gx.early && gx.depth_test && gx.depth_write && k.alpha_test;
        k.fog = fog;
        k.fog_range = fog != SL_FOG_NONE ? d.fog_range : 0;
        k.cull = cull;
        k.swap = swap;
        vd.lights = k.lights != 0 || emboss;

        sl_combiner_params& p = vd.params;
        if (d.params && !shadow) {
            p.fog_a = d.params->fog_a;
            p.fog_c = d.params->fog_c;
            p.fog_b_magnitude = d.params->fog_b_magnitude;
            std::memcpy(p.fog_range_k, d.params->fog_range_k, sizeof p.fog_range_k);
            p.fog_range_center = d.params->fog_range_center;
            std::memcpy(p.fog_color, d.params->fog_color, sizeof p.fog_color);
            p.fog_b_shift = d.params->fog_b_shift;
        }
        std::memcpy(p.ambient, d.ambient, sizeof p.ambient);
        std::memcpy(p.material[0], c.material, sizeof p.material[0]);
        std::memcpy(p.material[1], d.material1, sizeof p.material[1]);
        if (vd.indirect) {
            indirect_values(d.indirect_matrices, d.indirect_scale_exp, p);
            // GX's scale of each coordinate (__GXSetSUTexRegs): the size of the map the last stage reading it reads,
            // else the last indirect stage's. A parameter's texture's size is its info's, a given map's the desc's.
            const auto map_size = [&](uint32_t map, uint16_t (&size)[2]) {
                int32_t index = -1;
                if (map < 4 && (n.map_set & (1u << map)))
                    index = static_cast<int32_t>(map_word(n, map, d, written) & 0x1FFF);
                else if (given.maps[map]) {
                    std::memcpy(size, d.map_sizes[map], sizeof size);
                    return;
                } else if (map == d.start.texture_map)
                    index = d.start.texture;
                size[0] = size[1] = 0;
                if (index >= 0 && static_cast<uint32_t>(index) < d.texture_count) {
                    const sl_ninja_texture_info& info = d.textures[index].info;
                    size[0] = static_cast<uint16_t>(std::min<uint32_t>(info.width, 0xFFFF));
                    size[1] = static_cast<uint16_t>(std::min<uint32_t>(info.height, 0xFFFF));
                }
            };
            uint16_t sizes[8][2] = {};
            for (uint32_t i = 0; i < d.indirect_count; ++i)
                map_size(d.indirects[i].texture_map, sizes[d.indirects[i].texcoord]);
            for (uint32_t s = 0; s < k.stage_count; ++s) {
                uint32_t coord = gx_null, map = gx_null;
                if (n.stage_set & (1u << s)) {
                    coord = (n.stages[s] >> 8) & 0xF;
                    map = (n.stages[s] >> 4) & 0xF;
                } else if (const sl_ninja_ginja_stage* gs = given.stages[s]) {
                    coord = gs->texcoord;
                    map = gs->texture_map;
                }
                if (coord < 8 && map < 8)
                    map_size(map, sizes[coord]);
            }
            for (uint32_t t = 0; t < 8; ++t)
                if (sizes[t][0] != 0 && sizes[t][1] != 0) {
                    p.texcoord_size[t][0] = sizes[t][0];
                    p.texcoord_size[t][1] = sizes[t][1];
                }
        }

        ++drawn_count;
        out.sections += v.count;
        out.logic_blends += logic ? v.count : 0u;
        out.extra_stages += extra && !added ? v.count : 0u;
        out.extra_drawn += added ? v.count : 0u;
    }

    // What the draw leaves: the cache, GX's mode, and end_ginja_model_draw's reset after a motion or model draw not
    // drawn through the queue.
    sl_ninja_ginja_state& e = out.end;
    std::memcpy(e.material, last.material, sizeof e.material);
    e.texture = last.texture;
    e.texture_map = last.map;
    e.wrap_s = last.wrap_s;
    e.wrap_t = last.wrap_t;
    e.textured = last.textured;
    e.blend = static_cast<uint16_t>(last.blend);
    if ((model->flags & (SL_NINJA_COMPILE_MOTION | SL_NINJA_COMPILE_MODEL)) && !(d.flags & SL_NINJA_DRAW_ALPHA) &&
        !queued) {
        gx.early = 1;
        gx.z(1, SL_GX_LESS, 1);
        gx.alpha_greater(0);
    }
    e.blend_mode = gx.blend_mode;
    e.blend_source = gx.source;
    e.blend_destination = gx.destination;
    e.logic_op = gx.logic_op;
    e.depth_test = gx.depth_test;
    e.depth_compare = gx.depth_compare;
    e.depth_write = gx.depth_write;
    e.early_depth = gx.early;
    std::memcpy(e.alpha_compare, gx.alpha_compare, sizeof e.alpha_compare);
    std::memcpy(e.alpha_reference, gx.alpha_reference, sizeof e.alpha_reference);
    e.alpha_op = gx.alpha_op;

    const size_t section_count = model->counts.sections;
    if (section_count == 0) {
        if (result)
            SL_SIZED_WRITE_GROWN(sl_ninja_ginja_result, hidden_sections, result, out);
        return SL_OK;
    }
    if (!sl_render_is_initialized() || g.model.id == 0)
        return SL_ERROR_NOT_INITIALIZED;
    struct RenderHold {
        RenderHold() { sl_render_hold_begin(); }
        ~RenderHold() { sl_render_hold_end(); }
    } hold;

    const GinjaKey* last_key = nullptr;
    sl_material last_mat{};
    for (uint32_t di = 0; di < drawn_count; ++di) {
        GinjaVisitDraw& vd = draw->visits[di];
        if (vd.indirect) {
            IndirectKey ik;
            ik.base = vd.key;
            ik.indirect_count = static_cast<uint8_t>(d.indirect_count);
            for (uint32_t i = 0; i < d.indirect_count; ++i) {
                const sl_ninja_indirect_stage& in = d.indirects[i];
                const uint8_t fields[4] = {vd.indirect_bindings[i], in.texcoord, in.scale_s, in.scale_t};
                std::memcpy(ik.indirects[i], fields, sizeof fields);
            }
            stage_uses(d.stage_indirects, d.stage_indirect_count, vd.key.stage_count, ik.stage_indirects);
            vd.material = draw->material(ik);
        } else if (last_key && *last_key == vd.key) {
            vd.material = last_mat;
        } else {
            vd.material = draw->material(vd.key);
            last_key = &vd.key;
            last_mat = vd.material;
        }
        if (vd.material.id == 0)
            return sl_render_is_initialized() ? SL_ERROR_OUT_OF_MEMORY : SL_ERROR_NOT_INITIALIZED;
    }

    // The joints: each node's, in world space.
    const uint32_t nodes = d.matrix_count;
    if (!grow(draw->joints, nodes) || !grow(draw->environments, nodes) || !grow(draw->node_marks, nodes))
        return SL_ERROR_OUT_OF_MEMORY;
    for (uint32_t i = 0; i < nodes; ++i) {
        const sl_mat34 world = multiply(inverse, d.matrices[i]);
        draw->joints[i] = i == 0 ? sl_xform_set(frame, make_id(d.id, 0), &world, 0)
                                 : sl_xform_set_joint(frame, make_id(d.id, i), &world, draw->joints[0], 0);
        if (draw->joints[i].id == 0)
            return SL_ERROR_BUSY;
        draw->environments[i] = sl_xform{};
        draw->node_marks[i] = 0;
    }
    if (const sl_result phased =
            set_motion_phases(frame, draw->joints.data(), nodes, none, d.motion_frame, d.motion_frames);
        phased != SL_OK)
        return phased;

    // What the game's writes of texture coordinates move: each array's sum of the steps of the models that list it.
    const bool moves = d.uv_offset_count != 0 && g.uv_arrays != 0;
    if (moves) {
        if (!draw->uv_sums.resize(g.uv_arrays))
            return SL_ERROR_OUT_OF_MEMORY;
        for (UvSum& sum : draw->uv_sums)
            sum = UvSum{};
        for (uint32_t i = 0; i < d.uv_offset_count; ++i) {
            const sl_ninja_uv_offset& o = d.uv_offsets[i];
            for (const NodeUv& u : g.node_uvs) {
                if (u.node != draw->written_nodes[i])
                    continue;
                UvSum& sum = draw->uv_sums[u.array];
                sum.s = wrap16(sum.s, o.s);
                sum.t = wrap16(sum.t, o.t);
                sum.moved = true;
                sum.snap = sum.snap || (o.flags & SL_NINJA_UV_SNAP) != 0;
            }
        }
    }

    // The texture matrices and normal matrices the drawn visits read, each set once.
    sl_xform matrices[texture_matrices] = {};
    if (!grow(draw->sections, section_count))
        return SL_ERROR_OUT_OF_MEMORY;
    for (size_t i = 0; i < section_count; ++i) {
        draw->sections[i] = sl_instance_section{};
        draw->sections[i].flags = SL_INSTANCE_SECTION_SKIP;
    }
    for (uint32_t di = 0; di < drawn_count; ++di) {
        GinjaVisitDraw& vd = draw->visits[di];
        const uint32_t vi = vd.visit;
        const Visit& v = (*run)[vi];
        uint8_t& marks = draw->node_marks[v.node];
        if (motion && vd.lights && !(marks & node_normal)) {
            const sl_mat34 normal = normal_matrix(inverse, d.matrices[v.node]);
            const sl_result r = sl_xform_set_normal(frame, draw->joints[v.node], &normal);
            if (r != SL_OK)
                return r;
            marks |= node_normal;
        }
        UvSum* sum =
            moves && v.uv_array != none && draw->uv_sums[v.uv_array].moved ? &draw->uv_sums[v.uv_array] : nullptr;
        uint32_t xform_count = 0;
        for (uint32_t t = 0; t < vd.key.texgen_count; ++t) {
            const uint8_t code = vd.matrices[t];
            const uint8_t* gen = vd.key.texgens[t];
            const bool moved = sum && gen[0] == SL_TEXGEN_MATRIX && gen[1] == SL_TEXGEN_FROM_TEXCOORD0;
            if (code == matrix_identity && !moved) {
                vd.texture_xforms[t] = sl_xform{};
                continue;
            }
            sl_xform x;
            if (moved) {
                // The write's steps before the generator's matrix: the coordinates are the compile's, never read
                // again. A generator through the identity shares its array's transform.
                const uint32_t flags = SL_XFORM_LERP | (sum->snap ? SL_XFORM_SNAP : 0u);
                const uint32_t own = 2 * nodes + texture_matrices;
                sl_mat34 shift = identity;
                const float unit = 1.0f / static_cast<float>(uint64_t{1} << v.uv_frac);
                shift.m[0][3] = static_cast<float>(sum->s) * unit;
                shift.m[1][3] = static_cast<float>(sum->t) * unit;
                if (code != matrix_identity) {
                    const sl_mat34 m = multiply(code == matrix_environment ? environment_of(d.matrices[v.node])
                                                                           : d.texture_matrices[code - 1u],
                                                shift);
                    x = sl_xform_set(frame, make_id(d.id, own + g.uv_arrays + vi * SL_COMBINER_MAX_TEXGENS + t), &m,
                                     flags);
                } else if (sum->shared.id != 0 && sum->frac == v.uv_frac) {
                    x = sum->shared;
                } else if (sum->shared.id == 0) {
                    x = sum->shared = sl_xform_set(frame, make_id(d.id, own + v.uv_array), &shift, flags);
                    sum->frac = v.uv_frac;
                } else { // the array read at another fraction
                    x = sl_xform_set(frame, make_id(d.id, own + g.uv_arrays + vi * SL_COMBINER_MAX_TEXGENS + t), &shift,
                                     flags);
                }
                if (x.id == 0)
                    return SL_ERROR_BUSY;
            } else if (code == matrix_environment) {
                if (!(marks & node_environment)) {
                    const sl_mat34 m = environment_of(d.matrices[v.node]);
                    draw->environments[v.node] =
                        sl_xform_set(frame, make_id(d.id, nodes + texture_matrices + v.node), &m, SL_XFORM_LERP);
                    if (draw->environments[v.node].id == 0)
                        return SL_ERROR_BUSY;
                    marks |= node_environment;
                }
                x = draw->environments[v.node];
            } else {
                const uint32_t k = code - 1u;
                if (matrices[k].id == 0) {
                    matrices[k] = sl_xform_set(frame, make_id(d.id, nodes + k), &d.texture_matrices[k], SL_XFORM_LERP);
                    if (matrices[k].id == 0)
                        return SL_ERROR_BUSY;
                }
                x = matrices[k];
            }
            vd.texture_xforms[t] = x;
            xform_count = t + 1;
        }
        vd.texture_xform_count = static_cast<uint8_t>(xform_count);
        constexpr uint8_t order_block_flags =
            SL_MATERIAL_NO_DEPTH_TEST | SL_MATERIAL_NO_DEPTH_WRITE | SL_MATERIAL_NO_COLOR_WRITE;
        const bool depth_order_ok = vd.key.depth_compare == SL_DEPTH_LESS ||
                                    (vd.key.depth_compare == SL_DEPTH_LEQUAL && vd.key.alpha_test != 0);
        const uint32_t section_flags = vd.key.blend == SL_BLEND_OPAQUE && vd.key.write == 0 &&
                                               (vd.key.flags & order_block_flags) == 0 && depth_order_ok
                                           ? SL_INSTANCE_SECTION_ORDER_INDEPENDENT
                                           : 0u;
        for (uint32_t i = 0; i < v.count; ++i) {
            sl_instance_section& is = draw->sections[g.visit_sections[v.first + i]];
            is.flags = section_flags;
            is.material = vd.material;
            is.combiner_params = &vd.params;
            is.textures = vd.binding_count ? vd.bindings : nullptr;
            is.texture_count = vd.binding_count;
            is.texture_xforms = xform_count ? vd.texture_xforms : nullptr;
            is.texture_xform_count = xform_count;
            if (vd.lights) {
                is.lights = d.lights;
                is.light_count = d.light_count;
            }
        }
    }

    sl_instance_desc instance{};
    instance.struct_size = sizeof instance;
    instance.model = g.model;
    instance.joints = draw->joints.data();
    instance.joint_count = nodes;
    instance.sections = draw->sections.data();
    instance.id = d.id;
    instance.cls = d.cls;
    instance.flags = d.draw_flags;
    const sl_result r = sl_frame_instance(frame, view, &instance);
    if (r != SL_OK)
        return r;
    if (result)
        SL_SIZED_WRITE_GROWN(sl_ninja_ginja_result, hidden_sections, result, out);
    return SL_OK;
}

namespace sonar::ninja {

bool make_ginja_meshes(sl_ninja_model& m) {
    Ginja& g = *m.ginja;
    m.textures.clear();
    for (const Snapshot& n : g.snapshots) {
        if ((n.set & snapshot_texture) && !m.textures.push_back(n.texture & 0x1FFFu))
            return false;
        for (uint32_t map = 0; map < 4; ++map)
            if ((n.map_set & (1u << map)) && !m.textures.push_back(n.maps[map] & 0x1FFFu))
                return false;
    }
    sort_textures(m.textures);
    if (g.sections.empty() || !g.layouts)
        return true;
#if defined(SL_PLATFORM_DREAMCAST)
    // Unlit static Ginja map geometry without normal/binormal/tangent texgens never reads normals on Dreamcast;
    // omitting the unused SL_VERTEX_NORMAL attribute saves 3 bytes/vertex in FixedSink::MeshEntry.
    bool ginja_needs_normals = false;
    for (const Snapshot& sn : g.snapshots) {
        if ((sn.set & snapshot_counts) && (sn.counts & 3u) != 0 && !(sn.counts & channel_unlit)) {
            ginja_needs_normals = true;
            break;
        }
        for (uint32_t t = 0; t < 8u; ++t) {
            if (sn.texgen_set & (1u << t)) {
                const uint32_t src = texgen_source(sn.texgens[t]);
                if (src >= 1u && src <= 3u) {
                    ginja_needs_normals = true;
                    break;
                }
            }
        }
        if (ginja_needs_normals)
            break;
    }
#endif
    uint32_t mesh_of[ginja_layouts] = {};
    for (uint32_t l = 0; l < ginja_layouts; ++l) {
        const Vector<uint32_t>& indices = g.layouts->layout_indices[l];
        if (indices.empty())
            continue;
        const uint32_t normals = l / 4;
        const bool color = (l & 2) != 0, texcoord = (l & 1) != 0;
        sl_vertex_attribute attributes[6];
        uint32_t attribute_count = 0;
        uint32_t stride = 0;
        const auto add = [&](uint32_t semantic, uint32_t format, uint32_t size) {
            attributes[attribute_count++] = sl_vertex_attribute{static_cast<sl_vertex_semantic>(semantic),
                                                                static_cast<sl_vertex_format>(format), stride};
            stride += size;
        };
        add(SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 12);
        if (normals >= 1) {
#if defined(SL_PLATFORM_DREAMCAST)
            if (ginja_needs_normals)
                add(SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 12);
            else
                stride += 12;
#else
            add(SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 12);
#endif
        }
        if (normals == 2) {
#if defined(SL_PLATFORM_DREAMCAST)
            if (ginja_needs_normals) {
                add(SL_VERTEX_BINORMAL, SL_VERTEX_FLOAT3, 12);
                add(SL_VERTEX_TANGENT, SL_VERTEX_FLOAT3, 12);
            } else {
                stride += 24;
            }
#else
            add(SL_VERTEX_BINORMAL, SL_VERTEX_FLOAT3, 12);
            add(SL_VERTEX_TANGENT, SL_VERTEX_FLOAT3, 12);
#endif
        }
        if (color)
            add(SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, 4);
        if (texcoord)
            add(SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 8);
        const auto vertex_count = static_cast<uint32_t>(g.layouts->layout_vertices[l].size() / stride);
        const auto index_count = static_cast<uint32_t>(indices.size());

        sl_mesh_desc mesh{};
        mesh.vertex_count = vertex_count;
        mesh.vertex_stride = stride;
        mesh.attributes = attributes;
        mesh.attribute_count = attribute_count;
        mesh.index_count = index_count;
        mesh.primitive = SL_PRIMITIVE_TRIANGLES;
        mesh.vertices = g.layouts->layout_vertices[l].data();
        mesh.debug_name = "ginja model";
        Vector<uint16_t> narrow;
        if (vertex_count <= 65536) {
            if (!narrow.resize(index_count))
                return false;
            for (uint32_t i = 0; i < index_count; ++i)
                narrow[i] = static_cast<uint16_t>(indices[i]);
            mesh.index_format = SL_INDEX_U16;
            mesh.indices = narrow.data();
        } else {
            mesh.index_format = SL_INDEX_U32;
            mesh.indices = indices.data();
        }
        const sl_mesh created = sl_mesh_create(&mesh);
        if (created.id == 0) {
            for (uint32_t i = 0; i < g.mesh_count; ++i)
                sl_mesh_release(g.meshes[i]);
            g.mesh_count = 0;
            return sl_render_is_initialized() ? false : true;
        }
        mesh_of[l] = g.mesh_count;
        g.meshes[g.mesh_count++] = created;
#if defined(SL_PLATFORM_CONSOLE)
        // Release this layout's source vertices/indices immediately before uploading the next layout so multi-layout
        // Ginja stage/boss models never hold duplicate source and packed geometry at peak.
        g.layouts->layout_vertices[l] = Vector<uint8_t>();
        g.layouts->layout_indices[l] = Vector<uint32_t>();
#endif
    }

    Vector<sl_model_section> sections;
    if (!sections.resize(g.sections.size()))
        return false;
    for (size_t i = 0; i < g.sections.size(); ++i) {
        const GinjaSection& from = g.sections[i];
        sl_model_section& s = sections[i];
        s.mesh = mesh_of[from.layout];
        s.range = sl_range{from.first_index, from.index_count};
        s.joints = g.node_ids.data() + from.node;
        s.joint_count = 1;
        s.color = sl_vec4{1.0f, 1.0f, 1.0f, 1.0f};
        s.cls = SL_DRAW_CLASS_UNKNOWN;
    }
    sl_model_desc model{};
    model.meshes = g.meshes;
    model.mesh_count = g.mesh_count;
    model.sections = sections.data();
    model.section_count = static_cast<uint32_t>(sections.size());
    model.joint_count = static_cast<uint32_t>(m.nodes.size());
    model.debug_name = "ginja model";
    g.model = sl_model_create(&model);
    if (g.model.id == 0 && sl_render_is_initialized()) {
        for (uint32_t i = 0; i < g.mesh_count; ++i)
            sl_mesh_release(g.meshes[i]);
        g.mesh_count = 0;
        return false;
    }
#if defined(SL_PLATFORM_CONSOLE)
    // Renderer::model_create() copied all section definitions and joint indices; release the duplicate vectors now.
    g.node_ids = Vector<uint32_t>();
    g.sections = Vector<GinjaSection>();
#endif
    return true;
}

void destroy_ginja(Ginja* ginja) {
    if (!ginja)
        return;
    if (ginja->layouts) {
        mem_delete(ginja->layouts);
        ginja->layouts = nullptr;
    }
    sl_model_release(ginja->model);
    for (uint32_t i = 0; i < ginja->mesh_count; ++i)
        sl_mesh_release(ginja->meshes[i]);
    mem_delete(ginja);
}

} // namespace sonar::ninja
