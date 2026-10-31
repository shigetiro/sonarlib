// GX materials from register state (material.h). The BP registers' bit layouts, and the mask's behavior, are those
// of Dolphin's Source/Core/VideoCommon/BPMemory.h and BPStructs.cpp (GPL-2.0-or-later).
#include <sonar/gx/material.h>

#include <sonar/base/endian.h>

#include <cstddef>

namespace {

enum : uint32_t {
    gen_mode = 0x00,
    tev_order = 0x28,
    z_mode = 0x40,
    blend_mode = 0x41,
    constant_alpha = 0x42,
    pe_control = 0x43,
    tev_color_env = 0xC0,
    tev_color = 0xE0,
    alpha_compare = 0xF3,
    ztex_bias = 0xF4,
    ztex_mode = 0xF5,
    tev_ksel = 0xF6,
    bp_mask = 0xFE,
};

// XF registers, from 0x1000.
enum : uint32_t {
    xf_channel_count = 0x09,
    xf_ambient = 0x0A,
    xf_material = 0x0C,
    xf_channel = 0x0E,
    xf_dual_texture = 0x12,
    xf_texgen_count = 0x3F,
    xf_texgen = 0x40,
    xf_post_texgen = 0x50,
};

constexpr uint32_t all_bits = 0xFFFFFF;
constexpr uint32_t xf_first = 0x1000;

static_assert(sizeof(sl_gx_tev_stage) == 25, "sl_gx_tev_stage has padding");
static_assert(sizeof(sl_gx_texgen) == 8 && sizeof(sl_gx_channel_ctrl) == 6, "a vertex-side struct has padding");
static_assert(sizeof(sl_gx_material) == 540 && offsetof(sl_gx_material, ztex_bias) == 536,
              "sl_gx_material has padding");

constexpr uint8_t bits(uint32_t v, uint32_t shift, uint32_t count) {
    return static_cast<uint8_t>((v >> shift) & ((1u << count) - 1));
}

constexpr int16_t signed11(uint32_t v, uint32_t shift) {
    const auto u = static_cast<int32_t>((v >> shift) & 0x7FF);
    return static_cast<int16_t>(u >= 0x400 ? u - 0x800 : u);
}

// The color and alpha combiners share their layout from bit 16: bias, op, clamp, scale, dest. A bias of 3 makes
// the op a comparison, and the scale its width.
sl_gx_tev_combiner combiner(uint32_t v, uint32_t input_bits, uint32_t input_shift) {
    sl_gx_tev_combiner c{};
    c.d = bits(v, input_shift, input_bits);
    c.c = bits(v, input_shift + input_bits, input_bits);
    c.b = bits(v, input_shift + 2 * input_bits, input_bits);
    c.a = bits(v, input_shift + 3 * input_bits, input_bits);
    const uint8_t bias = bits(v, 16, 2), op = bits(v, 18, 1), scale = bits(v, 20, 2);
    if (bias == 3) {
        c.op = static_cast<uint8_t>(SL_GX_TEV_COMP_R8_GT + (scale << 1) + op);
    } else {
        c.op = op;
        c.bias = bias;
        c.scale = scale;
    }
    c.clamp = bits(v, 19, 1);
    c.dest = bits(v, 22, 2);
    return c;
}

// The rasterized color a stage's order selects; the reserved selections read as zero.
uint8_t channel(uint8_t hw) {
    switch (hw) {
    case 0: return SL_GX_COLOR0A0;
    case 1: return SL_GX_COLOR1A1;
    case 5: return SL_GX_ALPHA_BUMP;
    case 6: return SL_GX_ALPHA_BUMPN;
    default: return SL_GX_COLOR_ZERO;
    }
}

// A lighting channel's control. GX's attenuation functions set two bits: not NONE, and not SPEC.
sl_gx_channel_ctrl channel_ctrl(uint32_t v) {
    static constexpr uint8_t attenuation[4] = {SL_GX_AF_NONE, SL_GX_AF_SPEC, SL_GX_AF_NONE, SL_GX_AF_SPOT};
    sl_gx_channel_ctrl c{};
    c.material_src = bits(v, 0, 1);
    c.lighting = bits(v, 1, 1);
    c.lights = static_cast<uint8_t>(bits(v, 2, 4) | bits(v, 11, 4) << 4);
    c.ambient_src = bits(v, 6, 1);
    c.diffuse = bits(v, 7, 2);
    c.attenuation = attenuation[bits(v, 9, 2)];
    return c;
}

sl_gx_texgen texgen(uint32_t info, uint32_t post) {
    sl_gx_texgen t{};
    t.projected = bits(info, 1, 1);
    t.abc1 = bits(info, 2, 1);
    t.type = bits(info, 4, 3);
    t.row = bits(info, 7, 5);
    t.emboss_source = bits(info, 12, 3);
    t.emboss_light = bits(info, 15, 3);
    t.post_matrix = bits(post, 0, 6);
    t.post_normalize = bits(post, 8, 1);
    return t;
}

// An XF color register: red in the top byte, alpha in the bottom.
void rgba8(uint32_t v, uint8_t (&out)[4]) {
    for (uint32_t i = 0; i < 4; ++i)
        out[i] = bits(v, 24 - 8 * i, 8);
}

} // namespace

