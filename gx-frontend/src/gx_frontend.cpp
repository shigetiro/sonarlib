// The transitional GX front end (gx_frontend.h): GX state from the stream, draws gathered into meshes per kind of
// primitive, native materials with GX's combiners and native textures for the texture maps their stages read,
// recorded into native frames.
#include <sonar/gx_frontend.h>

#include <sonar/gx/texture.h>

#include <sonar/base/endian.h>
#include <sonar/base/hash.h>
#include <sonar/base/memory.hpp>
#include <sonar/base/vector.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <iterator>

namespace {

using sonar::Vector;

constexpr uint32_t default_max_vertices = 65535; // the most one GX draw holds
constexpr float depth_scale = 16777215.0f;       // the EFB's 24-bit depth
constexpr uint32_t texmap_count = 8;
constexpr uint32_t max_levels = 11;                    // of a 1024 x 1024 texture, the largest GX takes
constexpr uint64_t texture_records_kept = 30;          // frames (sl_gxf_records) an unbound texture stays cached
constexpr int32_t efb_width = 640, efb_height = 528;   // the EFB's pixels, which a copy's source stays inside
constexpr uint64_t texture_seed = 0x736c676674657832;  // "slgftex2"
constexpr uint64_t material_seed = 0x736c67666d617431; // "slgfmat1"

// The kinds of mesh a frame's draws gather into, as sl_primitive numbers them.
constexpr uint32_t mesh_kind_count = 3;

uint32_t mesh_kind(sl_gx_primitive primitive) {
    switch (primitive) {
    case SL_GX_LINES:
    case SL_GX_LINE_STRIP: return SL_PRIMITIVE_LINES;
    case SL_GX_POINTS: return SL_PRIMITIVE_POINTS;
    default: return SL_PRIMITIVE_TRIANGLES;
    }
}

float xf_float(const sl_gx_register_state& r, uint32_t address) { return std::bit_cast<float>(r.xf[address - 0x1000]); }

// A signed 10-bit field.
int32_t signed10(uint32_t value) { return static_cast<int32_t>(value << 22) >> 22; }

// BP 0x59: the scissor offset, in EFB pixels.
void scissor_offset(const sl_gx_register_state& r, int32_t& x, int32_t& y) {
    x = signed10(r.bp[0x59] & 0x3FFu) * 2;
    y = signed10((r.bp[0x59] >> 10) & 0x3FFu) * 2;
}

// The viewport as GX sets it, before a flipped one is righted: its height is negative when flipped.
sl_viewport raw_viewport(const sl_gx_register_state& r) {
    int32_t xoff, yoff;
    scissor_offset(r, xoff, yoff);
    const float wd = xf_float(r, 0x101A), ht = xf_float(r, 0x101B), z_range = xf_float(r, 0x101C);
    const float x_orig = xf_float(r, 0x101D), y_orig = xf_float(r, 0x101E), far_z = xf_float(r, 0x101F);
    sl_viewport v{};
    v.x = x_orig - wd - static_cast<float>(xoff);
    v.y = y_orig + ht - static_cast<float>(yoff);
    v.width = 2.0f * wd;
    v.height = -2.0f * ht;
    v.min_depth = std::fmin(std::fmax((far_z - z_range) / depth_scale, 0.0f), 1.0f);
    v.max_depth = std::fmin(std::fmax(far_z / depth_scale, 0.0f), 1.0f);
    return v;
}

// BP 0x20 and 0x21: the scissor's corners, inclusive, before the offset.
void scissor_corners(const sl_gx_register_state& r, int32_t& left, int32_t& top, int32_t& right, int32_t& bottom) {
    top = static_cast<int32_t>(r.bp[0x20] & 0x7FFu);
    left = static_cast<int32_t>((r.bp[0x20] >> 12) & 0x7FFu);
    bottom = static_cast<int32_t>(r.bp[0x21] & 0x7FFu);
    right = static_cast<int32_t>((r.bp[0x21] >> 12) & 0x7FFu);
}

// What a view is: draws whose views compare equal share one.
struct ViewKey {
    sl_mat44 projection;
    sl_viewport viewport;
    sl_rect scissor;

    bool operator==(const ViewKey& other) const { return std::memcmp(this, &other, sizeof *this) == 0; }
};
static_assert(sizeof(ViewKey) == sizeof(sl_mat44) + sizeof(sl_viewport) + sizeof(sl_rect), "ViewKey has padding");

// The part of a material desc that tells materials apart: its state and its combiner, the stages past the count
// zeroed.
struct MaterialKey {
    uint32_t blend, cull, flags, depth_compare;
    sl_combiner_desc combiner; // which takes the alpha test in place of a cutoff
    sl_blend_equation equation;
    uint8_t unused[3]; // 0

