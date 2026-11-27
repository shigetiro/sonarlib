// SPDX-License-Identifier: GPL-3.0-or-later
// The Ginja draw: a compiled Ginja model recorded into a core frame as Ginja's draw draws it. The run the desc's lists
// pick is followed visit by visit. Each visit's snapshot of Ginja's cache gives its record's lighting channels, TEV
// stages, texture generators and textures; the GX blend and depth mode apply_ginja_material_params sets after the
// record's parameters, followed from desc.start through the visits before it, gives its blend, depth and alpha test,
// and whether draw_ginja_model_lists calls its display list. Each visit's sections draw through one material per
// distinct state. Joints take the console's eye-space matrices to core's world.
#include "draw.hpp"
#include "ginja.hpp"

#include <sonar/base/sized.h>
#include <sonar/fmt/gx/material.h>
#include <sonar/fmt/gx/texture.h>

#include <cstring>

namespace sonar::ninja {
namespace {

constexpr uint32_t known_flags = SL_NINJA_DRAW_ALPHA | SL_NINJA_DRAW_MATERIAL_COLOR | SL_NINJA_DRAW_MATERIAL_ADD |
                                 SL_NINJA_DRAW_NO_DEPTH_WRITE | SL_NINJA_DRAW_BLEND_OVERRIDE |
                                 SL_NINJA_DRAW_EXTRA_STAGES | SL_NINJA_DRAW_ENVIRONMENT | SL_NINJA_DRAW_DEPTH_ALWAYS |
                                 SL_NINJA_DRAW_BLEND_DEPTH;
constexpr uint32_t known_lists = SL_NINJA_LISTS_PRIMARY | SL_NINJA_LISTS_SECONDARY;
constexpr uint32_t known_ginja_flags = SL_NINJA_GINJA_SHADOW;
constexpr uint32_t texture_matrices = 10; // GX_TEXMTX0 to GX_TEXMTX9, which a generator's table names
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

// GXSetTevOrder's channels as core's: GX_COLOR0, GX_COLOR1, GX_ALPHA0, GX_ALPHA1, GX_COLOR0A0, GX_COLOR1A1,
// GX_COLOR_ZERO, GX_ALPHA_BUMP and GX_ALPHA_BUMPN, the rasterized colour each stage reads.
constexpr uint8_t stage_channel[9] = {SL_COLOR0A0, SL_COLOR1A1,   SL_COLOR0A0,   SL_COLOR1A1,   SL_COLOR0A0,
                                      SL_COLOR1A1, SL_COLOR_ZERO, SL_ALPHA_BUMP, SL_ALPHA_BUMPN};

// GX's depth compares as core's, for those other than NEVER and ALWAYS.
constexpr uint8_t depth_compare_of[8] = {SL_DEPTH_NEVER,   SL_DEPTH_LESS,   SL_DEPTH_EQUAL,  SL_DEPTH_LEQUAL,
                                         SL_DEPTH_GREATER, SL_DEPTH_NEQUAL, SL_DEPTH_GEQUAL, SL_DEPTH_LEQUAL};

// A logic op as Dolphin draws it without logic ops (BlendingState::ApproximateLogicOpWithBlending), by GX's numbers:
// whether it blends, whether by subtraction, and GX's factors, for alpha too; the rest draw opaque, the combiner
// writing 0, 255 or its value inverted. Only CLEAR, COPY, NOOP, INV, INVCOPY and SET are exact.
struct LogicApproximation {
    bool blend, subtract;
    uint8_t src, dst;
};
constexpr LogicApproximation logic_approximation[16] = {
    {false, false, SL_GX_BL_ONE, SL_GX_BL_ZERO},         // CLEAR (the combiner writes 0)
    {true, false, SL_GX_BL_COLOR, SL_GX_BL_ZERO},        // AND
    {true, true, SL_GX_BL_ONE, SL_GX_BL_INVCOLOR},       // REVAND
    {false, false, SL_GX_BL_ONE, SL_GX_BL_ZERO},         // COPY
    {true, true, SL_GX_BL_COLOR, SL_GX_BL_ONE},          // INVAND
    {true, false, SL_GX_BL_ZERO, SL_GX_BL_ONE},          // NOOP
    {true, false, SL_GX_BL_INVCOLOR, SL_GX_BL_INVCOLOR}, // XOR
    {true, false, SL_GX_BL_INVCOLOR, SL_GX_BL_ONE},      // OR
    {true, false, SL_GX_BL_INVCOLOR, SL_GX_BL_INVCOLOR}, // NOR
    {true, false, SL_GX_BL_INVCOLOR, SL_GX_BL_ZERO},     // EQUIV
    {true, false, SL_GX_BL_INVCOLOR, SL_GX_BL_ZERO},     // INV (the combiner writes 255)
    {true, false, SL_GX_BL_ONE, SL_GX_BL_INVDSTALPHA},   // REVOR
    {false, false, SL_GX_BL_ONE, SL_GX_BL_ZERO},         // INVCOPY (the combiner inverts)
    {true, false, SL_GX_BL_INVCOLOR, SL_GX_BL_ONE},      // INVOR
    {true, false, SL_GX_BL_INVCOLOR, SL_GX_BL_INVCOLOR}, // NAND
    {false, false, SL_GX_BL_ONE, SL_GX_BL_ZERO},         // SET (the combiner writes 255)
};

// The GX state apply_ginja_material_params sets.
struct Gx {
    uint8_t blend_mode = 0, source = 0, destination = 0, logic_op = 0;
    uint8_t depth_test = 0, depth_compare = 0, depth_write = 0, early = 0;
    uint8_t alpha_compare[2] = {}, alpha_reference[2] = {}, alpha_op = 0;