void sl_gx_register_state_init(sl_gx_register_state* state) {
    if (!state)
        return;
    *state = sl_gx_register_state{};
    state->bp[bp_mask] = all_bits;
}

void sl_gx_register_bp_write(sl_gx_register_state* state, uint32_t value) {
    if (!state)
        return;
    const uint32_t reg = value >> 24;
    const uint32_t mask = state->bp[bp_mask] & all_bits;
    const uint32_t v = (state->bp[reg] & ~mask & all_bits) | (value & mask);
    state->bp[reg] = v;
    if (reg != bp_mask)
        state->bp[bp_mask] = all_bits;
    if (reg >= tev_color && reg < tev_color + 8)
        (bits(v, 23, 1) ? state->konst_color : state->tev_color)[reg - tev_color] = v;
}

void sl_gx_register_xf_write(sl_gx_register_state* state, uint32_t address, const void* values, uint32_t count) {
    if (!state || (!values && count))
        return;
    const auto* p = static_cast<const unsigned char*>(values);
    for (uint32_t i = 0; i < count; ++i) {
        const uint64_t a = uint64_t{address} + i;
        if (a >= xf_first && a < xf_first + SL_GX_XF_REGISTER_COUNT)
            state->xf[a - xf_first] = sl_load_be32(p + size_t{i} * 4);
    }
}