    bool operator==(const MaterialKey& other) const { return std::memcmp(this, &other, sizeof *this) == 0; }
};
static_assert(sizeof(MaterialKey) == 16 + sizeof(sl_combiner_desc) + sizeof(sl_blend_equation) + 3,
              "MaterialKey has padding");

struct CachedMaterial {
    uint64_t hash; // of its key
    MaterialKey key;
    sl_material handle;
};

// A gathered draw: a range of one kind's indices, in one view, with one material, transform, textures and combiner
// parameters.
struct Draw {
    uint32_t view; // index into the frame's views
    uint32_t kind;
    uint32_t first, count;
    sl_material material;
    bool transformed; // false: positions are in view space already
    sl_mat34 matrix;
    sl_texture_binding textures[SL_DRAW_MAX_TEXTURES]; // by texture map; the zero handle where none is found
    uint32_t texture_count;                            // the slots up to the last found
    sl_combiner_params params;
};

// A native texture made from a texture map's levels, found again by a hash of their texels and palette.
struct CachedTexture {
    uint64_t hash;
    sl_texture handle;
    uint64_t used; // the record that last bound it
};

// A copy target: the native texture the EFB copies to an address, of one size, go to.
struct CopyTarget {
    uint32_t address;
    uint32_t width, height;
    uint32_t format; // sl_gx_texture_format, as the last copy wrote it
    sl_texture handle;
    uint64_t used; // the record that last copied to it or bound it
};

// An EFB copy, run after the draws of view `view`.
struct PendingCopy {
    uint32_t view;
    sl_copy_desc desc; // its view left to record
};

// What a texture map's texture was found to be, kept until its registers, texture memory or the cache change.
struct FoundTexture {
    uint64_t serial = 0; // the texture serial it was found at; 0: never
    uint32_t cached = 0; // its index into the cache, or into the copy targets, when bound
    bool bound = false;  // false: the slot is left empty, which the combiner reads as white
    bool copy = false;   // a copy target's
    sl_sampler_desc sampler{};
};

// The texture format a copy of format is read back as, whose texels decode to what the copy writes: R4 to I4, the
// single channels to I8, RA4 to IA4, two channels to IA8; -1 for XFB and the formats GX does not define.
int copy_read_format(uint32_t format) {
    switch (format) {
    case SL_COPY_R4: return SL_GX_TF_I4;
    case SL_COPY_R8_1:
    case SL_COPY_A8:
    case SL_COPY_R8:
    case SL_COPY_G8:
    case SL_COPY_B8: return SL_GX_TF_I8;
    case SL_COPY_RA4: return SL_GX_TF_IA4;
    case SL_COPY_RA8:
    case SL_COPY_RG8:
    case SL_COPY_GB8: return SL_GX_TF_IA8;
    case SL_COPY_RGB565: return SL_GX_TF_RGB565;
    case SL_COPY_RGB5A3: return SL_GX_TF_RGB5A3;
    case SL_COPY_RGBA8: return SL_GX_TF_RGBA8;
    }
    return -1;
}

bool reads(const sl_gx_tev_combiner& c, uint32_t arg) { return c.a == arg || c.b == arg || c.c == arg || c.d == arg; }

// Whether a stage reads its texture map's texture: an alpha combiner's comparisons of color read the color
// combiner's inputs, which the color combiner's reads cover.
bool reads_texture(const sl_gx_tev_stage& s) {
    return s.texmap < texmap_count &&
           (reads(s.color, SL_GX_CC_TEXC) || reads(s.color, SL_GX_CC_TEXA) || reads(s.alpha, SL_GX_CA_TEXA));
}

static_assert(sizeof(sl_combiner_unit) == sizeof(sl_gx_tev_combiner), "core's combiner units are GX's");
static_assert(int{SL_COMPARE_ALWAYS} == int{SL_GX_ALWAYS} && int{SL_COMPARE_GEQUAL} == int{SL_GX_GEQUAL} &&
                  int{SL_AOP_XNOR} == int{SL_GX_AOP_XNOR},
              "core's alpha test numbers its comparisons and ops as GX does");

// Whether an alpha passes GX comparison comp with ref.
bool compare(uint32_t comp, uint32_t alpha, uint32_t ref) {
    switch (comp) {
    case SL_GX_NEVER: return false;
    case SL_GX_LESS: return alpha < ref;
    case SL_GX_EQUAL: return alpha == ref;
    case SL_GX_LEQUAL: return alpha <= ref;
    case SL_GX_GREATER: return alpha > ref;
    case SL_GX_NEQUAL: return alpha != ref;
    case SL_GX_GEQUAL: return alpha >= ref;
    default: return true; // ALWAYS
    }
}

// Whether a GX material's alpha test keeps a fragment of every alpha.
bool keeps_every_alpha(const sl_gx_material& m) {
    for (uint32_t alpha = 0; alpha < 256; ++alpha) {
        const bool a = compare(m.alpha_comp0, alpha, m.alpha_ref0), b = compare(m.alpha_comp1, alpha, m.alpha_ref1);
        const bool kept = m.alpha_op == SL_GX_AOP_AND   ? a && b
                          : m.alpha_op == SL_GX_AOP_OR  ? a || b
                          : m.alpha_op == SL_GX_AOP_XOR ? a != b
                                                        : a == b;
        if (!kept)
            return false;
    }
    return true;
}

// The combiner of a GX material's stages, alpha test and fog: core numbers every field as GX does (render.h), so
// each copies across. A texture map is the slot of the draw's texture bindings the stage reads. A stage that reads no
// TEXC or TEXA has no texture, as nothing is bound for it, and keeps its texture coordinate, which an indirect stage's
// offset reads; the indirect stages' own textures are unchanged. An alpha test that
// keeps every fragment is off, so that materials that differ only in such tests are the same. Fog functions 1 and 3,
// which GXSetFog never writes, are linear, as Dolphin draws them. Indirect counts past 4 take 4, as stages name only
// four lookups. A logic op writes what Dolphin's shader writes for it without logic ops (logic_approximation). A z
// texture with an op or a format GX does not define is off.
void combiner_of(const sl_gx_material& m, sl_combiner_desc& c) {
    c = {};
    c.stage_count = static_cast<uint8_t>(std::clamp<uint32_t>(m.stage_count, 1, SL_COMBINER_MAX_STAGES));
    for (uint32_t i = 0; i < c.stage_count; ++i) {
        const sl_gx_tev_stage& s = m.stages[i];
        sl_combiner_stage& out = c.stages[i];
        std::memcpy(&out.color, &s.color, sizeof out.color);
        std::memcpy(&out.alpha, &s.alpha, sizeof out.alpha);
        out.texture = reads_texture(s) ? s.texmap : uint8_t{SL_COMBINER_NO_TEXTURE};
        out.texcoord = s.texcoord;
        out.channel = s.channel;
        out.konst_color = s.konst_color;
        out.konst_alpha = s.konst_alpha;
        out.ras_swap = s.ras_swap;
        out.tex_swap = s.tex_swap;
        const sl_gx_tev_indirect& ind = s.indirect;
        out.indirect = {ind.ind_stage, ind.format, ind.bias,   ind.bump_alpha,
                        ind.matrix,    ind.wrap_s, ind.wrap_t, ind.add_prev};
    }
    c.indirect_count = static_cast<uint8_t>(std::min<uint32_t>(m.indirect_count, SL_COMBINER_MAX_INDIRECTS));
    for (uint32_t j = 0; j < c.indirect_count; ++j) {
        const sl_gx_ind_stage& ind = m.ind_stages[j];
        c.indirects[j] = {ind.texmap, ind.texcoord, ind.scale_s, ind.scale_t};
    }
    std::memcpy(c.swap, m.swap, sizeof c.swap);
    if (!keeps_every_alpha(m)) {
        c.alpha_test = 1;
        c.alpha_comp[0] = m.alpha_comp0;
        c.alpha_comp[1] = m.alpha_comp1;
        c.alpha_ref[0] = m.alpha_ref0;
        c.alpha_ref[1] = m.alpha_ref1;
        c.alpha_op = m.alpha_op;
    }
    const uint32_t function = m.fog_type & 7u;
    if (function) {
        c.fog = static_cast<uint8_t>((function == 1 || function == 3 ? uint32_t{SL_FOG_LINEAR} : function) |
                                     (m.fog_type & uint32_t{SL_FOG_ORTHO}));
        c.fog_range = m.fog_range;
    }
    if (m.ztex_op != SL_GX_ZT_DISABLE && m.ztex_op <= SL_GX_ZT_REPLACE && m.ztex_format <= SL_GX_ZTF_Z24X8) {
        c.depth_texture = m.ztex_op;
        c.depth_format = m.ztex_format;
    }
    // Early depth changes what a depth test writes, when the alpha test discards or a depth texture changes depth.
    c.early_depth = m.early_depth && m.depth_test && (c.alpha_test || c.depth_texture);
    if (m.blend_mode == SL_GX_BM_LOGIC) {
        if (m.logic_op == SL_GX_LO_CLEAR)
            c.write = SL_COMBINER_WRITE_ZERO;
        else if (m.logic_op == SL_GX_LO_SET || m.logic_op == SL_GX_LO_INV)
            c.write = SL_COMBINER_WRITE_ONES;
        else if (m.logic_op == SL_GX_LO_INVCOPY)
            c.write = SL_COMBINER_WRITE_INVERTED;
    }
    if (m.pixel_format == SL_GX_PF_RGBA6_Z24) {
        c.output = static_cast<uint8_t>(m.dither ? SL_COMBINER_OUTPUT_RGBA6_DITHER : SL_COMBINER_OUTPUT_RGBA6);
        if (m.dst_alpha_enable) {
            c.constant_alpha = 1;
            c.constant_alpha_value = m.dst_alpha;
        }
    }
}

// Whether a combiner's coordinates go through indirect texturing: it has lookups, or a stage wraps or adds them.
bool uses_indirect(const sl_combiner_desc& c) {
    if (c.indirect_count)
        return true;
    for (uint32_t i = 0; i < c.stage_count; ++i) {
        const sl_combiner_stage_indirect& ind = c.stages[i].indirect;
        if (ind.wrap_s || ind.wrap_t || ind.add_prev)
            return true;
    }
    return false;
}

// A draw's fog values, its range table in the order core reads it: Dolphin reads each register's two entries high
// first.
void fog_params(const sl_gx_material_params& p, sl_combiner_params& out) {
    out.fog_a = p.fog_a;
    out.fog_c = p.fog_c;
    out.fog_b_magnitude = p.fog_b_magnitude;
    out.fog_b_shift = p.fog_b_shift;
    std::memcpy(out.fog_color, p.fog_color, sizeof out.fog_color);
    out.fog_range_center = p.fog_range_center;
    for (uint32_t i = 0; i < 10; ++i)
        out.fog_range_k[i] = p.fog_range_k[i ^ 1u];
}

sl_wrap native_wrap(uint32_t wrap) {
    if (wrap == SL_GX_CLAMP)
        return SL_WRAP_CLAMP;
    return wrap == SL_GX_MIRROR ? SL_WRAP_MIRROR : SL_WRAP_REPEAT; // 3 repeats
}

// Bytes core takes one level of a texture in target in: sl_texture_desc's packing.
size_t native_level_bytes(sl_gx_target target, uint32_t width, uint32_t height) {
    const size_t w = width, h = height;
    switch (target) {
    case SL_GX_TARGET_RGBA8: return w * h * 4;
    case SL_GX_TARGET_R8: return w * h;
    case SL_GX_TARGET_RG8:
    case SL_GX_TARGET_RGB565: return w * h * 2;
    case SL_GX_TARGET_BC1: return ((w + 3) / 4) * ((h + 3) / 4) * 8;
    default: return 0;
    }
}

// The alpha cutoff an alpha test comes to when one comparison decides it: GEQUAL or GREATER against a reference.
float cutoff_of(uint32_t comp, uint32_t ref) {
    if (comp == SL_GX_GEQUAL)
        return static_cast<float>(ref) / 255.0f;
    if (comp == SL_GX_GREATER)
        return static_cast<float>(ref + 1) / 255.0f;
    return 0.0f;
}

float alpha_cutoff(const sl_gx_material& m) {
    // A comparison that cannot change the result: ALWAYS under AND, NEVER under OR.
    const auto trivial = [&](uint32_t comp) {
        return (m.alpha_op == SL_GX_AOP_AND && comp == SL_GX_ALWAYS) ||
               (m.alpha_op == SL_GX_AOP_OR && comp == SL_GX_NEVER);
    };
    if (trivial(m.alpha_comp1))
        return cutoff_of(m.alpha_comp0, m.alpha_ref0);
    if (trivial(m.alpha_comp0))
        return cutoff_of(m.alpha_comp1, m.alpha_ref1);
    return 0.0f;
}

// A GX blend factor as core's, as Dolphin's BlendingState::Generate maps it: a source factor's COLOR is the
// destination's and a destination factor's the source's, DSTALPHA and INVDSTALPHA are ONE and ZERO on a target
// without alpha, and for alpha the color factors read the alpha beside them.
sl_blend_factor blend_factor(uint32_t factor, bool source, bool target_alpha, bool alpha) {
    switch (factor) {
    case SL_GX_BL_ONE: return SL_BLEND_FACTOR_ONE;
    case SL_GX_BL_COLOR:
        if (source)
            return alpha ? SL_BLEND_FACTOR_DST_ALPHA : SL_BLEND_FACTOR_DST_COLOR;
        return alpha ? SL_BLEND_FACTOR_SRC_ALPHA : SL_BLEND_FACTOR_SRC_COLOR;
    case SL_GX_BL_INVCOLOR:
        if (source)
            return alpha ? SL_BLEND_FACTOR_INV_DST_ALPHA : SL_BLEND_FACTOR_INV_DST_COLOR;
        return alpha ? SL_BLEND_FACTOR_INV_SRC_ALPHA : SL_BLEND_FACTOR_INV_SRC_COLOR;
    case SL_GX_BL_SRCALPHA: return SL_BLEND_FACTOR_SRC_ALPHA;
    case SL_GX_BL_INVSRCALPHA: return SL_BLEND_FACTOR_INV_SRC_ALPHA;
    case SL_GX_BL_DSTALPHA: return target_alpha ? SL_BLEND_FACTOR_DST_ALPHA : SL_BLEND_FACTOR_ONE;
    case SL_GX_BL_INVDSTALPHA: return target_alpha ? SL_BLEND_FACTOR_INV_DST_ALPHA : SL_BLEND_FACTOR_ZERO;
    default: return SL_BLEND_FACTOR_ZERO;
    }
}

// A logic op as Dolphin draws it without logic ops (BlendingState::ApproximateLogicOpWithBlending), by GX's numbers:
// whether it blends, whether by subtraction, and the GX factors, for alpha too. The rest draw opaque, with the
// combiner writing 0, 255 or its value inverted (combiner_of). Only CLEAR, COPY, NOOP, INV, INVCOPY and SET are exact.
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

// Core's depth compare for a GX one other than NEVER and ALWAYS, which native_state handles itself.
sl_depth_compare depth_compare(uint8_t func) {
    switch (func) {
    case SL_GX_LESS: return SL_DEPTH_LESS;
    case SL_GX_EQUAL: return SL_DEPTH_EQUAL;
    case SL_GX_GREATER: return SL_DEPTH_GREATER;
    case SL_GX_NEQUAL: return SL_DEPTH_NEQUAL;
    case SL_GX_GEQUAL: return SL_DEPTH_GEQUAL;
    default: return SL_DEPTH_LEQUAL;
    }
}

// The native state for a GX material, or false when its draws change nothing on screen. Blending is Dolphin's
// (BlendingState::Generate): subtraction over the factors, alpha written to an RGBA6 target alone, by ONE and ZERO
// under destination alpha, and a logic op approximated by blending; NOOP writes destination alpha alone.
bool native_state(const sl_gx_material& m, bool triangles, sl_material_desc& d) {
    const bool target_alpha = m.pixel_format == SL_GX_PF_RGBA6_Z24;
    const bool keep = (m.blend_mode == SL_GX_BM_BLEND && m.blend_src == SL_GX_BL_ZERO && m.blend_dst == SL_GX_BL_ONE) ||
                      (m.blend_mode == SL_GX_BM_LOGIC && m.logic_op == SL_GX_LO_NOOP);
    const bool alpha_constant = m.dst_alpha_enable != 0;
    const bool color = m.color_write && !keep, alpha = m.alpha_write && target_alpha && (!keep || alpha_constant);
    if ((!color && !alpha && !(m.depth_test && m.depth_write)) || (m.depth_test && m.depth_func == SL_GX_NEVER))
        return false;
    d = {};
    d.flags = SL_MATERIAL_UNLIT;
    if (!color)
        d.flags |= SL_MATERIAL_NO_COLOR_WRITE;
    if (!alpha)
        d.flags |= SL_MATERIAL_NO_ALPHA_WRITE;
    d.alpha_cutoff = alpha_cutoff(m);
    sl_blend_equation& e = d.blend_equation;
    const auto u8 = [](uint32_t v) { return static_cast<uint8_t>(v); };
    if (m.blend_mode == SL_GX_BM_SUBTRACT) {
        d.blend = SL_BLEND_CUSTOM;
        e = {u8(SL_BLEND_FACTOR_ONE), u8(SL_BLEND_FACTOR_ONE), u8(SL_BLEND_OP_SUBTRACT),
             u8(SL_BLEND_FACTOR_ONE), u8(SL_BLEND_FACTOR_ONE), u8(SL_BLEND_OP_SUBTRACT)};
    } else if (m.blend_mode == SL_GX_BM_BLEND) {
        d.blend = SL_BLEND_CUSTOM;
        e.color_src = u8(blend_factor(m.blend_src, true, target_alpha, false));
        e.color_dst = u8(blend_factor(m.blend_dst, false, target_alpha, false));
        e.alpha_src = u8(blend_factor(m.blend_src, true, target_alpha, true));
        e.alpha_dst = u8(blend_factor(m.blend_dst, false, target_alpha, true));
    } else if (m.blend_mode == SL_GX_BM_LOGIC && !keep) {
        const LogicApproximation& l = logic_approximation[m.logic_op & 15u];
        if (l.blend) {
            const uint8_t op = u8(l.subtract ? SL_BLEND_OP_SUBTRACT : SL_BLEND_OP_ADD);
            d.blend = SL_BLEND_CUSTOM;
            e = {u8(blend_factor(l.src, true, target_alpha, false)),
                 u8(blend_factor(l.dst, false, target_alpha, false)),
                 op,
                 u8(blend_factor(l.src, true, target_alpha, true)),
                 u8(blend_factor(l.dst, false, target_alpha, true)),
                 op};
        }
    }
    if (d.blend == SL_BLEND_CUSTOM && alpha_constant) {
        e.alpha_src = u8(SL_BLEND_FACTOR_ONE);
        e.alpha_dst = u8(SL_BLEND_FACTOR_ZERO);
        e.alpha_op = u8(SL_BLEND_OP_ADD);
    }
    d.cull = SL_CULL_NONE;
    if (triangles) {
        if (m.cull == SL_GX_CULL_ALL)
            return false;
        // GX's front faces wind clockwise on screen, core's counter-clockwise: GX's back faces are core's front.
        if (m.cull == SL_GX_CULL_BACK)
            d.cull = SL_CULL_FRONT;
        else if (m.cull == SL_GX_CULL_FRONT)
            d.cull = SL_CULL_BACK;
    }
    if (!m.depth_test)
        d.flags |= SL_MATERIAL_NO_DEPTH_TEST | SL_MATERIAL_NO_DEPTH_WRITE;
    else if (m.depth_func == SL_GX_ALWAYS)
        d.flags |= SL_MATERIAL_NO_DEPTH_TEST;
    else
        d.depth_compare = depth_compare(m.depth_func); // NEVER returned above
    if (!m.depth_write)
        d.flags |= SL_MATERIAL_NO_DEPTH_WRITE;
    return true;
}

sl_mat34 position_matrix(const uint32_t* xf_memory, uint32_t index) {
    sl_mat34 m;
    const uint32_t base = index * 4;
    for (uint32_t row = 0; row < 3; ++row)
        for (uint32_t col = 0; col < 4; ++col) {
            const uint32_t word = base + row * 4 + col;
            m.m[row][col] = word < SL_GXF_XF_MEMORY_WORDS ? std::bit_cast<float>(xf_memory[word]) : 0.0f;
        }
    return m;
}

void transform(const sl_mat34& m, const float in[3], float out[3]) {
    for (uint32_t row = 0; row < 3; ++row)
        out[row] = m.m[row][0] * in[0] + m.m[row][1] * in[1] + m.m[row][2] * in[2] + m.m[row][3];
}

float xf_float(const uint32_t* xf_memory, uint32_t address) {
    return address < SL_GXF_XF_MEMORY_WORDS ? std::bit_cast<float>(xf_memory[address]) : 0.0f;
}

float dot3(const float (&a)[3], const float (&b)[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// v at unit length; false, leaving it, when it has none.
bool normalize3(float (&v)[3]) {
    const float length = std::sqrt(dot3(v, v));
    if (!(length > 0.0f))
        return false;
    for (float& c : v)
        c /= length;
    return true;
}

// n / d, or 1 for a positive n and 0 otherwise when d is 0, as Dolphin's software renderer divides attenuations.
float safe_divide(float n, float d) { return d == 0.0f ? (n > 0.0f ? 1.0f : 0.0f) : n / d; }

// How much of light index's color reaches a vertex at view-space position pos with unit normal n through a channel
// with control c, as Dolphin's software renderer lights it. A light is 16 words of XF memory from 0x600: its color
// in word 3, then its angle and distance attenuation's three coefficients each, its position and its direction.
float light_scale(const uint32_t* xf_memory, uint32_t index, const float (&pos)[3], const float (&n)[3],
                  const sl_gx_channel_ctrl& c) {
    const uint32_t base = 0x600 + index * 16;
    float cos_att[3], dist_att[3], dir[3], ldir[3];
    for (uint32_t i = 0; i < 3; ++i) {
        cos_att[i] = xf_float(xf_memory, base + 4 + i);
        dist_att[i] = xf_float(xf_memory, base + 7 + i);
        ldir[i] = xf_float(xf_memory, base + 10 + i) - pos[i];
        dir[i] = xf_float(xf_memory, base + 13 + i);
    }
    float attn = 1.0f;
    if (c.attenuation == SL_GX_AF_SPOT) {
        const float dist2 = dot3(ldir, ldir), dist = std::sqrt(dist2);
        if (dist > 0.0f)
            for (float& v : ldir)
                v /= dist;
        const float angle = std::max(0.0f, dot3(dir, ldir));
        attn = safe_divide(std::max(0.0f, cos_att[0] + cos_att[1] * angle + cos_att[2] * angle * angle),
                           dist_att[0] + dist_att[1] * dist + dist_att[2] * dist2);
    } else if (c.attenuation == SL_GX_AF_SPEC) {
        // dir holds the half-angle; the distance coefficients are normalized when the diffuse function is on.
        normalize3(ldir);
        const float angle = dot3(ldir, n) >= 0.0f ? std::max(0.0f, dot3(dir, n)) : 0.0f;
        if (c.diffuse != SL_GX_DF_NONE)
            normalize3(dist_att);
        attn = safe_divide(std::max(0.0f, cos_att[0] + cos_att[1] * angle + cos_att[2] * angle * angle),
                           dist_att[0] + dist_att[1] * angle + dist_att[2] * angle * angle);
    } else if (!normalize3(ldir)) {
        for (uint32_t i = 0; i < 3; ++i)
            ldir[i] = n[i];
    }
    if (c.diffuse == SL_GX_DF_NONE)
        return attn;
    const float diffuse = dot3(ldir, n);
    return attn * (c.diffuse == SL_GX_DF_SIGN ? diffuse : std::max(0.0f, diffuse));
}

// Texture coordinate texcoord's generated coordinates, plus offset and divided by q, with colors as the lighting
// channels' colors for the color generators: sl_gxf_texcoord.
void texcoord_of(const sl_gx_material& m, const uint32_t* xf_memory, const sl_gx_vertex& v,
                 const uint8_t (&colors)[2][4], uint32_t texcoord, const float (&offset)[2], float (&out)[2]);

// Lighting channel channel's color and alpha for vertex v, taking vtx as its vertex color: sl_gxf_channel_color.
void channel_color(const sl_gx_material& m, const sl_gx_material_params& params, const uint32_t* xf_memory,
                   const sl_gx_vertex& v, const uint8_t (&vtx)[4], uint32_t channel, uint8_t (&out)[4]) {
    bool placed = false;
    float pos[3], n[3];
    for (uint32_t part = 0; part < 2; ++part) {
        const sl_gx_channel_ctrl& c = m.channels[channel + part * 2];
        const uint32_t first = part ? 3 : 0, end = part ? 4 : 3;
        const uint8_t* material = c.material_src == SL_GX_SRC_VTX ? vtx : params.material[channel];
        if (!c.lighting) {
            for (uint32_t i = first; i < end; ++i)
                out[i] = material[i];
            continue;
        }
        const uint8_t* ambient = c.ambient_src == SL_GX_SRC_VTX ? vtx : params.ambient[channel];
        float light[4];
        for (uint32_t i = first; i < end; ++i)
            light[i] = ambient[i];
        for (uint32_t index = 0; index < 8; ++index) {
            if (!((c.lights >> index) & 1u))
                continue;
            if (!placed) {
                // The view-space position, and the normal through the normal matrix of the position matrix's row
                // index, 3 words a row from 0x400.
                transform(position_matrix(xf_memory, v.position_matrix), v.position, pos);
                const uint32_t base = 0x400 + (uint32_t{v.position_matrix} & 31u) * 3;
                for (uint32_t row = 0; row < 3; ++row)
                    n[row] = xf_float(xf_memory, base + row * 3) * v.normal[0] +
                             xf_float(xf_memory, base + row * 3 + 1) * v.normal[1] +
                             xf_float(xf_memory, base + row * 3 + 2) * v.normal[2];
                normalize3(n);
                placed = true;
            }
            const float scale = light_scale(xf_memory, index, pos, n, c);
            const uint32_t color = xf_memory[0x600 + index * 16 + 3];
            for (uint32_t i = first; i < end; ++i)
                light[i] += static_cast<float>((color >> (24 - 8 * i)) & 0xFFu) * scale;
        }
        // The light sum truncated to 0 to 255, then the material scaled by it in 256ths, 255 reading as 256.
        for (uint32_t i = first; i < end; ++i) {
            const int32_t l = light[i] >= 255.0f ? 255 : light[i] > 0.0f ? static_cast<int32_t>(light[i]) : 0;
            out[i] = static_cast<uint8_t>((int32_t{material[i]} * (l + (l >> 7))) >> 8);
        }
    }
}

bool same_textures(const Draw& a, const Draw& b) {
    if (a.texture_count != b.texture_count)
        return false;
    for (uint32_t t = 0; t < a.texture_count; ++t)
        if (a.textures[t].texture.id != b.textures[t].texture.id ||
            std::memcmp(&a.textures[t].sampler, &b.textures[t].sampler, sizeof a.textures[t].sampler) != 0)
            return false;
    return true;
}

// Colors 0 and 1, and the eight sets of coordinates, in order.
constexpr sl_vertex_attribute uv_attribute(uint32_t n) {
    return {n ? static_cast<sl_vertex_semantic>(SL_VERTEX_TEXCOORD1 + (n - 1)) : SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2,
            static_cast<uint32_t>(offsetof(sl_gxf_vertex, uv) + n * sizeof(float[2]))};
}
const sl_vertex_attribute vertex_attributes[] = {
    {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, offsetof(sl_gxf_vertex, position)},
    {SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, offsetof(sl_gxf_vertex, color)},
    {SL_VERTEX_COLOR1, SL_VERTEX_UNORM8X4, offsetof(sl_gxf_vertex, color) + 4},
    uv_attribute(0),
    uv_attribute(1),
    uv_attribute(2),
    uv_attribute(3),
    uv_attribute(4),
    uv_attribute(5),
    uv_attribute(6),
    uv_attribute(7),
};
static_assert(sizeof(sl_gxf_vertex) == 84, "sl_gxf_vertex has padding");

} // namespace

struct sl_gxf {
    sl_gxf_desc desc{};
    sl_gx_register_state registers{};
    sl_gx_vertex_state vertex{};
    uint32_t xf_memory[SL_GXF_XF_MEMORY_WORDS]{};
    uint8_t tmem[SL_GXF_TMEM_BYTES]{};
    Vector<sl_gx_vertex> scratch;
    Vector<uint8_t> rgba8_tiles; // a preloaded RGBA8 texture's tiles, put back together
    bool out_of_memory = false;

    // The frame being gathered.
    Vector<sl_gxf_vertex> vertices;
    Vector<uint32_t> indices[mesh_kind_count];
    Vector<uint32_t> primitives; // a wide line or point draw's vertices, by primitive
    Vector<ViewKey> views;
    Vector<Draw> draws;
    Vector<PendingCopy> copies;
    bool view_break = false; // the next draw starts a view: a copy ran after the last one's draws

    // What the last record left behind, and the meshes of every record into the frame recorded last.
    Vector<sl_gxf_vertex> recorded;
    Vector<sl_mesh> meshes;

    Vector<CachedMaterial> materials;

    // Native textures by their contents, and what each texture map's texture was found to be. The serial moves at
    // each write that may change a map's texture: its registers, a load into texture memory, new state or new
    // commands, whose memory may have changed.
    Vector<CachedTexture> textures;
    FoundTexture found[texmap_count];
    uint64_t texture_serial = 1;
    uint64_t records = 0;    // sl_gxf_records, one a frame, by which textures age
    Vector<uint8_t> decoded; // a texture's levels, decoded for sl_texture_create
    Vector<CopyTarget> copy_targets;

    void textures_changed() { ++texture_serial; }

    void release_textures() {
        for (const CachedTexture& t : textures)
            sl_texture_release(t.handle);
        textures.clear();
        for (const CopyTarget& t : copy_targets)
            sl_texture_release(t.handle);
        copy_targets.clear();
        textures_changed();
    }

    sl_material material(const MaterialKey& key) {
        const uint64_t hash = sl_hash64(&key, sizeof key, material_seed);
        for (const CachedMaterial& m : materials)
            if (m.hash == hash && m.key == key)
                return m.handle;
        sl_material_desc d{};
        d.blend = static_cast<sl_blend>(key.blend);
        d.cull = static_cast<sl_cull>(key.cull);
        d.flags = key.flags;
        d.depth_compare = static_cast<sl_depth_compare>(key.depth_compare);
        d.blend_equation = key.equation;
        d.debug_name = "gx material";
        d.combiner = &key.combiner;
        const sl_material handle = sl_material_create(&d);
        if (handle.id && !materials.push_back({hash, key, handle})) {
            sl_material_release(handle);
            return {};
        }
        return handle;
    }

    // BP 0x65, after 0x64 named the source: copies a palette from memory into TMEM, as Dolphin's BPStructs does.
    void load_tlut() {
        const uint32_t dest = registers.bp[0x65];
        // The GameCube ignores the address's top bits, which some games set.
        const uint32_t source = ((registers.bp[0x64] & 0xFFFFFFu) << 5) & 0x01FFFFFFu;
        const size_t offset = size_t{dest & 0x3FFu} << 9, size = size_t{(dest >> 10) & 0x7FFu} * 32;
        if (!size || offset + size > SL_GXF_TMEM_BYTES || !desc.memory)
            return;
        if (const void* palette = desc.memory(desc.user, source, size))
            std::memcpy(tmem + offset, palette, size);
    }

    // BP 0x63, after 0x60 to 0x62 named the source and destinations: preloads a texture's 32-byte lines from memory
    // into TMEM, as Dolphin's BPStructs does. RGBA8's tiles (type 3) split their AR lines into the even bank and
    // their GB lines into the odd one.
    void preload() {
        const uint32_t info = registers.bp[0x63] & 0xFFFFFFu, lines = info & 0x7FFFu;
        if (!lines || !desc.memory)
            return;
        const uint32_t source = (registers.bp[0x60] & 0xFFFFFFu) << 5;
        size_t even = size_t{registers.bp[0x61] & 0xFFFFFFu} * 32, odd = size_t{registers.bp[0x62] & 0xFFFFFFu} * 32;
        if ((info >> 15 & 3u) != 3) {
            if (even >= SL_GXF_TMEM_BYTES)
                return;
            const size_t size = std::min<size_t>(size_t{lines} * 32, SL_GXF_TMEM_BYTES - even);
            if (const void* texels = desc.memory(desc.user, source, size))
                std::memcpy(tmem + even, texels, size);
            return;
        }
        const auto* texels = static_cast<const uint8_t*>(desc.memory(desc.user, source, size_t{lines} * 64));
        for (uint32_t i = 0; texels && i < lines && even + 32 <= SL_GXF_TMEM_BYTES && odd + 32 <= SL_GXF_TMEM_BYTES;
             ++i, even += 32, odd += 32) {
            std::memcpy(tmem + even, texels + size_t{i} * 64, 32);
            std::memcpy(tmem + odd, texels + size_t{i} * 64 + 32, 32);
        }
    }

    // A texture map's level, as Dolphin's texture cache finds it. Main memory holds the levels one after another;
    // preloaded ones alternate between TMEM's even and odd banks, each bank's levels one after another.
    bool texture_level(uint32_t index, uint32_t level, sl_gx_texture& out) {
        out = {};
        sl_gx_texmap map;
        if (!sl_gx_texmap_decode(&registers, index, &map) || level >= map.levels)
            return false;
        const auto format = static_cast<sl_gx_texture_format>(map.format);
        const auto size = [&](uint32_t n) {
            return sl_gx_texture_size(format, std::max(map.width >> n, 1u), std::max(map.height >> n, 1u));
        };
        out.format = format;
        out.width = std::max(map.width >> level, 1u);
        out.height = std::max(map.height >> level, 1u);
        out.size = size(level);
        if (!out.size)
            return false;
        if (!map.preloaded) {
            uint64_t address = map.address;
            for (uint32_t n = 0; n < level; ++n)
                address += size(n);
            out.data = address <= UINT32_MAX && desc.memory
                           ? desc.memory(desc.user, static_cast<uint32_t>(address), out.size)
                           : nullptr;
        } else if (format == SL_GX_TF_RGBA8) {
            // Each 64-byte tile's AR line is in the even bank and its GB line in the odd one. Only the first level
            // is put back together, as Dolphin does.
            if (level || map.tmem_even + out.size / 2 > SL_GXF_TMEM_BYTES ||
                map.tmem_odd + out.size / 2 > SL_GXF_TMEM_BYTES || !rgba8_tiles.resize(out.size))
                return false;
            for (size_t tile = 0; tile < out.size / 64; ++tile) {
                std::memcpy(rgba8_tiles.data() + tile * 64, tmem + map.tmem_even + tile * 32, 32);
                std::memcpy(rgba8_tiles.data() + tile * 64 + 32, tmem + map.tmem_odd + tile * 32, 32);
            }
            out.data = rgba8_tiles.data();
        } else {
            uint64_t offset = level % 2 ? map.tmem_odd : map.tmem_even;
            for (uint32_t n = level % 2; n < level; n += 2)
                offset += size(n);
            out.data = offset + out.size <= SL_GXF_TMEM_BYTES ? tmem + offset : nullptr;
        }
        if (!out.data)
            return false;
        if (format == SL_GX_TF_CI4 || format == SL_GX_TF_CI8 || format == SL_GX_TF_CI14X2) {
            // The palette's entries, 2 bytes each, as many as the indices reach and TMEM holds.
            const uint32_t entries = format == SL_GX_TF_CI4 ? 16u : format == SL_GX_TF_CI8 ? 256u : 16384u;
            if (map.tlut_address >= SL_GXF_TMEM_BYTES)
                return false;
            out.tlut = tmem + map.tlut_address;
            out.tlut_format = static_cast<sl_gx_tlut_format>(map.tlut_format);
            out.tlut_count = std::min(entries, (SL_GXF_TMEM_BYTES - map.tlut_address) / 2);
        }
        return true;
    }

    // Texture map index's texture as a native texture and how the map samples it. Its levels decode to the format's
    // native target, a CI format's to RGBA8 through its palette; the first level that is out of reach or does not
    // decode ends them. Its texels and palette are hashed, and a texture of the same hash is bound again instead of
    // made. Unbound when no level is found or the render module refuses the texture.
    const FoundTexture& find_texture(uint32_t index) {
        FoundTexture& f = found[index];
        if (f.serial == texture_serial) {
            if (f.bound)
                (f.copy ? copy_targets[f.cached].used : textures[f.cached].used) = records;
            return f;
        }
        f = {};
        f.serial = texture_serial;
        sl_gx_texmap map;
        if (!sl_gx_texmap_decode(&registers, index, &map))
            return f;
        sl_gxf_sampler(&map, &f.sampler);
        // A map at a copy's address, of its size and read as its format writes, is the copy's texture.
        for (size_t i = 0; i < copy_targets.size() && !map.preloaded; ++i) {
            CopyTarget& t = copy_targets[i];
            if (t.address == map.address && t.width == map.width && t.height == map.height && t.format == map.format) {
                t.used = records;
                f.cached = static_cast<uint32_t>(i);
                f.bound = f.copy = true;
                return f;
            }
        }
        sl_gx_target target = sl_gx_native_target(static_cast<sl_gx_texture_format>(map.format));
        if (target > SL_GX_TARGET_BC1)
            target = SL_GX_TARGET_RGBA8;

        sl_gx_texture levels[max_levels];
        uint32_t count = 0;
        size_t total = 0;
        while (count < map.levels && count < max_levels && texture_level(index, count, levels[count])) {
            const size_t bytes = native_level_bytes(target, levels[count].width, levels[count].height);
            if (sl_gx_texture_decoded_size(&levels[count], target) != bytes)
                break;
            total += bytes;
            ++count;
        }
        if (count == 0)
            return f;

        sl_hash_state state;
        sl_hash_reset(&state, texture_seed);
        const sl_gx_texture& first = levels[0];
        const uint32_t header[6] = {map.format,
                                    first.width,
                                    first.height,
                                    count,
                                    static_cast<uint32_t>(target),
                                    first.tlut ? static_cast<uint32_t>(first.tlut_format) : 0u};
        sl_hash_update(&state, header, sizeof header);
        for (uint32_t i = 0; i < count; ++i)
            sl_hash_update(&state, levels[i].data, levels[i].size);
        if (first.tlut)
            sl_hash_update(&state, first.tlut, size_t{first.tlut_count} * 2);
        const uint64_t hash = sl_hash_digest(&state);

        for (size_t i = 0; i < textures.size(); ++i)
            if (textures[i].hash == hash) {
                textures[i].used = records;
                f.cached = static_cast<uint32_t>(i);
                f.bound = true;
                return f;
            }
        if (!decoded.resize(total))
            return f;
        size_t offset = 0;
        for (uint32_t i = 0; i < count; ++i)
            offset += sl_gx_texture_decode(&levels[i], target, decoded.data() + offset, total - offset);
        sl_texture_desc d{};
        d.width = first.width;
        d.height = first.height;
        d.format = static_cast<sl_texture_format>(target);
        d.mip_count = count;
        d.data = decoded.data();
        d.debug_name = "gx texture";
        const sl_texture handle = sl_texture_create(&d);
        if (!handle.id)
            return f;
        if (!textures.push_back({hash, handle, records})) {
            sl_texture_release(handle);
            return f;
        }
        f.cached = static_cast<uint32_t>(textures.size() - 1);
        f.bound = true;
        return f;
    }

    void xf_write(uint32_t address, const void* values, uint32_t count) {
        const auto* p = static_cast<const uint8_t*>(values);
        for (uint32_t i = 0; i < count && address + i < SL_GXF_XF_MEMORY_WORDS; ++i)
            xf_memory[address + i] = sl_load_be32(p + size_t{i} * 4);
        sl_gx_register_xf_write(&registers, address, values, count);
    }

    // Gathers one draw. Nonzero when out of memory.
    int gather(const sl_gx_draw& draw) {
        if (draw.vertex_count == 0)
            return 0;
        sl_gx_material m;
        sl_gx_material_decode(&registers, &m);
        const uint32_t kind = mesh_kind(draw.primitive);
        sl_material_desc state;
        if (!native_state(m, kind == SL_PRIMITIVE_TRIANGLES, state))
            return 0;
        MaterialKey key{};
        key.blend = static_cast<uint32_t>(state.blend);
        key.cull = static_cast<uint32_t>(state.cull);
        key.flags = state.flags;
        key.depth_compare = static_cast<uint32_t>(state.depth_compare);
        key.equation = state.blend_equation;
        combiner_of(m, key.combiner);
        sl_gx_material_params params;
        sl_gx_material_params_decode(&registers, &params);
        if (!(std::isfinite(params.fog_a) && std::isfinite(params.fog_c)))
            key.combiner.fog = key.combiner.fog_range = 0; // core skips such draws; drawn without fog instead

        ViewKey view{sl_gxf_projection(&registers), sl_gxf_viewport(&registers), sl_gxf_scissor(&registers)};
        int32_t left, top, right, bottom;
        scissor_corners(registers, left, top, right, bottom);
        if (!(view.viewport.width > 0.0f && view.viewport.height > 0.0f) || right < left || bottom < top)
            return 0; // nothing on screen
        // Lines and points are drawn as quads, of their width and size in sixths of a pixel: none at 0.
        const bool quads = kind != SL_PRIMITIVE_TRIANGLES;
        const uint32_t sixths = kind == SL_PRIMITIVE_LINES ? params.line_width : params.point_size;
        const uint32_t primitive_count = sl_gx_triangulate_count(draw.primitive, draw.vertex_count);
        const uint32_t count = quads ? primitive_count / (kind == SL_PRIMITIVE_LINES ? 2u : 1u) * 6u : primitive_count;
        if (count == 0 || (quads && sixths == 0))
            return 0;
        if (views.empty() || view_break || !(views.back() == view)) {
            if (!views.push_back(view))
                return 1;
            view_break = false;
        }

        Draw d{};
        d.view = static_cast<uint32_t>(views.size() - 1);
        d.kind = quads ? uint32_t{SL_PRIMITIVE_TRIANGLES} : kind;
        d.count = count;
        d.material = material(key);

        // The textures the stages and the indirect lookups read, each in its texture map's slot, and the
        // coordinates they read them at. With indirect texturing every stage's coordinates count, as a later stage
        // may add them to its own.
        const bool indirect = uses_indirect(key.combiner);
        uint32_t coords = 0; // bit n: coordinates n
        const auto bind = [&](uint32_t map) {
            if (d.textures[map].texture.id)
                return;
            const FoundTexture& f = find_texture(map);
            if (f.bound) {
                d.textures[map] = {f.copy ? copy_targets[f.cached].handle : textures[f.cached].handle, f.sampler};
                d.texture_count = std::max(d.texture_count, map + 1u);
            }
        };
        for (uint32_t i = 0; i < key.combiner.stage_count; ++i) {
            const sl_gx_tev_stage& s = m.stages[i];
            if (indirect)
                coords |= 1u << s.texcoord;
            if (!reads_texture(s))
                continue;
            coords |= 1u << s.texcoord;
            bind(s.texmap);
        }
        for (uint32_t j = 0; j < key.combiner.indirect_count; ++j) {
            coords |= 1u << m.ind_stages[j].texcoord;
            bind(m.ind_stages[j].texmap);
        }

        std::memcpy(d.params.registers, params.tev, sizeof d.params.registers);
        std::memcpy(d.params.konst, params.konst, sizeof d.params.konst);
        if (key.combiner.fog)
            fog_params(params, d.params);
        if (key.combiner.depth_texture)
            d.params.depth_bias = m.ztex_bias & 0xFFFFFFu;
        for (uint32_t n = 0; n < 8; ++n)
            if ((coords >> n) & 1u)
                for (uint32_t st = 0; st < 2; ++st)
                    d.params.texcoord_size[n][st] =
                        static_cast<uint16_t>(std::min(params.texcoord_size[n][st], 0xFFFFu));
        if (key.combiner.indirect_count) {
            std::memcpy(d.params.ind_matrix, params.ind_matrix, sizeof d.params.ind_matrix);
            std::memcpy(d.params.ind_scale_exp, params.ind_scale_exp, sizeof d.params.ind_scale_exp);
        }

        // The rasterized colors: the lighting channels, lit on the CPU. Without a channel, both are the vertex's
        // color 0, and a single channel stands in for COLOR1A1 too. A vertex color 1 the vertex lacks is its color
        // 0, and white without either. Color generators read the vertex's color past the channels.
        const bool has_color[2] = {((draw.attributes >> SL_GX_VA_CLR0) & 1u) != 0,
                                   ((draw.attributes >> SL_GX_VA_CLR1) & 1u) != 0};
        const uint32_t channels = m.xf_channel_count;
        bool color_texgen = false;
        for (uint32_t t = 0; t < m.xf_texgen_count && t < 8; ++t)
            color_texgen =
                color_texgen || m.texgens[t].type == SL_GX_TEXGEN_COLOR0 || m.texgens[t].type == SL_GX_TEXGEN_COLOR1;

        // Each vertex's colors and coordinates, those in offset_coords offset by tex_offset.
        const auto shade = [&](const sl_gx_vertex& in, uint32_t offset_coords, const float (&tex_offset)[2],
                               sl_gxf_vertex& out) {
            static constexpr uint8_t white[4] = {255, 255, 255, 255};
            const auto vertex_color = [&](uint32_t c) -> const uint8_t (&)[4] {
                return has_color[c] ? in.color[c] : has_color[0] ? in.color[0] : white;
            };
            if (channels == 0) {
                std::memcpy(out.color[0], vertex_color(0), sizeof out.color[0]);
                std::memcpy(out.color[1], vertex_color(0), sizeof out.color[1]);
            } else {
                channel_color(m, params, xf_memory, in, vertex_color(0), 0, out.color[0]);
                if (channels > 1)
                    channel_color(m, params, xf_memory, in, vertex_color(1), 1, out.color[1]);
                else
                    std::memcpy(out.color[1], out.color[0], sizeof out.color[1]);
            }
            std::memset(out.uv, 0, sizeof out.uv);
            if (coords) {
                uint8_t colors[2][4] = {};
                for (uint32_t c = 0; c < 2 && color_texgen; ++c)
                    std::memcpy(colors[c], c < channels ? out.color[c] : vertex_color(c), sizeof colors[c]);
                static constexpr float none[2] = {0.0f, 0.0f};
                for (uint32_t n = 0; n < 8; ++n)
                    if ((coords >> n) & 1u)
                        texcoord_of(m, xf_memory, in, colors, n, (offset_coords >> n) & 1u ? tex_offset : none,
                                    out.uv[n]);
            }
        };

        Vector<uint32_t>& list = indices[d.kind];
        const size_t first = list.size();
        if (first + count > UINT32_MAX || !list.resize(first + count))
            return 1;
        d.first = static_cast<uint32_t>(first);
        const size_t base = vertices.size();
        bool shared = !quads;
        for (uint32_t i = 1; i < draw.vertex_count && shared; ++i)
            shared = draw.vertices[i].position_matrix == draw.vertices[0].position_matrix;
        d.transformed = shared;
        d.matrix = position_matrix(xf_memory, draw.vertices[0].position_matrix);
        if (!quads) {
            if (base + draw.vertex_count > UINT32_MAX || !vertices.resize(base + draw.vertex_count))
                return 1;
            for (uint32_t i = 0; i < draw.vertex_count; ++i) {
                const sl_gx_vertex& in = draw.vertices[i];
                sl_gxf_vertex& out = vertices[base + i];
                if (shared)
                    std::memcpy(out.position, in.position, sizeof out.position);
                else
                    transform(position_matrix(xf_memory, in.position_matrix), in.position, out.position);
                shade(in, 0, {0.0f, 0.0f}, out);
            }
            sl_gx_triangulate(draw.primitive, draw.vertex_count, static_cast<uint32_t>(base), list.data() + first,
                              count);
        } else {
            // Dolphin's expansion, in view space: a line's ends move by half its width across it, left and right
            // when it is taller on screen than wide, else up and down, and a point's corners by half its size each
            // way. A line's right or lower side and a point's right and lower corners take the coordinate offsets.
            // A move of the screen's x moves view space's alone, as a GX projection's x depends on x and z alone,
            // and likewise y.
            const bool lines = kind == SL_PRIMITIVE_LINES;
            const uint32_t quad_count = count / 6;
            if (base + uint64_t{quad_count} * 4 > UINT32_MAX || !vertices.resize(base + size_t{quad_count} * 4) ||
                !primitives.resize(primitive_count))
                return 1;
            sl_gx_triangulate(draw.primitive, draw.vertex_count, 0, primitives.data(), primitive_count);
            static constexpr float tex_divisors[8] = {0, 16, 8, 4, 2, 1, 1, 1};
            const uint32_t code = lines ? params.line_tex_offset : params.point_tex_offset;
            const float tex = tex_divisors[code & 7u] != 0.0f ? 1.0f / tex_divisors[code & 7u] : 0.0f;
            const uint32_t offset_coords = tex != 0.0f ? (lines ? params.line_texcoords : params.point_texcoords) : 0u;
            const float half = static_cast<float>(sixths) / 12.0f; // pixels
            const sl_mat44& p = view.projection;
            const float to_x = p.m[0][0] != 0.0f ? 2.0f / (view.viewport.width * p.m[0][0]) : 0.0f;
            const float to_y = p.m[1][1] != 0.0f ? -2.0f / (view.viewport.height * p.m[1][1]) : 0.0f;
            const auto clip = [&](const float (&v)[3], uint32_t row) {
                return p.m[row][0] * v[0] + p.m[row][1] * v[1] + p.m[row][2] * v[2] + p.m[row][3];
            };
            const auto corner = [&](const sl_gx_vertex& in, const float (&v)[3], float x, float y, float s_offset,
                                    float t_offset, sl_gxf_vertex& out) {
                const float w = clip(v, 3);
                out.position[0] = v[0] + x * to_x * w;
                out.position[1] = v[1] + y * to_y * w;
                out.position[2] = v[2];
                shade(in, offset_coords, {s_offset, t_offset}, out);
            };
            for (uint32_t q = 0; q < quad_count; ++q) {
                const uint32_t at = static_cast<uint32_t>(base) + 4 * q;
                sl_gxf_vertex* out = &vertices[at];
                if (lines) {
                    const sl_gx_vertex& a = draw.vertices[primitives[2 * q]];
                    const sl_gx_vertex& b = draw.vertices[primitives[2 * q + 1]];
                    float va[3], vb[3];
                    transform(position_matrix(xf_memory, a.position_matrix), a.position, va);
                    transform(position_matrix(xf_memory, b.position_matrix), b.position, vb);
                    const float dx = std::fabs(clip(va, 0) / clip(va, 3) - clip(vb, 0) / clip(vb, 3));
                    const float dy = std::fabs(clip(va, 1) / clip(va, 3) - clip(vb, 1) / clip(vb, 3));
                    const bool tall = view.viewport.height * dy > view.viewport.width * dx;
                    const float x = tall ? half : 0.0f, y = tall ? 0.0f : half;
                    corner(a, va, -x, -y, 0.0f, 0.0f, out[0]);
                    corner(a, va, x, y, tex, 0.0f, out[1]);
                    corner(b, vb, -x, -y, 0.0f, 0.0f, out[2]);
                    corner(b, vb, x, y, tex, 0.0f, out[3]);
                } else {
                    const sl_gx_vertex& c = draw.vertices[primitives[q]];
                    float vc[3];
                    transform(position_matrix(xf_memory, c.position_matrix), c.position, vc);
                    corner(c, vc, -half, -half, 0.0f, 0.0f, out[0]);
                    corner(c, vc, half, -half, tex, 0.0f, out[1]);
                    corner(c, vc, -half, half, 0.0f, tex, out[2]);
                    corner(c, vc, half, half, tex, tex, out[3]);
                }
                uint32_t* tri = list.data() + first + 6 * q;
                const uint32_t order[6] = {0, 1, 2, 1, 3, 2};
                for (uint32_t k = 0; k < 6; ++k)
                    tri[k] = at + order[k];
            }
        }

        if (!draws.empty()) {
            Draw& last = draws.back();
            if (last.view == d.view && last.kind == d.kind && last.material.id == d.material.id &&
                last.transformed == d.transformed && last.first + last.count == first &&
                (!shared || std::memcmp(&last.matrix, &d.matrix, sizeof d.matrix) == 0) && same_textures(last, d) &&
                std::memcmp(&last.params, &d.params, sizeof d.params) == 0) {
                last.count += count;
                return 0;
            }
        }
        return draws.push_back(d) ? 0 : 1;
    }

    // BP 0x52 for a copy to a texture, as Dolphin's BPStructs runs it: the source from BP 0x49 and 0x4A, inside the
    // EFB; the address and stride from 0x4B and 0x4D; the format, clamps, gamma, halving, intensity and clear from
    // 0x52 itself; depth for the Z24 pixel format (BP 0x43) and alpha 255 for those without alpha; the filter's
    // seven coefficients (0x53 and 0x54) summed by row; and the clear of color and alpha when either is written,
    // and of depth when it is written, to the clear registers. The copy runs after the draws gathered so far, and
    // the draws after it start a view. A copy to the XFB is left to record. Nonzero when out of memory.
    int efb_copy() {
        const uint32_t trigger = registers.bp[0x52];
        if ((trigger >> 14) & 1u)
            return 0;
        const uint32_t xy = registers.bp[0x49], wh = registers.bp[0x4A];
        const int32_t left = static_cast<int32_t>(xy & 0x3FFu), top = static_cast<int32_t>((xy >> 10) & 0x3FFu);
        if (left >= efb_width || top >= efb_height || (registers.bp[0x4D] & 0x3FFu) == 0)
            return 0;
        const int32_t right = std::min(left + static_cast<int32_t>(wh & 0x3FFu) + 1, efb_width);
        const int32_t bottom = std::min(top + static_cast<int32_t>((wh >> 10) & 0x3FFu) + 1, efb_height);
        const uint32_t bits = (trigger >> 3) & 0xFu, format = bits / 2 + (bits & 1u) * 8;
        const int read_format = copy_read_format(format);
        const bool half = ((trigger >> 9) & 1u) != 0;
        const uint32_t width = static_cast<uint32_t>(right - left), height = static_cast<uint32_t>(bottom - top);
        if (read_format < 0 || (half && (width < 2 || height < 2)))
            return 0;

        sl_copy_desc d{};
        d.source = {left, top, width, height};
        d.format = static_cast<sl_copy_format>(format);
        const uint32_t pixel_format = registers.bp[0x43] & 7u;
        d.flags = SL_COPY_FILTER | (half ? SL_COPY_HALF : 0u) | (pixel_format == 3 ? SL_COPY_DEPTH : 0u) |
                  (pixel_format != 1 ? SL_COPY_NO_ALPHA : 0u) | ((trigger & 1u) ? SL_COPY_CLAMP_TOP : 0u) |
                  ((trigger & 2u) ? SL_COPY_CLAMP_BOTTOM : 0u) |
                  (((trigger >> 15) & (trigger >> 16) & 1u) ? SL_COPY_INTENSITY : 0u);
        const uint32_t f0 = registers.bp[0x53], f1 = registers.bp[0x54];
        const auto w = [](uint32_t word, uint32_t n) { return (word >> (6 * n)) & 0x3Fu; };
        d.filter[0] = static_cast<uint8_t>(w(f0, 0) + w(f0, 1));
        d.filter[1] = static_cast<uint8_t>(w(f0, 2) + w(f0, 3) + w(f1, 0));
        d.filter[2] = static_cast<uint8_t>(w(f1, 1) + w(f1, 2));
        static constexpr float gammas[4] = {1.0f, 1.7f, 2.2f, 2.2f};
        d.gamma = gammas[(trigger >> 7) & 3u];
        if ((trigger >> 11) & 1u) {
            const uint32_t blend = registers.bp[0x41];
            if (((blend >> 3) & 3u) != 0)
                d.flags |= SL_COPY_CLEAR_COLOR;
            if ((registers.bp[0x40] >> 4) & 1u)
                d.flags |= SL_COPY_CLEAR_DEPTH;
            d.clear_color = clear_color();
            d.clear_depth = clear_depth();
        }

        // The copy target: one per address and size, kept while copies or draws use it.
        const uint32_t address = (registers.bp[0x4B] & 0xFFFFFFu) << 5;
        const uint32_t tw = half ? width / 2 : width, th = half ? height / 2 : height;
        CopyTarget* target = nullptr;
        for (CopyTarget& t : copy_targets)
            if (t.address == address && t.width == tw && t.height == th)
                target = &t;
        if (!target) {
            sl_texture_desc td{};
            td.width = tw;
            td.height = th;
            td.format = SL_TEXTURE_RGBA8;
            td.flags = SL_TEXTURE_COPY_TARGET;
            td.debug_name = "gx copy";
            const sl_texture handle = sl_texture_create(&td);
            if (!handle.id)
                return 0;
            if (!copy_targets.push_back({address, tw, th, 0, handle, records})) {
                sl_texture_release(handle);
                return 1;
            }
            target = &copy_targets.back();
        }
        target->format = static_cast<uint32_t>(read_format);
        target->used = records;
        d.texture = target->handle;
        textures_changed();

        if (views.empty()) {
            const ViewKey view{sl_gxf_projection(&registers), sl_gxf_viewport(&registers), sl_gxf_scissor(&registers)};
            if (!views.push_back(view))
                return 1;
        }
        view_break = true;
        return copies.push_back({static_cast<uint32_t>(views.size() - 1), d}) ? 0 : 1;
    }

    // BP 0x4F to 0x51: the clear color and depth, at the precision of the pixel format (BP 0x43) as Dolphin's
    // ClearScreen keeps them: 6 bits a channel for RGBA6, and RGB565's bits and 16 bits of depth for RGB565_Z16,
    // each read back with its top bits repeated below. A format without alpha keeps an alpha of 255, which Dolphin's
    // EFB holds for it and never writes.
    sl_vec4 clear_color() const {
        const uint32_t ar = registers.bp[0x4F], gb = registers.bp[0x50], pixel_format = registers.bp[0x43] & 7u;
        uint32_t c[4] = {ar & 0xFFu, (gb >> 8) & 0xFFu, gb & 0xFFu, (ar >> 8) & 0xFFu};
        const auto keep = [](uint32_t v, uint32_t bits) { return (v >> (8 - bits) << (8 - bits)) | v >> bits; };
        if (pixel_format == SL_GX_PF_RGBA6_Z24)
            for (uint32_t& v : c)
                v = keep(v, 6);
        else
            c[3] = 255;
        if (pixel_format == SL_GX_PF_RGB565_Z16) {
            c[0] = keep(c[0], 5);
            c[1] = keep(c[1], 6);
            c[2] = keep(c[2], 5);
        }
        return {static_cast<float>(c[0]) / 255.0f, static_cast<float>(c[1]) / 255.0f, static_cast<float>(c[2]) / 255.0f,
                static_cast<float>(c[3]) / 255.0f};
    }
    float clear_depth() const {
        uint32_t z = registers.bp[0x51] & 0xFFFFFFu;
        if ((registers.bp[0x43] & 7u) == SL_GX_PF_RGB565_Z16)
            z = (z & 0xFFFF00u) | z >> 16;
        return static_cast<float>(z) / depth_scale;
    }

    sl_gx_dl_callbacks callbacks() {
        sl_gx_dl_callbacks c{};
        c.user = this;
        c.memory = [](void* user, uint32_t address, size_t size) -> const void* {
            const sl_gxf_desc& d = static_cast<sl_gxf*>(user)->desc;
            return d.memory ? d.memory(d.user, address, size) : nullptr;
        };
        c.draw = [](void* user, const sl_gx_draw* draw) {
            auto* self = static_cast<sl_gxf*>(user);
            const int stop = self->gather(*draw);
            self->out_of_memory = self->out_of_memory || stop != 0;
            return stop;
        };
        c.bp = [](void* user, uint32_t value) {
            auto* self = static_cast<sl_gxf*>(user);
            sl_gx_register_bp_write(&self->registers, value);
            // The loads into texture memory, 0x60 to 0x65, and the texture maps' registers, 0x80 to 0xBB.
            const uint32_t reg = value >> 24;
            if ((reg >= 0x60 && reg <= 0x65) || (reg >= 0x80 && reg <= 0xBB))
                self->textures_changed();
            if (reg == 0x63)
                self->preload();
            else if (reg == 0x65)
                self->load_tlut();
            else if (reg == 0x52 && self->efb_copy() != 0) {
                self->out_of_memory = true;
                return 1;
            }
            return 0;
        };
        c.xf = [](void* user, uint32_t address, const void* values, uint32_t count) {
            static_cast<sl_gxf*>(user)->xf_write(address, values, count);
            return 0;
        };
        c.xf_indexed = [](void* user, uint32_t, uint32_t, uint32_t address, const void* values, uint32_t count) {
            static_cast<sl_gxf*>(user)->xf_write(address, values, count);
            return 0;
        };
        // A FIFO stream's display lists, from memory; they do not nest.
        c.call = [](void* user, uint32_t address, uint32_t size) {
            auto* self = static_cast<sl_gxf*>(user);
            const void* list = self->desc.memory ? self->desc.memory(self->desc.user, address, size) : nullptr;
            if (!list && size)
                return 1;
            sl_gx_dl_callbacks nested = self->callbacks();
            nested.call = nullptr;
            const sl_gx_dl_result r = sl_gx_dl_decode(list, size, &self->vertex, &nested, self->scratch.data(),
                                                      static_cast<uint32_t>(self->scratch.size()), nullptr);
            return r == SL_GX_DL_OK ? 0 : 1;
        };
        c.unknown = [](void*, uint32_t) { return 0; };
        return c;
    }

    void release_meshes() {
        for (const sl_mesh& mesh : meshes)
            sl_mesh_release(mesh);
        meshes.clear();
    }

    // A frame's first record (sl_gxf_record) or a later one (sl_gxf_record_more).
    sl_result record(sl_frame* frame, bool first) {
        bool refused = false;
        if (first) {
            release_meshes();
            // The frame's clear is the display's, as the EFB copy clears the rectangle it copies whatever the
            // viewport and scissor: a view of its own with no draws, stretched, so a widened display is cleared to
            // its edges, and a frame whose draws are all another recorder's is still cleared.
            sl_view_desc d{};
            d.target = SL_TARGET_MAIN;
            d.camera.view = sl_mat34_identity();
            d.camera.projection = sl_mat44_identity();
            d.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
            d.clear_color = clear_color();
            d.clear_depth = clear_depth();
            d.anchor = SL_ANCHOR_STRETCH;
            refused = !sl_frame_view(frame, &d).id;
        } else if (views.empty()) {
            return SL_OK; // nothing gathered
        }
        sl_mesh created[mesh_kind_count]{};
        for (uint32_t kind = 0; kind < mesh_kind_count; ++kind) {
            if (indices[kind].empty())
                continue;
            sl_mesh_desc d{};
            d.vertex_count = static_cast<uint32_t>(vertices.size());
            d.vertex_stride = sizeof(sl_gxf_vertex);
            d.attributes = vertex_attributes;
            d.attribute_count = static_cast<uint32_t>(std::size(vertex_attributes));
            d.index_count = static_cast<uint32_t>(indices[kind].size());
            d.index_format = SL_INDEX_U32;
            d.primitive = static_cast<sl_primitive>(kind);
            d.vertices = vertices.data();
            d.indices = indices[kind].data();
            d.debug_name = "gx frame";
            created[kind] = sl_mesh_create(&d);
            if (created[kind].id && !meshes.push_back(created[kind])) {
                sl_mesh_release(created[kind]);
                created[kind] = {};
            }
            refused = refused || !created[kind].id;
        }

        Vector<sl_view> handles;
        if (!handles.resize(views.size()))
            return SL_ERROR_OUT_OF_MEMORY;
        for (size_t i = 0; i < views.size(); ++i) {
            sl_view_desc d{};
            d.target = SL_TARGET_MAIN;
            d.camera.view = sl_mat34_identity();
            d.camera.projection = views[i].projection;
            d.viewport = views[i].viewport;
            d.scissor = views[i].scissor;
            handles[i] = sl_frame_view(frame, &d);
            refused = refused || !handles[i].id;
        }

        for (const Draw& draw : draws) {
            if (!draw.material.id || !created[draw.kind].id || !handles[draw.view].id) {
                refused = true;
                continue;
            }
            sl_draw_desc d{};
            d.mesh = created[draw.kind];
            d.range = {draw.first, draw.count};
            d.material = draw.material;
            sl_xform xform{};
            if (draw.transformed) {
                xform = sl_xform_set(frame, 0, &draw.matrix, 0);
                if (!xform.id) {
                    refused = true;
                    continue;
                }
                d.xforms = &xform;
                d.xform_count = 1;
            }
            d.color = {1.0f, 1.0f, 1.0f, 1.0f};
            if (draw.texture_count) {
                d.textures = draw.textures;
                d.texture_count = draw.texture_count;
            }
            d.combiner_params = &draw.params;
            refused = sl_frame_draw(frame, handles[draw.view], &d) != SL_OK || refused;
        }

        for (PendingCopy& c : copies) {
            if (!handles[c.view].id) {
                refused = true;
                continue;
            }
            c.desc.view = handles[c.view];
            refused = sl_frame_copy(frame, &c.desc) != SL_OK || refused;
        }

        recorded.swap(vertices);
        vertices.clear();
        for (Vector<uint32_t>& list : indices)
            list.clear();
        views.clear();
        draws.clear();
        copies.clear();
        view_break = false;
        if (!first)
            return refused ? SL_ERROR_NOT_FOUND : SL_OK;

        // Textures no draw bound lately are released; the render module keeps each until the frames that drew it
        // are done with it. They age by frames, so a frame's later records do not age them.
        ++records;
        size_t kept = 0;
        for (size_t i = 0; i < textures.size(); ++i) {
            if (records - textures[i].used > texture_records_kept)
                sl_texture_release(textures[i].handle);
            else
                textures[kept++] = textures[i];
        }
        if (kept != textures.size()) {
            (void)textures.resize(kept); // shrinking cannot fail
            textures_changed();
        }
        kept = 0;
        for (size_t i = 0; i < copy_targets.size(); ++i) {
            if (records - copy_targets[i].used > texture_records_kept)
                sl_texture_release(copy_targets[i].handle);
            else
                copy_targets[kept++] = copy_targets[i];
        }
        if (kept != copy_targets.size()) {
            (void)copy_targets.resize(kept);
            textures_changed();
        }
        return refused ? SL_ERROR_NOT_FOUND : SL_OK;
    }
};

sl_gxf* sl_gxf_create(const sl_gxf_desc* desc) {
    sl_gxf* gxf = sonar::mem_new<sl_gxf>();
    if (!gxf)
        return nullptr;
    if (desc)
        gxf->desc = *desc;
    if (!gxf->desc.max_vertices)
        gxf->desc.max_vertices = default_max_vertices;
    sl_gx_register_state_init(&gxf->registers);
    if (!gxf->scratch.resize(gxf->desc.max_vertices)) {
        sonar::mem_delete(gxf);
        return nullptr;
    }
    return gxf;
}

void sl_gxf_destroy(sl_gxf* gxf) {
    if (!gxf)
        return;
    gxf->release_meshes();
    gxf->release_textures();
    for (const CachedMaterial& m : gxf->materials)
        sl_material_release(m.handle);
    sonar::mem_delete(gxf);
}

void sl_gxf_set_state(sl_gxf* gxf, const sl_gx_register_state* registers, const sl_gx_vertex_state* vertex,
                      const uint32_t* xf_memory) {
    if (!gxf)
        return;
    if (registers)
        gxf->registers = *registers;
    else
        sl_gx_register_state_init(&gxf->registers);
    gxf->vertex = vertex ? *vertex : sl_gx_vertex_state{};
    if (xf_memory)
        std::memcpy(gxf->xf_memory, xf_memory, sizeof gxf->xf_memory);
    else
        std::memset(gxf->xf_memory, 0, sizeof gxf->xf_memory);
    gxf->textures_changed();
}

void sl_gxf_get_state(const sl_gxf* gxf, sl_gx_register_state* registers, sl_gx_vertex_state* vertex,
                      uint32_t* xf_memory) {
    if (!gxf)
        return;
    if (registers)
        *registers = gxf->registers;
    if (vertex)
        *vertex = gxf->vertex;
    if (xf_memory)
        std::memcpy(xf_memory, gxf->xf_memory, sizeof gxf->xf_memory);
}

void sl_gxf_load_dff_state(sl_gxf* gxf, const sl_gx_dff* dff) {
    if (!gxf || !dff)
        return;
    sl_gx_dff_register_state(dff, &gxf->registers);
    sl_gx_dff_vertex_state(dff, &gxf->vertex);
    for (uint32_t i = 0; i < SL_GXF_XF_MEMORY_WORDS; ++i)
        gxf->xf_memory[i] = sl_gx_dff_register(dff, SL_GX_DFF_XF, i);
    std::memset(gxf->tmem, 0, sizeof gxf->tmem);
    if (dff->tmem)
        std::memcpy(gxf->tmem, dff->tmem, dff->tmem_size < sizeof gxf->tmem ? dff->tmem_size : sizeof gxf->tmem);
    gxf->textures_changed();
}

const uint8_t* sl_gxf_tmem(const sl_gxf* gxf) { return gxf ? gxf->tmem : nullptr; }

int sl_gxf_texture(sl_gxf* gxf, uint32_t texmap, uint32_t level, sl_gx_texture* out) {
    sl_gx_texture t{};
    const bool found = gxf && gxf->texture_level(texmap, level, t);
    if (out)
        *out = found ? t : sl_gx_texture{};
    return found ? 1 : 0;
}

sl_gx_dl_result sl_gxf_commands(sl_gxf* gxf, const void* commands, size_t size, size_t* error_offset) {
    if (!gxf || (!commands && size)) {
        if (error_offset)
            *error_offset = 0;
        return SL_GX_DL_INVALID_ARGUMENT;
    }
    const sl_gx_dl_callbacks callbacks = gxf->callbacks();
    gxf->out_of_memory = false;
    gxf->textures_changed();
    return sl_gx_dl_decode(commands, size, &gxf->vertex, &callbacks, gxf->scratch.data(),
                           static_cast<uint32_t>(gxf->scratch.size()), error_offset);
}

sl_gx_dl_result sl_gxf_dff_frame(sl_gxf* gxf, const sl_gx_dff* dff, const sl_gx_dff_frame* frame,
                                 sl_gx_dff_memory* memory, size_t* error_offset) {
    if (!gxf || !memory) {
        if (error_offset)
            *error_offset = 0;
        return SL_GX_DL_INVALID_ARGUMENT;
    }
    // The log's memory serves the stream while the frame plays.
    const sl_gxf_desc saved = gxf->desc;
    gxf->out_of_memory = false;
    gxf->desc.user = memory;
    gxf->desc.memory = sl_gx_dff_memory_read;
    gxf->textures_changed();
    const sl_gx_dl_callbacks callbacks = gxf->callbacks();
    const sl_gx_dl_result result = sl_gx_dff_play(dff, frame, memory, &gxf->vertex, &callbacks, gxf->scratch.data(),
                                                  static_cast<uint32_t>(gxf->scratch.size()), error_offset);
    gxf->desc = saved;
    return result;
}

sl_result sl_gxf_record(sl_gxf* gxf, sl_frame* frame) {
    if (!gxf || !frame)
        return SL_ERROR_INVALID_ARGUMENT;
    return gxf->record(frame, true);
}

sl_result sl_gxf_record_more(sl_gxf* gxf, sl_frame* frame) {
    if (!gxf || !frame)
        return SL_ERROR_INVALID_ARGUMENT;
    return gxf->record(frame, false);
}

int sl_gxf_material(const sl_gx_material* material, sl_gx_primitive primitive, sl_material_desc* out,
                    sl_combiner_desc* combiner) {
    sl_material_desc d{};
    const bool draws = material && native_state(*material, mesh_kind(primitive) == SL_PRIMITIVE_TRIANGLES, d);
    if (combiner) {
        *combiner = {};
        if (draws) {
            combiner_of(*material, *combiner);
            d.combiner = combiner;
            d.alpha_cutoff = 0.0f; // the combiner's alpha test decides
        }
    }
    if (out)
        *out = draws ? d : sl_material_desc{};
    return draws ? 1 : 0;
}

void sl_gxf_sampler(const sl_gx_texmap* texmap, sl_sampler_desc* out) {
    if (!out)
        return;
    *out = {};
    if (!texmap)
        return;
    const uint32_t min = texmap->min_filter;
    out->wrap_u = native_wrap(texmap->wrap_s);
    out->wrap_v = native_wrap(texmap->wrap_t);
    out->min_filter = min == SL_GX_NEAR || min == SL_GX_NEAR_MIP_NEAR || min == SL_GX_NEAR_MIP_LIN ? SL_FILTER_NEAREST
                                                                                                   : SL_FILTER_LINEAR;
    out->mag_filter = texmap->mag_filter == SL_GX_NEAR ? SL_FILTER_NEAREST : SL_FILTER_LINEAR;
    out->mip_filter = min == SL_GX_NEAR_MIP_LIN || min == SL_GX_LIN_MIP_LIN ? SL_FILTER_LINEAR : SL_FILTER_NEAREST;
    out->min_lod = texmap->min_lod;
    out->max_lod = texmap->max_lod;
    out->lod_bias = texmap->lod_bias;
}

uint32_t sl_gxf_recorded_vertices(const sl_gxf* gxf, const sl_gxf_vertex** vertices) {
    if (vertices)
        *vertices = gxf ? gxf->recorded.data() : nullptr;
    return gxf ? static_cast<uint32_t>(gxf->recorded.size()) : 0;
}

sl_mat44 sl_gxf_projection(const sl_gx_register_state* registers) {
    sl_mat44 m{};
    if (!registers)
        return sl_mat44_identity();
    const sl_gx_register_state& r = *registers;
    float p[6];
    for (uint32_t i = 0; i < 6; ++i)
        p[i] = xf_float(r, 0x1020 + i);
    if (r.xf[0x1026 - 0x1000] & 1u) { // orthographic
        m.m[0][0] = p[0];
        m.m[0][3] = p[1];
        m.m[1][1] = p[2];
        m.m[1][3] = p[3];
        m.m[3][3] = 1.0f;
    } else {
        m.m[0][0] = p[0];
        m.m[0][2] = p[1];
        m.m[1][1] = p[2];
        m.m[1][2] = p[3];
        m.m[3][2] = -1.0f;
    }
    m.m[2][2] = p[4];
    m.m[2][3] = p[5];
    // GX's depth runs from -w to 0; adding w moves it to core's 0 to w.
    for (uint32_t col = 0; col < 4; ++col)
        m.m[2][col] += m.m[3][col];
    // A viewport GX flips is drawn upright with y flipped here instead.
    if (raw_viewport(r).height < 0.0f)
        for (float& v : m.m[1])
            v = -v;
    return m;
}

sl_viewport sl_gxf_viewport(const sl_gx_register_state* registers) {
    if (!registers)
        return {};
    sl_viewport v = raw_viewport(*registers);
    if (v.height < 0.0f) {
        v.y += v.height;
        v.height = -v.height;
    }
    return v;
}

sl_rect sl_gxf_scissor(const sl_gx_register_state* registers) {
    if (!registers)
        return {};
    int32_t xoff, yoff, left, top, right, bottom;
    scissor_offset(*registers, xoff, yoff);
    scissor_corners(*registers, left, top, right, bottom);
    if (right < left || bottom < top)
        return {left - xoff, top - yoff, 0, 0};
    return {left - xoff, top - yoff, static_cast<uint32_t>(right - left + 1), static_cast<uint32_t>(bottom - top + 1)};
}

namespace {

// Row row of the 4-word-per-row matrix at XF memory address, times v.
float xf_dot(const uint32_t* xf_memory, uint32_t address, uint32_t row, const float (&v)[4]) {
    float sum = 0.0f;
    for (uint32_t col = 0; col < 4; ++col) {
        const uint32_t a = address + row * 4 + col;
        sum += (a < SL_GXF_XF_MEMORY_WORDS ? std::bit_cast<float>(xf_memory[a]) : 0.0f) * v[col];
    }
    return sum;
}

// A generator's output before the rasterizer's divide, as Dolphin's vertex shader generator computes it. depth
// bounds an emboss generator's chain of sources.
void texgen_output(const sl_gx_material& m, const uint32_t* xf_memory, const sl_gx_vertex& v,
                   const uint8_t (&colors)[2][4], uint32_t index, uint32_t depth, float (&out)[3]) {
    out[0] = out[1] = 0.0f;
    out[2] = 1.0f;
    if (index >= m.xf_texgen_count || index >= 8 || depth > 8)
        return;
    const sl_gx_texgen& t = m.texgens[index];
    if (t.type == SL_GX_TEXGEN_EMBOSS) {
        // The light's offset along the normal is left out.
        texgen_output(m, xf_memory, v, colors, t.emboss_source, depth + 1, out);
        return;
    }
    if (t.type == SL_GX_TEXGEN_COLOR0 || t.type == SL_GX_TEXGEN_COLOR1) {
        // The lit channel's red and green.
        const uint8_t (&color)[4] = colors[t.type == SL_GX_TEXGEN_COLOR1 ? 1 : 0];
        out[0] = static_cast<float>(color[0]) / 255.0f;
        out[1] = static_cast<float>(color[1]) / 255.0f;
        return;
    }
    if (t.type != SL_GX_TEXGEN_REGULAR)
        return;
    float coord[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    const float* source = nullptr;
    switch (t.row) {
    case SL_GX_ROW_POSITION: source = v.position; break;
    case SL_GX_ROW_NORMAL: source = v.normal; break;
    case SL_GX_ROW_BINORMAL: source = v.binormal; break;
    case SL_GX_ROW_TANGENT: source = v.tangent; break;
    case SL_GX_ROW_COLORS:
        for (uint32_t i = 0; i < 4; ++i)
            coord[i] = static_cast<float>(v.color[0][i]) / 255.0f;
        break;
    default:
        if (t.row >= SL_GX_ROW_TEX0 && t.row < SL_GX_ROW_TEX0 + 8) {
            coord[0] = v.texcoord[t.row - SL_GX_ROW_TEX0][0];
            coord[1] = v.texcoord[t.row - SL_GX_ROW_TEX0][1];
        }
        break;
    }
    if (source)
        for (uint32_t i = 0; i < 3; ++i)
            coord[i] = source[i];
    if (!t.abc1)
        coord[2] = 1.0f;

    const uint32_t matrix = uint32_t{v.texture_matrix[index]} * 4;
    out[0] = xf_dot(xf_memory, matrix, 0, coord);
    out[1] = xf_dot(xf_memory, matrix, 1, coord);
    out[2] = t.projected ? xf_dot(xf_memory, matrix, 2, coord) : 1.0f;
    if (!m.dual_texture)
        return;
    float post[4] = {out[0], out[1], out[2], 1.0f};
    if (t.post_normalize) {
        const float length = std::sqrt(post[0] * post[0] + post[1] * post[1] + post[2] * post[2]);
        if (length > 0.0f)
            for (uint32_t i = 0; i < 3; ++i)
                post[i] /= length;
    }
    // Post-transform matrices are 3 x 4, from XF memory 0x500.
    const uint32_t post_matrix = 0x500 + uint32_t{t.post_matrix} * 4;
    for (uint32_t row = 0; row < 3; ++row)
        out[row] = xf_dot(xf_memory, post_matrix, row, post);
}

void texcoord_of(const sl_gx_material& m, const uint32_t* xf_memory, const sl_gx_vertex& v,
                 const uint8_t (&colors)[2][4], uint32_t texcoord, const float (&offset)[2], float (&out)[2]) {
    float stq[3];
    texgen_output(m, xf_memory, v, colors, texcoord, 0, stq);
    const bool projected =
        texcoord < 8 && m.texgens[texcoord].projected && m.texgens[texcoord].type == SL_GX_TEXGEN_REGULAR;
    const float q = projected && stq[2] != 0.0f ? stq[2] : 1.0f;
    out[0] = (stq[0] + offset[0]) / q;
    out[1] = (stq[1] + offset[1]) / q;
}

} // namespace

void sl_gxf_texcoord(const sl_gx_material* material, const sl_gx_material_params* params, const uint32_t* xf_memory,
                     const sl_gx_vertex* vertex, uint32_t texcoord, float out[2]) {
    if (!out)
        return;
    out[0] = out[1] = 0.0f;
    if (!material || !xf_memory || !vertex)
        return;
    uint8_t colors[2][4];
    for (uint32_t c = 0; c < 2; ++c) {
        if (params && c < material->xf_channel_count)
            channel_color(*material, *params, xf_memory, *vertex, vertex->color[c], c, colors[c]);
        else
            std::memcpy(colors[c], vertex->color[c], sizeof colors[c]);
    }
    float uv[2];
    texcoord_of(*material, xf_memory, *vertex, colors, texcoord, {0.0f, 0.0f}, uv);
    out[0] = uv[0];
    out[1] = uv[1];
}

void sl_gxf_channel_color(const sl_gx_material* material, const sl_gx_material_params* params,
                          const uint32_t* xf_memory, const sl_gx_vertex* vertex, uint32_t channel, uint8_t out[4]) {
    if (!out)
        return;
    std::memset(out, 0, 4);
    if (!material || !params || !xf_memory || !vertex || channel > 1)
        return;
    uint8_t color[4];
    channel_color(*material, *params, xf_memory, *vertex, vertex->color[channel], channel, color);
    std::memcpy(out, color, sizeof color);
}