    void blend(uint32_t mode, uint32_t src, uint32_t dst, uint32_t op) {
        blend_mode = static_cast<uint8_t>(mode);
        source = static_cast<uint8_t>(src);
        destination = static_cast<uint8_t>(dst);
        logic_op = static_cast<uint8_t>(op & 15u); // GXSetBlendMode keeps 4 bits
    }
    void blend(uint32_t word) { blend((word & 0xC000u) >> 14, (word & 0x3800u) >> 11, (word & 0x700u) >> 8, word); }
    void z(uint8_t test, uint8_t compare, uint8_t write) {
        depth_test = test;
        depth_compare = compare;
        depth_write = write;
    }
    void alpha(uint8_t c0, uint8_t r0, uint8_t op, uint8_t c1, uint8_t r1) {
        alpha_compare[0] = c0;
        alpha_reference[0] = r0;
        alpha_op = op;
        alpha_compare[1] = c1;
        alpha_reference[1] = r1;
    }
    void alpha_greater(uint8_t reference) { // ginja_set_alpha_compare
        alpha(SL_GX_GREATER, reference, SL_GX_AOP_AND, SL_GX_ALWAYS, 0);
    }
};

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

// The cache after snapshot n's parameters, or desc.start's where no parameter of a kind ran.
Cache cache_of(const Snapshot* n, const sl_ninja_ginja_desc& d, bool shadow) {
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
        c.texture = static_cast<int32_t>(n->texture & 0x1FFF);
        c.map = static_cast<uint8_t>((n->texture >> 13) & 3);
        c.wrap_s = static_cast<uint8_t>((n->texture >> 18) & 3);
        c.wrap_t = static_cast<uint8_t>((n->texture >> 16) & 3);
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
    } else {
        const uint32_t w = n->material;
        const uint8_t bytes[4] = {static_cast<uint8_t>(w >> 24), static_cast<uint8_t>(w >> 16),
                                  static_cast<uint8_t>(w >> 8), static_cast<uint8_t>(w)};
        for (int i = 0; i < 4; ++i) { // set_ginja_material_color
            if (d.flags & SL_NINJA_DRAW_MATERIAL_COLOR)
                c.material[i] = quantize(d.material_color[i]);
            else if (d.flags & SL_NINJA_DRAW_MATERIAL_ADD)
                c.material[i] = quantize(static_cast<float>(bytes[i]) / 256.0f + d.material_color[i]);
            else
                c.material[i] = bytes[i];
        }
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

enum class Outcome : uint8_t { draws, never, nothing };

// The key's blend, writes and depth for GX's state: never when the depth test passes nothing, nothing when the draw
// changes nothing. logic: a logic op drawn as a blend close to it.
Outcome blend_depth(const Gx& gx, GinjaKey& k, bool& logic) {
    logic = false;
    bool keep = false;
    const auto custom = [&k](uint32_t s, uint32_t d, uint8_t op) {
        k.blend = SL_BLEND_CUSTOM;
        const uint8_t e[6] = {source_factor[s & 7], destination_factor[d & 7], op,
                              source_factor[s & 7], destination_factor[d & 7], op};
        std::memcpy(k.equation, e, sizeof k.equation);
    };
    if (gx.blend_mode == SL_GX_BM_BLEND) {
        if (gx.source == SL_GX_BL_ZERO && gx.destination == SL_GX_BL_ONE)
            keep = true;
        else
            custom(gx.source, gx.destination, SL_BLEND_OP_ADD);
    } else if (gx.blend_mode == SL_GX_BM_SUBTRACT) { // the destination minus the source, whatever the factors
        custom(SL_GX_BL_ONE, SL_GX_BL_ONE, SL_BLEND_OP_SUBTRACT);
    } else if (gx.blend_mode == SL_GX_BM_LOGIC) {
        const uint8_t op = gx.logic_op;
        if (op == SL_GX_LO_NOOP) {
            keep = true;
        } else {
            const LogicApproximation& l = logic_approximation[op];
            if (l.blend)
                custom(l.src, l.dst, l.subtract ? SL_BLEND_OP_SUBTRACT : SL_BLEND_OP_ADD);
            k.write = op == SL_GX_LO_CLEAR                       ? SL_COMBINER_WRITE_ZERO
                      : op == SL_GX_LO_SET || op == SL_GX_LO_INV ? SL_COMBINER_WRITE_ONES
                      : op == SL_GX_LO_INVCOPY                   ? SL_COMBINER_WRITE_INVERTED
                                                                 : SL_COMBINER_WRITE_VALUE;
            logic = l.blend && op != SL_GX_LO_INV;
        }
    }
    if (keep)
        k.flags |= SL_MATERIAL_NO_COLOR_WRITE | SL_MATERIAL_NO_ALPHA_WRITE;
    if (!gx.depth_test)
        k.flags |= SL_MATERIAL_NO_DEPTH_TEST | SL_MATERIAL_NO_DEPTH_WRITE;
    else if (gx.depth_compare == SL_GX_NEVER)
        return Outcome::never;
    else if (gx.depth_compare == SL_GX_ALWAYS)
        k.flags |= SL_MATERIAL_NO_DEPTH_TEST;
    else
        k.depth_compare = depth_compare_of[gx.depth_compare & 7];
    if (!gx.depth_write)
        k.flags |= SL_MATERIAL_NO_DEPTH_WRITE;
    if (keep && (k.flags & SL_MATERIAL_NO_DEPTH_WRITE))
        return Outcome::nothing;
    return Outcome::draws;
}

// Whether one comparison keeps, or drops, every alpha.
bool keeps_every(uint8_t compare, uint8_t reference) {
    return compare == SL_GX_ALWAYS || (compare == SL_GX_GEQUAL && reference == 0) ||
           (compare == SL_GX_LEQUAL && reference == 255);
}
bool drops_every(uint8_t compare, uint8_t reference) {
    return compare == SL_GX_NEVER || (compare == SL_GX_LESS && reference == 0) ||
           (compare == SL_GX_GREATER && reference == 255);
}

// Whether GX's alpha test keeps every fragment.
bool keeps_all_alpha(const Gx& gx) {
    const bool a0 = keeps_every(gx.alpha_compare[0], gx.alpha_reference[0]);
    const bool a1 = keeps_every(gx.alpha_compare[1], gx.alpha_reference[1]);
    const bool n0 = drops_every(gx.alpha_compare[0], gx.alpha_reference[0]);
    const bool n1 = drops_every(gx.alpha_compare[1], gx.alpha_reference[1]);
    switch (gx.alpha_op) {
    case SL_GX_AOP_AND: return a0 && a1;
    case SL_GX_AOP_OR: return a0 || a1;
    case SL_GX_AOP_XOR: return (a0 && n1) || (n0 && a1);
    default: return (a0 && a1) || (n0 && n1);
    }
}

// A kind 10 word's generator as core's, and the texture matrix it names (GinjaVisitDraw::matrices). GXSetTexCoordGen2
// leaves a function past GX_TG_SRTG regular, of the position's x and y.
void texgen_of(uint32_t word, bool environment, const sl_ninja_ginja_desc& d, uint8_t out[5], uint8_t& matrix) {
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
    else if (k < d.texture_matrix_count) // 10 is GX_IDENTITY
        matrix = static_cast<uint8_t>(1 + k);
}

bool valid_start(const sl_ninja_ginja_state& s) {
    return s.texture >= -1 && s.texture_map <= 3 && s.wrap_s <= 3 && s.wrap_t <= 3 && s.textured <= 15 &&
           s.blend_mode <= 3 && s.blend_source <= 7 && s.blend_destination <= 7 && s.logic_op <= 15 &&
           s.depth_test <= 1 && s.depth_compare <= 7 && s.depth_write <= 1 && s.early_depth <= 1 &&
           s.alpha_compare[0] <= 7 && s.alpha_compare[1] <= 7 && s.alpha_op <= 3;
}

bool valid_ginja(const sl_ninja_model& model, const sl_ninja_ginja_desc& d) {
    const uint32_t fog_function = d.fog & 7u;
    return d.matrices && d.matrix_count == model.nodes.size() && d.texture_matrix_count <= texture_matrices &&
           (d.texture_matrices || d.texture_matrix_count == 0) && (d.textures || d.texture_count == 0) &&
           (d.lights || d.light_count == 0) && d.light_count <= SL_COMBINER_MAX_LIGHTS && d.cull <= SL_GX_CULL_ALL &&
           d.fog <= (SL_FOG_ORTHO | SL_FOG_REVEXP2) && fog_function != 1 && fog_function != 3 && d.fog_range <= 1 &&
           (d.lists & ~known_lists) == 0 && (d.flags & ~known_flags) == 0 &&
           (d.ginja_flags & ~known_ginja_flags) == 0 && valid_start(d.start);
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

// The combiner and material a Ginja key draws with: GXInit's state where Ginja sets none.
void describe(const GinjaKey& k, sl_combiner_desc& c, sl_material_desc& m) {
    c = sl_combiner_desc{};
    c.stage_count = k.stage_count;
    for (uint32_t i = 0; i < k.stage_count; ++i) {
        sl_combiner_stage& s = c.stages[i];
        const uint8_t* from = k.stages[i];
        // GXSetTevOp: stage 0 reads the rasterized colour, the stages after it the previous stage's.
        const uint8_t carg = i == 0 ? SL_CC_RASC : SL_CC_CPREV, aarg = i == 0 ? SL_CA_RASA : SL_CA_APREV;
        if (from[3]) { // GX_MODULATE
            s.color = {SL_CC_ZERO, SL_CC_TEXC, carg, SL_CC_ZERO, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
            s.alpha = {SL_CA_ZERO, SL_CA_TEXA, aarg, SL_CA_ZERO, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
        } else { // GX_PASSCLR
            s.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, carg, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
            s.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, aarg, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
        }
        s.texture = from[0];
        s.texcoord = from[1];
        s.channel = from[2];
        s.konst_color = SL_KCSEL_1_4;
        s.konst_alpha = SL_KCSEL_1;
    }
    static constexpr uint8_t swaps[4][4] = {{0, 1, 2, 3}, {0, 0, 0, 3}, {1, 1, 1, 3}, {2, 2, 2, 3}};
    std::memcpy(c.swap, swaps, sizeof c.swap);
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
    m.flags = k.flags;
    m.debug_name = "ninja ginja";
    m.combiner = &c;
    m.depth_compare = static_cast<sl_depth_compare>(k.depth_compare);
    m.blend = static_cast<sl_blend>(k.blend);
    m.blend_equation = {k.equation[0], k.equation[1], k.equation[2], k.equation[3], k.equation[4], k.equation[5]};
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
    if (!(desc = SL_SIZED_READ(sl_ninja_ginja_desc, desc, &scratch)) ||
        (result && !SL_SIZED_CHECK(sl_ninja_ginja_result, result)) || !model->ginja || !valid_ginja(*model, *desc))
        return SL_ERROR_INVALID_ARGUMENT;
    const sl_ninja_ginja_desc& d = *desc;
    sl_mat34 inverse = identity;
    if (d.view && !invert(*d.view, inverse))
        return SL_ERROR_INVALID_ARGUMENT;
    const Ginja& g = *model->ginja;
    const bool shadow = (d.ginja_flags & SL_NINJA_GINJA_SHADOW) != 0;
    const bool motion = (model->flags & SL_NINJA_COMPILE_MOTION) && !(model->flags & SL_NINJA_COMPILE_MODEL);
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
    const uint32_t visit_count = run ? static_cast<uint32_t>(run->size()) : 0;
    if (!draw->visits.resize(visit_count))
        return SL_ERROR_OUT_OF_MEMORY;

    sl_ninja_ginja_result out{};
    out.struct_size = sizeof out;
    Gx gx = gx_of(d.start);
    Cache last = cache_of(nullptr, d, shadow);
    const uint8_t cull = core_cull(d.cull);
    const uint8_t fog = shadow ? static_cast<uint8_t>(SL_FOG_NONE) : d.fog;
    const uint32_t both = d.lists == known_lists ? pass_both : 0;
    bool any_drawn = false;
    for (uint32_t vi = 0; vi < visit_count; ++vi) {
        const Visit& v = (*run)[vi];
        const Snapshot& n = g.snapshots[v.snapshot];
        GinjaVisitDraw& vd = draw->visits[vi];
        vd = GinjaVisitDraw{};
        const Cache c = cache_of(&n, d, shadow);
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

        GinjaKey& k = vd.key;
        bool logic = false;
        const Outcome outcome = blend_depth(gx, k, logic);
        if (outcome == Outcome::never) {
            out.passed_over += v.count;
            continue;
        }
        if (outcome == Outcome::nothing)
            continue;

        // The channels, stages and generators the record's parameters set.
        const uint32_t f = n.counts;
        k.channel_count = static_cast<uint8_t>(f & 3);
        k.texgen_count = static_cast<uint8_t>((f >> 4) & 0xF);
        k.stage_count = static_cast<uint8_t>((f >> 16) & 0xF);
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

        // Each stage's texture: a binding per texture map, the first stage to sample it making it.
        int8_t map_binding[4] = {-1, -1, -1, -1};
        bool missing = false;
        for (uint32_t s = 0; s < k.stage_count && !missing; ++s) {
            uint8_t* st = k.stages[s];
            if (!(n.stage_set & (1u << s))) { // GXInit's order
                st[0] = SL_COMBINER_NO_TEXTURE;
                st[2] = SL_COLOR0A0;
                continue;
            }
            const uint32_t p = n.stages[s];
            const uint32_t coord = (p >> 8) & 0xF, map = (p >> 4) & 0xF;
            st[0] = SL_COMBINER_NO_TEXTURE;
            st[1] = static_cast<uint8_t>(coord == stage_null ? 0 : coord);
            st[2] = stage_channel[p & 0xF];
            st[3] = map != stage_null;
            if (map == stage_null)
                continue;
            if (map >= 4) { // no parameter binds it
                missing = true;
                break;
            }
            if (map_binding[map] < 0) {
                int32_t index = -1;
                uint8_t wrap_s = 1, wrap_t = 1;
                if (n.map_set & (1u << map)) {
                    const uint32_t w = n.maps[map];
                    index = static_cast<int32_t>(w & 0x1FFF);
                    wrap_s = static_cast<uint8_t>((w >> 18) & 3);
                    wrap_t = static_cast<uint8_t>((w >> 16) & 3);
                } else if (map == d.start.texture_map) {
                    index = d.start.texture;
                    wrap_s = d.start.wrap_s;
                    wrap_t = d.start.wrap_t;
                }
                if (index < 0 || static_cast<uint32_t>(index) >= d.texture_count || d.textures[index].texture.id == 0) {
                    missing = true;
                    break;
                }
                const sl_ninja_draw_texture& t = d.textures[index];
                sl_texture_binding& b = vd.bindings[vd.binding_count];
                b.texture = t.texture;
                sl_ninja_sampler(&t.info, wrap_s, wrap_t, &b.sampler);
                map_binding[map] = static_cast<int8_t>(vd.binding_count++);
            }
            st[0] = static_cast<uint8_t>(map_binding[map]);
        }
        if (missing) {
            out.missing_textures += v.count;
            vd.key = GinjaKey{};
            continue;
        }
        bool emboss = false;
        for (uint32_t t = 0; t < k.texgen_count; ++t) {
            uint8_t* gen = k.texgens[t];
            if (!(n.texgen_set & (1u << t))) { // GXInit's: GX_TG_MTX2x4 of GX_TG_TEX0 + t, GX_IDENTITY
                gen[0] = SL_TEXGEN_MATRIX;
                gen[1] = static_cast<uint8_t>(SL_TEXGEN_FROM_TEXCOORD0 + t);
                continue;
            }
            texgen_of(n.texgens[t], environment, d, gen, vd.matrices[t]);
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

        vd.drawn = 1;
        any_drawn = true;
        out.sections += v.count;
        out.logic_blends += logic ? v.count : 0u;
        out.extra_stages += d.flags & SL_NINJA_DRAW_EXTRA_STAGES ? v.count : 0u;
    }

    // What the draw leaves: the cache, GX's mode, and end_ginja_model_draw's reset after a motion or model draw.
    sl_ninja_ginja_state& e = out.end;
    std::memcpy(e.material, last.material, sizeof e.material);
    e.texture = last.texture;
    e.texture_map = last.map;
    e.wrap_s = last.wrap_s;
    e.wrap_t = last.wrap_t;
    e.textured = last.textured;
    e.blend = static_cast<uint16_t>(last.blend);
    if ((model->flags & (SL_NINJA_COMPILE_MOTION | SL_NINJA_COMPILE_MODEL)) && !(d.flags & SL_NINJA_DRAW_ALPHA)) {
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

    if (g.sections.empty()) {
        if (result)
            SL_SIZED_WRITE(sl_ninja_ginja_result, result, out);
        return SL_OK;
    }
    if (!sl_render_is_initialized() || g.model.id == 0)
        return SL_ERROR_NOT_INITIALIZED;

    for (GinjaVisitDraw& vd : draw->visits) {
        if (!vd.drawn)
            continue;
        vd.material = draw->material(vd.key);
        if (vd.material.id == 0)
            return sl_render_is_initialized() ? SL_ERROR_OUT_OF_MEMORY : SL_ERROR_NOT_INITIALIZED;
    }

    // The joints: each node's, in world space.
    const uint32_t nodes = d.matrix_count;
    if (!draw->joints.resize(nodes) || !draw->environments.resize(nodes) || !draw->node_marks.resize(nodes))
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

    // The texture matrices and normal matrices the drawn visits read, each set once.
    sl_xform matrices[texture_matrices] = {};
    if (!draw->sections.resize(g.sections.size()))
        return SL_ERROR_OUT_OF_MEMORY;
    for (sl_instance_section& is : draw->sections) {
        is = sl_instance_section{};
        is.flags = SL_INSTANCE_SECTION_SKIP;
    }
    for (uint32_t vi = 0; any_drawn && vi < visit_count; ++vi) {
        const Visit& v = (*run)[vi];
        GinjaVisitDraw& vd = draw->visits[vi];
        if (!vd.drawn)
            continue;
        uint8_t& marks = draw->node_marks[v.node];
        if (motion && vd.lights && !(marks & node_normal)) {
            const sl_mat34 normal = normal_matrix(inverse, d.matrices[v.node]);
            const sl_result r = sl_xform_set_normal(frame, draw->joints[v.node], &normal);
            if (r != SL_OK)
                return r;
            marks |= node_normal;
        }
        uint32_t xform_count = 0;
        for (uint32_t t = 0; t < vd.key.texgen_count; ++t) {
            const uint8_t code = vd.matrices[t];
            if (code == matrix_identity)
                continue;
            sl_xform x;
            if (code == matrix_environment) {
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
        for (uint32_t i = 0; i < v.count; ++i) {
            sl_instance_section& is = draw->sections[g.visit_sections[v.first + i]];
            is.flags = 0;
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
    const sl_result r = sl_frame_instance(frame, view, &instance);
    if (r != SL_OK)
        return r;
    if (result)
        SL_SIZED_WRITE(sl_ninja_ginja_result, result, out);
    return SL_OK;
}