void sl_gx_material_decode(const sl_gx_register_state* state, sl_gx_material* material) {
    if (!material)
        return;
    sl_gx_material m{};
    if (!state) {
        *material = m;
        return;
    }
    const uint32_t* bp = state->bp;

    const uint32_t gen = bp[gen_mode];
    m.texgen_count = bits(gen, 0, 4);
    m.channel_count = bits(gen, 4, 3);
    m.stage_count = static_cast<uint8_t>(bits(gen, 10, 4) + 1);
    // The GPU numbers culling back and front faces the other way round from GX.
    static constexpr uint8_t cull[4] = {SL_GX_CULL_NONE, SL_GX_CULL_BACK, SL_GX_CULL_FRONT, SL_GX_CULL_ALL};
    m.cull = cull[bits(gen, 14, 2)];
    m.indirect_count = bits(gen, 16, 3);
    m.depth_freeze = bits(gen, 19, 1);

    for (uint32_t s = 0; s < m.stage_count; ++s) {
        sl_gx_tev_stage& stage = m.stages[s];
        const uint32_t alpha = bp[tev_color_env + 2 * s + 1];
        stage.color = combiner(bp[tev_color_env + 2 * s], 4, 0);
        stage.alpha = combiner(alpha, 3, 4);
        stage.ras_swap = bits(alpha, 0, 2);
        stage.tex_swap = bits(alpha, 2, 2);

        const uint32_t order = bp[tev_order + s / 2], shift = (s & 1) * 12;
        stage.texmap = bits(order, shift + 6, 1) ? bits(order, shift, 3) : static_cast<uint8_t>(SL_GX_TEXMAP_NULL);
        stage.texcoord = bits(order, shift + 3, 3);
        stage.channel = channel(bits(order, shift + 7, 3));

        const uint32_t ksel = bp[tev_ksel + s / 2];
        stage.konst_color = bits(ksel, (s & 1) ? 14 : 4, 5);
        stage.konst_alpha = bits(ksel, (s & 1) ? 19 : 9, 5);
    }
    // Swap table n takes red and green from ksel 2n, blue and alpha from ksel 2n + 1.
    for (uint32_t n = 0; n < 4; ++n) {
        for (uint32_t half = 0; half < 2; ++half) {
            const uint32_t ksel = bp[tev_ksel + 2 * n + half];
            m.swap[n][2 * half] = bits(ksel, 0, 2);
            m.swap[n][2 * half + 1] = bits(ksel, 2, 2);
        }
    }

    const uint32_t alpha = bp[alpha_compare];
    m.alpha_ref0 = bits(alpha, 0, 8);
    m.alpha_ref1 = bits(alpha, 8, 8);
    m.alpha_comp0 = bits(alpha, 16, 3);
    m.alpha_comp1 = bits(alpha, 19, 3);
    m.alpha_op = bits(alpha, 22, 2);

    const uint32_t blend = bp[blend_mode];
    if (bits(blend, 0, 1))
        m.blend_mode = bits(blend, 11, 1) ? SL_GX_BM_SUBTRACT : SL_GX_BM_BLEND;
    else
        m.blend_mode = bits(blend, 1, 1) ? SL_GX_BM_LOGIC : SL_GX_BM_NONE;
    m.dither = bits(blend, 2, 1);
    m.color_write = bits(blend, 3, 1);
    m.alpha_write = bits(blend, 4, 1);
    m.blend_dst = bits(blend, 5, 3);
    m.blend_src = bits(blend, 8, 3);
    m.logic_op = bits(blend, 12, 4);

    const uint32_t konst_alpha = bp[constant_alpha];
    m.dst_alpha = bits(konst_alpha, 0, 8);
    m.dst_alpha_enable = bits(konst_alpha, 8, 1);

    const uint32_t z = bp[z_mode];
    m.depth_test = bits(z, 0, 1);
    m.depth_func = bits(z, 1, 3);
    m.depth_write = bits(z, 4, 1);

    const uint32_t pe = bp[pe_control];
    m.pixel_format = bits(pe, 0, 3);
    m.depth_format = bits(pe, 3, 3);
    m.early_depth = bits(pe, 6, 1);

    m.ztex_bias = bp[ztex_bias] & all_bits;
    m.ztex_format = bits(bp[ztex_mode], 0, 2);
    m.ztex_op = bits(bp[ztex_mode], 2, 2);

    const uint32_t* xf = state->xf;
    m.xf_texgen_count = bits(xf[xf_texgen_count], 0, 4);
    m.xf_channel_count = bits(xf[xf_channel_count], 0, 2);
    m.dual_texture = bits(xf[xf_dual_texture], 0, 1);
    for (uint32_t i = 0; i < m.xf_texgen_count && i < 8; ++i)
        m.texgens[i] = texgen(xf[xf_texgen + i], xf[xf_post_texgen + i]);
    for (uint32_t i = 0; i < m.xf_channel_count && i < 2; ++i) {
        m.channels[i] = channel_ctrl(xf[xf_channel + i]);
        m.channels[2 + i] = channel_ctrl(xf[xf_channel + 2 + i]);
    }
    *material = m;
}

void sl_gx_material_colors_decode(const sl_gx_register_state* state, sl_gx_material_colors* colors) {
    if (!colors)
        return;
    *colors = sl_gx_material_colors{};
    if (!state)
        return;
    const auto unpack = [](const uint32_t (&regs)[8], int16_t (&out)[4][4]) {
        for (uint32_t i = 0; i < 4; ++i) {
            const uint32_t ra = regs[2 * i], bg = regs[2 * i + 1];
            out[i][0] = signed11(ra, 0);
            out[i][1] = signed11(bg, 12);
            out[i][2] = signed11(bg, 0);
            out[i][3] = signed11(ra, 12);
        }
    };
    unpack(state->tev_color, colors->tev);
    unpack(state->konst_color, colors->konst);
    for (uint32_t i = 0; i < 2; ++i) {
        rgba8(state->xf[xf_ambient + i], colors->ambient[i]);
        rgba8(state->xf[xf_material + i], colors->material[i]);
    }
}
