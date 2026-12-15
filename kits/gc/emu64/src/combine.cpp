// SPDX-License-Identifier: GPL-3.0-or-later
// emu64's combiner (combine.hpp): emu64::combine and the combine_tev, combine_manual and combine_auto it calls, and the
// TEV state of emu64_init, from src/static/libforest/emu64/emu64.c in the Animal Crossing decompilation (ac-decomp).
// Each GX call becomes the stage fields it sets; a null texture, coordinates or color in GXSetTevOrder become what
// GX writes for them: no texture, coordinates 0 and color zero. emu64's tables and its hand-mapped modes are copied
// as they are, with their quirks: combine_auto rejects a mode whose second cycle's alpha reads TEXEL1 even in one
// cycle, and always maps the second cycle in two.
#include "combine.hpp"

#include <cstdint>

namespace {

// GX's inputs, as emu64's calls name them.
constexpr uint8_t CC_CPREV = SL_CC_CPREV, CC_APREV = SL_CC_APREV, CC_A0 = SL_CC_A0, CC_C1 = SL_CC_C1, CC_A1 = SL_CC_A1,
                  CC_C2 = SL_CC_C2, CC_A2 = SL_CC_A2, CC_TEXC = SL_CC_TEXC, CC_TEXA = SL_CC_TEXA, CC_RASC = SL_CC_RASC,
                  CC_RASA = SL_CC_RASA, CC_ONE = SL_CC_ONE, CC_HALF = SL_CC_HALF, CC_ZERO = SL_CC_ZERO;
constexpr uint8_t CA_APREV = SL_CA_APREV, CA_A0 = SL_CA_A0, CA_A1 = SL_CA_A1, CA_A2 = SL_CA_A2, CA_TEXA = SL_CA_TEXA,
                  CA_RASA = SL_CA_RASA, CA_KONST = SL_CA_KONST, CA_ZERO = SL_CA_ZERO;
constexpr uint8_t ADD = SL_TEV_ADD, SUB = SL_TEV_SUB;

// emu64's GX input for each of N64's: tblc by color input and slot a, b, c and d; tbla by alpha input, for slots a, b
// and d, then c.
constexpr uint8_t tblc[32][4] = {
    {CC_CPREV, CC_CPREV, CC_CPREV, CC_CPREV}, {CC_TEXC, CC_TEXC, CC_TEXC, CC_TEXC},
    {CC_TEXC, CC_TEXC, CC_TEXC, CC_TEXC},     {CC_C1, CC_C1, CC_C1, CC_C1},
    {CC_RASC, CC_RASC, CC_RASC, CC_RASC},     {CC_C2, CC_C2, CC_C2, CC_C2},
    {CC_ONE, CC_HALF, CC_HALF, CC_ONE},       {CC_HALF, CC_HALF, CC_APREV, CC_ZERO},
    {CC_ZERO, CC_ZERO, CC_TEXA, CC_ZERO},     {CC_ZERO, CC_ZERO, CC_TEXA, CC_ZERO},
    {CC_ZERO, CC_ZERO, CC_A1, CC_ZERO},       {CC_ZERO, CC_ZERO, CC_RASA, CC_ZERO},
    {CC_ZERO, CC_ZERO, CC_A2, CC_ZERO},       {CC_ZERO, CC_ZERO, CC_HALF, CC_ZERO},
    {CC_ZERO, CC_ZERO, CC_A0, CC_ZERO},       {CC_ZERO, CC_ZERO, CC_HALF, CC_ZERO},
    {CC_ZERO, CC_ZERO, CC_ZERO, CC_ZERO},     {CC_ZERO, CC_ZERO, CC_ZERO, CC_ZERO},
    {CC_ZERO, CC_ZERO, CC_ZERO, CC_ZERO},     {CC_ZERO, CC_ZERO, CC_ZERO, CC_ZERO},
    {CC_ZERO, CC_ZERO, CC_ZERO, CC_ZERO},     {CC_ZERO, CC_ZERO, CC_ZERO, CC_ZERO},
    {CC_ZERO, CC_ZERO, CC_ZERO, CC_ZERO},     {CC_ZERO, CC_ZERO, CC_ZERO, CC_ZERO},
    {CC_ZERO, CC_ZERO, CC_ZERO, CC_ZERO},     {CC_ZERO, CC_ZERO, CC_ZERO, CC_ZERO},
    {CC_ZERO, CC_ZERO, CC_ZERO, CC_ZERO},     {CC_ZERO, CC_ZERO, CC_ZERO, CC_ZERO},
    {CC_ZERO, CC_ZERO, CC_ZERO, CC_ZERO},     {CC_ZERO, CC_ZERO, CC_ZERO, CC_ZERO},
    {CC_ZERO, CC_ZERO, CC_ZERO, CC_ZERO},     {CC_ZERO, CC_ZERO, CC_ZERO, CC_ZERO},
};
constexpr uint8_t tbla[8][2] = {
    {CA_APREV, CA_KONST}, {CA_TEXA, CA_TEXA}, {CA_TEXA, CA_TEXA}, {CA_A1, CA_A1},
    {CA_RASA, CA_RASA},   {CA_A2, CA_A2},     {CA_KONST, CA_A0},  {CA_ZERO, CA_ZERO},
};

// N64's color (C_) and alpha (A_) inputs, by their gbi.h names.
constexpr uint8_t C_COMBINED = 0, C_TEXEL0 = 1, C_TEXEL1 = 2, C_PRIMITIVE = 3, C_SHADE = 4, C_ENVIRONMENT = 5, C_1 = 6,
                  C_NOISE = 7, C_TEXEL1_ALPHA = 9, C_PRIMITIVE_ALPHA = 10, C_ENV_ALPHA = 12, C_PRIM_LOD_FRAC = 14,
                  C_0 = 31;
constexpr uint8_t A_COMBINED = 0, A_TEXEL0 = 1, A_TEXEL1 = 2, A_PRIMITIVE = 3, A_SHADE = 4, A_ENVIRONMENT = 5,
                  A_PRIM_LOD_FRAC = 6, A_1 = 6, A_0 = 7;
constexpr uint8_t texel1 = C_TEXEL1; // the same in both

// A G_SETCOMBINE command's fields, as gbi.h's GCCc0w0, GCCc1w0, GCCc0w1 and GCCc1w1 lay them out.
struct Mode {
    uint8_t a0, c0, Aa0, Ac0, a1, c1, b0, b1, Aa1, Ac1, d0, Ab0, Ad0, d1, Ab1, Ad1;
};

// `n` bits of w from bit `shift`.
uint8_t bits(uint32_t w, unsigned shift, unsigned n) { return static_cast<uint8_t>(w >> shift & ((1u << n) - 1)); }

Mode fields(uint32_t w0, uint32_t w1) {
    const auto f = bits;
    return {f(w0, 20, 4), f(w0, 15, 5), f(w0, 12, 3), f(w0, 9, 3),  f(w0, 5, 4),  f(w0, 0, 5),
            f(w1, 28, 4), f(w1, 24, 4), f(w1, 21, 3), f(w1, 18, 3), f(w1, 15, 3), f(w1, 12, 3),
            f(w1, 9, 3),  f(w1, 6, 3),  f(w1, 3, 3),  f(w1, 0, 3)};
}

// A G_SETCOMBINE mode's two words as one, w0 high, as combine_manual's switch reads them.
constexpr uint64_t mode(uint32_t a0, uint32_t b0, uint32_t c0, uint32_t d0, uint32_t Aa0, uint32_t Ab0, uint32_t Ac0,
                        uint32_t Ad0, uint32_t a1, uint32_t b1, uint32_t c1, uint32_t d1, uint32_t Aa1, uint32_t Ab1,
                        uint32_t Ac1, uint32_t Ad1) {
    const uint32_t w0 = SL_EMU64_G_SETCOMBINE << 24 | (a0 & 15) << 20 | (c0 & 31) << 15 | (Aa0 & 7) << 12 |
                        (Ac0 & 7) << 9 | (a1 & 15) << 5 | (c1 & 31);
    const uint32_t w1 = (b0 & 15) << 28 | (b1 & 15) << 24 | (Aa1 & 7) << 21 | (Ac1 & 7) << 18 | (d0 & 7) << 15 |
                        (Ab0 & 7) << 12 | (Ad0 & 7) << 9 | (d1 & 7) << 6 | (Ab1 & 7) << 3 | (Ad1 & 7);
    return uint64_t{w0} << 32 | w1;
}

// gsDPSetCombineLERP's arguments, as combine_manual's cases give them.
#define MODE(a0, b0, c0, d0, Aa0, Ab0, Ac0, Ad0, a1, b1, c1, d1, Aa1, Ab1, Ac1, Ad1)                                   \
    mode(C_##a0, C_##b0, C_##c0, C_##d0, A_##Aa0, A_##Ab0, A_##Ac0, A_##Ad0, C_##a1, C_##b1, C_##c1, C_##d1, A_##Aa1,  \
         A_##Ab1, A_##Ac1, A_##Ad1)

// The texture, coordinates and color GXSetTevOrder gives a stage, as emu64 calls it.
enum class Order : uint8_t {
    tex0, // TEXCOORD0, TEXMAP0, COLOR0A0
    tex1, // TEXCOORD1, TEXMAP1, COLOR0A0
    ras,  // TEXCOORD_NULL, TEXMAP_NULL, COLOR0A0
    none  // TEXCOORD_NULL, TEXMAP_NULL, COLOR_NULL
};
constexpr Order TEX0 = Order::tex0, TEX1 = Order::tex1, RAS = Order::ras;

void set_order(sl_combiner_stage& s, Order order) {
    s.texture = order == Order::tex0 ? 0 : order == Order::tex1 ? 1 : SL_COMBINER_NO_TEXTURE;
    s.texcoord = order == Order::tex1 ? 1 : 0;
    s.channel = order == Order::none ? SL_COLOR_ZERO : SL_COLOR0A0;
}

void set_in(sl_combiner_unit& u, uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
    u.a = a;
    u.b = b;
    u.c = c;
    u.d = d;
}

// GXSetTevColorOp or GXSetTevAlphaOp with emu64's arguments: no bias, a scale of 1, clamped, to PREV.
void set_op(sl_combiner_unit& u, uint8_t op) {
    u.op = op;
    u.bias = SL_TB_ZERO;
    u.scale = SL_CS_SCALE_1;
    u.clamp = 1;
    u.dest = SL_TEVPREV;
}

// A stage that passes PREV on, or one of white and KONST alpha.
void set_pass(sl_combiner_stage& s) {
    set_in(s.color, CC_ZERO, CC_ZERO, CC_ZERO, CC_CPREV);
    set_in(s.alpha, CA_ZERO, CA_ZERO, CA_ZERO, CA_APREV);
    set_op(s.color, ADD);
    set_op(s.alpha, ADD);
}

void set_white(sl_combiner_stage& s) {
    set_in(s.color, CC_ZERO, CC_ZERO, CC_ZERO, CC_ONE);
    set_in(s.alpha, CA_ZERO, CA_ZERO, CA_ZERO, CA_KONST);
    set_op(s.color, ADD);
    set_op(s.alpha, ADD);
}

// combine_manual's cases: their stages, as each case leaves them after combine's reset.
struct Inputs {
    uint8_t a, b, c, d;
};
struct ManualStage {
    Inputs color, alpha;
    uint8_t color_op, alpha_op;
    Order order;
};
struct ManualMode {
    uint64_t mode;
    uint8_t stage_count;
    ManualStage stages[3];
};

constexpr ManualMode manual_modes[] = {
    {MODE(TEXEL0, 0, SHADE, TEXEL0, 0, 0, 0, TEXEL0, SHADE, ENVIRONMENT, PRIMITIVE, COMBINED, 0, 0, 0, COMBINED),
     3,
     {{{CC_ZERO, CC_RASC, CC_TEXC, CC_TEXC}, {CA_TEXA, CA_ZERO, CA_ZERO, CA_ZERO}, ADD, ADD, TEX0},
      {{CC_ZERO, CC_RASC, CC_C1, CC_CPREV}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_APREV}, ADD, ADD, RAS},
      {{CC_ZERO, CC_C2, CC_C1, CC_CPREV}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_APREV}, SUB, ADD, RAS}}},
    {MODE(NOISE, TEXEL0, PRIMITIVE, ENVIRONMENT, TEXEL0, 0, PRIMITIVE, 0, COMBINED, 0, SHADE, 0, 0, 0, 0, COMBINED),
     3,
     {{{CC_TEXC, CC_ZERO, CC_ZERO, CC_HALF}, {CA_ZERO, CA_TEXA, CA_A1, CA_ZERO}, SUB, ADD, TEX0},
      {{CC_ZERO, CC_CPREV, CC_C1, CC_C2}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_APREV}, ADD, ADD, RAS},
      {{CC_ZERO, CC_CPREV, CC_RASC, CC_ZERO}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_APREV}, ADD, ADD, RAS}}},
    {MODE(PRIMITIVE, ENVIRONMENT, TEXEL0, ENVIRONMENT, TEXEL0, TEXEL1, PRIMITIVE, 0, 0, 0, 0, COMBINED, 0, 0, 0,
          COMBINED),
     2,
     {{{CC_C2, CC_C1, CC_TEXC, CC_ZERO}, {CA_ZERO, CA_TEXA, CA_A1, CA_ZERO}, ADD, ADD, TEX0},
      {{CC_ZERO, CC_ZERO, CC_ZERO, CC_CPREV}, {CA_ZERO, CA_TEXA, CA_A1, CA_APREV}, ADD, SUB, TEX1}}},
    {MODE(TEXEL1, TEXEL0, PRIMITIVE_ALPHA, TEXEL0, SHADE, 0, PRIM_LOD_FRAC, 0, COMBINED, 0, SHADE, 0, 0, 0, 0,
          COMBINED),
     3,
     {{{CC_TEXC, CC_ZERO, CC_ZERO, CC_ZERO}, {CA_ZERO, CA_RASA, CA_A0, CA_ZERO}, ADD, ADD, TEX0},
      {{CC_CPREV, CC_TEXC, CC_A1, CC_ZERO}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_APREV}, ADD, ADD, TEX1},
      {{CC_ZERO, CC_CPREV, CC_RASC, CC_ZERO}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_APREV}, ADD, ADD, RAS}}},
    {MODE(TEXEL1, TEXEL0, PRIM_LOD_FRAC, TEXEL0, TEXEL1, 0, TEXEL0, 0, PRIMITIVE, ENVIRONMENT, COMBINED, ENVIRONMENT, 0,
          0, 0, COMBINED),
     3,
     {{{CC_TEXC, CC_ZERO, CC_ZERO, CC_ZERO}, {CA_TEXA, CA_ZERO, CA_ZERO, CA_ZERO}, ADD, ADD, TEX0},
      {{CC_CPREV, CC_TEXC, CC_A0, CC_ZERO}, {CA_ZERO, CA_APREV, CA_TEXA, CA_ZERO}, ADD, ADD, TEX1},
      {{CC_C2, CC_C1, CC_CPREV, CC_ZERO}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_APREV}, ADD, ADD, RAS}}},
    {MODE(TEXEL0, 0, TEXEL1, 0, TEXEL0, 0, TEXEL1, 0, PRIMITIVE, ENVIRONMENT, COMBINED, ENVIRONMENT, COMBINED, 0,
          PRIMITIVE, 0),
     3,
     {{{CC_TEXC, CC_ZERO, CC_ZERO, CC_ZERO}, {CA_TEXA, CA_ZERO, CA_ZERO, CA_ZERO}, ADD, ADD, TEX0},
      {{CC_ZERO, CC_CPREV, CC_TEXC, CC_ZERO}, {CA_ZERO, CA_APREV, CA_TEXA, CA_ZERO}, ADD, ADD, TEX1},
      {{CC_C2, CC_C1, CC_CPREV, CC_ZERO}, {CA_ZERO, CA_APREV, CA_A1, CA_ZERO}, ADD, ADD, RAS}}},
    {MODE(TEXEL1, TEXEL0, PRIM_LOD_FRAC, TEXEL0, TEXEL1, TEXEL0, PRIM_LOD_FRAC, TEXEL0, PRIMITIVE, ENVIRONMENT,
          COMBINED, ENVIRONMENT, COMBINED, 0, PRIMITIVE, 0),
     3,
     {{{CC_TEXC, CC_ZERO, CC_ZERO, CC_ZERO}, {CA_TEXA, CA_ZERO, CA_ZERO, CA_ZERO}, ADD, ADD, TEX0},
      {{CC_CPREV, CC_TEXC, CC_A0, CC_ZERO}, {CA_APREV, CA_TEXA, CA_A0, CA_ZERO}, ADD, ADD, TEX1},
      {{CC_C2, CC_C1, CC_CPREV, CC_ZERO}, {CA_ZERO, CA_APREV, CA_A1, CA_ZERO}, ADD, ADD, RAS}}},
    {MODE(TEXEL1, TEXEL0, PRIM_LOD_FRAC, TEXEL0, TEXEL1, TEXEL0, ENVIRONMENT, TEXEL0, PRIMITIVE, ENVIRONMENT, COMBINED,
          ENVIRONMENT, COMBINED, 0, PRIMITIVE, 0),
     3,
     {{{CC_TEXC, CC_ZERO, CC_ZERO, CC_ZERO}, {CA_TEXA, CA_ZERO, CA_ZERO, CA_ZERO}, ADD, ADD, TEX0},
      {{CC_CPREV, CC_TEXC, CC_A0, CC_ZERO}, {CA_APREV, CA_TEXA, CA_A2, CA_ZERO}, ADD, ADD, TEX1},
      {{CC_C2, CC_C1, CC_CPREV, CC_ZERO}, {CA_ZERO, CA_APREV, CA_A1, CA_ZERO}, ADD, ADD, RAS}}},
    {MODE(TEXEL0, 0, TEXEL1_ALPHA, 0, TEXEL0, 0, TEXEL1, 0, PRIMITIVE, ENVIRONMENT, COMBINED, ENVIRONMENT, COMBINED, 0,
          PRIMITIVE, 0),
     3,
     {{{CC_ZERO, CC_ZERO, CC_ZERO, CC_TEXC}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_TEXA}, ADD, ADD, TEX0},
      {{CC_ZERO, CC_CPREV, CC_TEXA, CC_ZERO}, {CA_ZERO, CA_APREV, CA_TEXA, CA_ZERO}, ADD, ADD, TEX1},
      {{CC_C2, CC_C1, CC_CPREV, CC_ZERO}, {CA_ZERO, CA_APREV, CA_A1, CA_ZERO}, ADD, ADD, RAS}}},
    {MODE(0, 0, 0, PRIMITIVE, TEXEL1, TEXEL0, PRIM_LOD_FRAC, TEXEL0, 0, 0, 0, COMBINED, COMBINED, 0, PRIMITIVE, 0),
     3,
     {{{CC_ZERO, CC_ZERO, CC_ZERO, CC_C1}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_TEXA}, ADD, ADD, TEX0},
      {{CC_ZERO, CC_ZERO, CC_ZERO, CC_CPREV}, {CA_APREV, CA_TEXA, CA_A0, CA_ZERO}, ADD, ADD, TEX1},
      {{CC_ZERO, CC_ZERO, CC_ZERO, CC_CPREV}, {CA_ZERO, CA_APREV, CA_A1, CA_ZERO}, ADD, ADD, RAS}}},
    {MODE(PRIMITIVE, ENVIRONMENT, TEXEL0, ENVIRONMENT, TEXEL1, TEXEL0, PRIM_LOD_FRAC, TEXEL0, COMBINED, 0, SHADE, 0,
          COMBINED, 0, PRIMITIVE, 0),
     3,
     {{{CC_TEXC, CC_C1, CC_C2, CC_ZERO}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_TEXA}, ADD, ADD, TEX0},
      {{CC_ZERO, CC_CPREV, CC_RASC, CC_ZERO}, {CA_APREV, CA_TEXA, CA_A0, CA_ZERO}, ADD, ADD, TEX1},
      {{CC_ZERO, CC_ZERO, CC_ZERO, CC_CPREV}, {CA_ZERO, CA_APREV, CA_A1, CA_ZERO}, ADD, ADD, RAS}}},
    {MODE(0, 0, 0, PRIMITIVE, TEXEL1, TEXEL0, PRIM_LOD_FRAC, TEXEL0, SHADE, 0, COMBINED, 0, COMBINED, 0, PRIMITIVE, 0),
     3,
     {{{CC_ZERO, CC_RASC, CC_C1, CC_ZERO}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_TEXA}, ADD, ADD, TEX0},
      {{CC_ZERO, CC_ZERO, CC_ZERO, CC_CPREV}, {CA_APREV, CA_TEXA, CA_A0, CA_ZERO}, ADD, ADD, TEX1},
      {{CC_ZERO, CC_ZERO, CC_ZERO, CC_CPREV}, {CA_ZERO, CA_APREV, CA_A1, CA_ZERO}, ADD, ADD, RAS}}},
    {MODE(TEXEL1, 0, TEXEL0, TEXEL0, TEXEL1, 0, TEXEL0, 0, PRIMITIVE, 0, SHADE, COMBINED, 0, 0, 0, COMBINED),
     3,
     {{{CC_ZERO, CC_ZERO, CC_ZERO, CC_TEXC}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_TEXA}, ADD, ADD, TEX0},
      {{CC_ZERO, CC_CPREV, CC_TEXC, CC_CPREV}, {CA_ZERO, CA_APREV, CA_TEXA, CA_ZERO}, ADD, ADD, TEX1},
      {{CC_ZERO, CC_RASC, CC_C1, CC_CPREV}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_APREV}, ADD, ADD, RAS}}},
    {MODE(TEXEL1, TEXEL0, PRIM_LOD_FRAC, TEXEL0, TEXEL1, 0, TEXEL0, 0, PRIMITIVE, ENVIRONMENT, COMBINED, ENVIRONMENT,
          COMBINED, 0, PRIMITIVE, 0),
     3,
     {{{CC_TEXC, CC_ZERO, CC_ZERO, CC_ZERO}, {CA_ZERO, CA_TEXA, CA_A1, CA_ZERO}, ADD, ADD, TEX0},
      {{CC_CPREV, CC_TEXC, CC_A0, CC_ZERO}, {CA_ZERO, CA_TEXA, CA_APREV, CA_ZERO}, ADD, ADD, TEX1},
      {{CC_C2, CC_C1, CC_CPREV, CC_ZERO}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_APREV}, ADD, ADD, RAS}}},
    {MODE(TEXEL0, 0, TEXEL1_ALPHA, 0, TEXEL0, 0, TEXEL1, 0, PRIMITIVE, 0, SHADE, COMBINED, COMBINED, 0, PRIM_LOD_FRAC,
          PRIMITIVE),
     3,
     {{{CC_ZERO, CC_ZERO, CC_ZERO, CC_TEXC}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_TEXA}, ADD, ADD, TEX0},
      {{CC_ZERO, CC_CPREV, CC_TEXA, CC_ZERO}, {CA_ZERO, CA_APREV, CA_TEXA, CA_ZERO}, ADD, ADD, TEX1},
      {{CC_ZERO, CC_C1, CC_RASC, CC_CPREV}, {CA_ZERO, CA_APREV, CA_A0, CA_A1}, ADD, ADD, RAS}}},
    {MODE(TEXEL0, 0, TEXEL1_ALPHA, 0, TEXEL0, 0, TEXEL1, 0, PRIMITIVE, 0, SHADE, COMBINED, COMBINED, 0, PRIM_LOD_FRAC,
          0),
     3,
     {{{CC_ZERO, CC_ZERO, CC_ZERO, CC_TEXC}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_TEXA}, ADD, ADD, TEX0},
      {{CC_ZERO, CC_CPREV, CC_TEXA, CC_ZERO}, {CA_ZERO, CA_APREV, CA_TEXA, CA_ZERO}, ADD, ADD, TEX1},
      {{CC_ZERO, CC_C1, CC_RASC, CC_CPREV}, {CA_ZERO, CA_APREV, CA_A0, CA_A1}, ADD, ADD, RAS}}},
    {MODE(TEXEL1, TEXEL0, PRIM_LOD_FRAC, TEXEL0, 0, 0, 0, TEXEL0, COMBINED, 0, SHADE, 0, 0, 0, 0, COMBINED),
     3,
     {{{CC_ZERO, CC_ZERO, CC_ZERO, CC_TEXC}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_TEXA}, ADD, ADD, TEX0},
      {{CC_CPREV, CC_TEXC, CC_A0, CC_ZERO}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_APREV}, ADD, ADD, TEX1},
      {{CC_ZERO, CC_CPREV, CC_RASC, CC_ZERO}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_APREV}, ADD, ADD, RAS}}},
    {MODE(1, 0, TEXEL0, TEXEL0, 0, 0, 0, TEXEL0, COMBINED, 0, SHADE, TEXEL1, 0, 0, 0, COMBINED),
     2,
     {{{CC_ZERO, CC_TEXC, CC_RASC, CC_TEXC}, {CA_TEXA, CA_ZERO, CA_ZERO, CA_ZERO}, ADD, ADD, TEX0},
      {{CC_ZERO, CC_TEXC, CC_RASC, CC_CPREV}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_APREV}, ADD, ADD, TEX0}}},
    {MODE(PRIMITIVE, 0, PRIM_LOD_FRAC, ENVIRONMENT, 0, 0, 0, TEXEL0, TEXEL1, 0, COMBINED, 0, 0, 0, 0, COMBINED),
     2,
     {{{CC_ZERO, CC_C1, CC_A0, CC_C2}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_ZERO}, ADD, ADD, TEX0},
      {{CC_ZERO, CC_CPREV, CC_TEXC, CC_CPREV}, {CA_TEXA, CA_ZERO, CA_ZERO, CA_ZERO}, ADD, ADD, TEX0}}},
    {MODE(PRIMITIVE, SHADE, PRIM_LOD_FRAC, SHADE, 0, 0, 0, TEXEL0, TEXEL1, 0, COMBINED, 0, 0, 0, 0, COMBINED),
     2,
     {{{CC_RASC, CC_C1, CC_A0, CC_ZERO}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_ZERO}, ADD, ADD, RAS},
      {{CC_ZERO, CC_CPREV, CC_TEXC, CC_ZERO}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_TEXA}, ADD, ADD, TEX0}}},
    {MODE(0, 0, 0, PRIMITIVE, TEXEL0, 0, TEXEL1, 0, 0, 0, 0, COMBINED, COMBINED, 0, PRIM_LOD_FRAC, 0),
     2,
     {{{CC_C1, CC_ZERO, CC_ZERO, CC_ZERO}, {CA_ZERO, CA_TEXA, CA_A0, CA_ZERO}, ADD, ADD, TEX0},
      {{CC_ZERO, CC_ZERO, CC_ZERO, CC_CPREV}, {CA_ZERO, CA_APREV, CA_TEXA, CA_ZERO}, ADD, ADD, TEX1}}},
    {MODE(PRIMITIVE, TEXEL1, TEXEL0, TEXEL1, TEXEL0, 0, TEXEL1, 0, 0, 0, 0, COMBINED, 0, 0, 0, COMBINED),
     2,
     {{{CC_TEXC, CC_ZERO, CC_ZERO, CC_ZERO}, {CA_TEXA, CA_ZERO, CA_ZERO, CA_ZERO}, ADD, ADD, TEX0},
      {{CC_TEXC, CC_C1, CC_CPREV, CC_ZERO}, {CA_ZERO, CA_APREV, CA_TEXA, CA_ZERO}, ADD, ADD, TEX1}}},
    {MODE(PRIMITIVE, 0, SHADE, ENVIRONMENT, TEXEL0, 0, TEXEL1, 0, TEXEL0, 0, PRIM_LOD_FRAC, COMBINED, 0, 0, 0,
          COMBINED),
     2,
     {{{CC_ZERO, CC_RASC, CC_C1, CC_C2}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_TEXA}, ADD, ADD, TEX0},
      {{CC_ZERO, CC_TEXC, CC_A0, CC_CPREV}, {CA_ZERO, CA_APREV, CA_TEXA, CA_ZERO}, ADD, ADD, TEX1}}},
    {MODE(PRIMITIVE, 0, SHADE, ENVIRONMENT, TEXEL0, 0, TEXEL1, TEXEL1, TEXEL1, 0, PRIM_LOD_FRAC, COMBINED, 0, 0, 0,
          COMBINED),
     2,
     {{{CC_ZERO, CC_TEXC, CC_A0, CC_C2}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_TEXA}, ADD, ADD, TEX0},
      {{CC_ZERO, CC_RASC, CC_C1, CC_CPREV}, {CA_ZERO, CA_APREV, CA_TEXA, CA_TEXA}, ADD, ADD, TEX1}}},
    {MODE(1, 0, PRIMITIVE, TEXEL0, TEXEL0, 0, TEXEL1, 0, COMBINED, 0, SHADE, TEXEL1, 0, 0, 0, COMBINED),
     2,
     {{{CC_ZERO, CC_TEXC, CC_RASC, CC_TEXC}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_TEXA}, ADD, ADD, TEX0},
      {{CC_ZERO, CC_RASC, CC_C1, CC_CPREV}, {CA_ZERO, CA_APREV, CA_TEXA, CA_ZERO}, ADD, ADD, TEX1}}},
    {MODE(TEXEL0, 0, ENV_ALPHA, 0, TEXEL0, 0, TEXEL1, 0, PRIMITIVE, 0, PRIMITIVE_ALPHA, COMBINED, COMBINED, 0,
          PRIM_LOD_FRAC, 0),
     2,
     {{{CC_ZERO, CC_TEXC, CC_A2, CC_ZERO}, {CA_ZERO, CA_TEXA, CA_A0, CA_ZERO}, ADD, ADD, TEX0},
      {{CC_ZERO, CC_C1, CC_A1, CC_CPREV}, {CA_ZERO, CA_APREV, CA_TEXA, CA_ZERO}, ADD, ADD, TEX1}}},
    {MODE(1, 0, PRIMITIVE, TEXEL0, TEXEL1, 0, TEXEL0, 0, COMBINED, 0, SHADE, TEXEL0, COMBINED, 0, PRIM_LOD_FRAC, 0),
     2,
     {{{CC_TEXC, CC_ZERO, CC_ZERO, CC_C1}, {CA_ZERO, CA_TEXA, CA_A0, CA_ZERO}, ADD, ADD, TEX0},
      {{CC_ZERO, CC_CPREV, CC_RASC, CC_TEXC}, {CA_ZERO, CA_APREV, CA_TEXA, CA_ZERO}, ADD, ADD, TEX1}}},
    {MODE(PRIMITIVE, ENVIRONMENT, TEXEL0, ENVIRONMENT, TEXEL0, 0, TEXEL1, TEXEL1, 0, 0, 0, COMBINED, COMBINED, 0,
          PRIM_LOD_FRAC, 0),
     2,
     {{{CC_C2, CC_C1, CC_TEXC, CC_ZERO}, {CA_ZERO, CA_TEXA, CA_A0, CA_A0}, ADD, ADD, TEX0},
      {{CC_ZERO, CC_ZERO, CC_ZERO, CC_CPREV}, {CA_ZERO, CA_TEXA, CA_APREV, CA_ZERO}, ADD, ADD, TEX1}}},
    {MODE(0, 0, 0, TEXEL0, 0, 0, 0, TEXEL1, 0, 0, 0, COMBINED, 0, 0, 0, COMBINED),
     2,
     {{{CC_ZERO, CC_ZERO, CC_ZERO, CC_TEXC}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_ZERO}, ADD, ADD, TEX0},
      {{CC_ZERO, CC_ZERO, CC_ZERO, CC_CPREV}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_TEXA}, ADD, ADD, TEX1}}},
    {MODE(1, 0, PRIMITIVE, TEXEL0, TEXEL1, 0, PRIMITIVE, 0, COMBINED, 0, SHADE, TEXEL1, 0, 0, 0, COMBINED),
     2,
     {{{CC_ZERO, CC_TEXC, CC_RASC, CC_TEXC}, {CA_ZERO, CA_ZERO, CA_ZERO, CA_A1}, ADD, ADD, TEX0},
      {{CC_ZERO, CC_C1, CC_RASC, CC_CPREV}, {CA_ZERO, CA_APREV, CA_TEXA, CA_ZERO}, ADD, ADD, TEX1}}},
    {MODE(0, 0, 0, PRIMITIVE, TEXEL0, 0, TEXEL1, 0, 0, 0, 0, COMBINED, COMBINED, 0, PRIMITIVE, 0),
     2,
     {{{CC_ZERO, CC_ZERO, CC_ZERO, CC_C1}, {CA_ZERO, CA_TEXA, CA_A1, CA_ZERO}, ADD, ADD, TEX0},
      {{CC_ZERO, CC_ZERO, CC_ZERO, CC_CPREV}, {CA_ZERO, CA_TEXA, CA_APREV, CA_ZERO}, ADD, ADD, TEX1}}},
    {MODE(0, 0, 0, PRIMITIVE, 1, 0, TEXEL0, TEXEL1, 0, 0, 0, COMBINED, COMBINED, 0, PRIMITIVE, 0),
     2,
     {{{CC_C1, CC_ZERO, CC_ZERO, CC_ZERO}, {CA_ZERO, CA_TEXA, CA_A1, CA_ZERO}, ADD, ADD, TEX0},
      {{CC_ZERO, CC_ZERO, CC_ZERO, CC_CPREV}, {CA_ZERO, CA_TEXA, CA_A1, CA_APREV}, ADD, ADD, TEX1}}},
    {MODE(PRIMITIVE, ENVIRONMENT, TEXEL0, ENVIRONMENT, 1, 0, TEXEL0, TEXEL1, COMBINED, 0, SHADE, TEXEL0, COMBINED, 0,
          PRIM_LOD_FRAC, PRIMITIVE),
     2,
     {{{CC_C2, CC_C1, CC_TEXC, CC_ZERO}, {CA_ZERO, CA_TEXA, CA_A0, CA_A1}, ADD, ADD, TEX0},
      {{CC_ZERO, CC_RASC, CC_CPREV, CC_TEXC}, {CA_ZERO, CA_TEXA, CA_A0, CA_APREV}, ADD, ADD, TEX1}}},
};

#undef MODE

// combine_tev: a G_SETCOMBINE_TEV command's stages, with the second cycle's only when it does more than pass PREV on.
// Returns the generators it turns on.
uint8_t combine_tev(sl_combiner_desc& desc, uint32_t w0, uint32_t w1, bool two_cycle) {
    const auto f = bits;
    sl_combiner_stage* s = desc.stages;
    set_order(s[0], Order::tex0);
    set_op(s[0].color, ADD);
    set_op(s[0].alpha, ADD);
    set_in(s[0].color, f(w1, 28, 4), f(w1, 24, 4), f(w1, 20, 4), f(w1, 16, 4));
    set_in(s[0].alpha, f(w0, 21, 3), f(w0, 18, 3), f(w0, 15, 3), f(w0, 12, 3));

    if (two_cycle && ((w1 & 0xFFFF) != 0xFFF0 || (w0 & 0xFFF) != 0xFF8)) {
        desc.stage_count = 2;
        set_order(s[1], Order::tex1);
        set_op(s[1].color, ADD);
        set_op(s[1].alpha, ADD);
        set_in(s[1].color, f(w1, 12, 4), f(w1, 8, 4), f(w1, 4, 4), f(w1, 0, 4));
        set_in(s[1].alpha, f(w0, 9, 3), f(w0, 6, 3), f(w0, 3, 3), f(w0, 0, 3));
        set_order(s[2], Order::none);
        set_white(s[2]);
        return 2;
    }
    desc.stage_count = 1;
    for (int i = 1; i <= 2; ++i) {
        set_order(s[i], Order::none);
        set_white(s[i]);
    }
    return 1;
}

// One cycle of combine_auto from `stage`: N64's (a - b) * c + d as one stage, or two where GX's a cannot hold N64's b,
// the second subtracting b * c. Returns the stage after the last it sets.
int auto_cycle(sl_combiner_desc& desc, int stage, uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint8_t Aa, uint8_t Ab,
               uint8_t Ac, uint8_t Ad) {
    sl_combiner_stage* s = desc.stages;
    const uint8_t color_b = tblc[a][0], color_a = tblc[b][1], color_c = tblc[c][2], color_d = tblc[d][3];
    const uint8_t alpha_b = tbla[Aa][0], alpha_a = tbla[Ab][0], alpha_c = tbla[Ac][1], alpha_d = tbla[Ad][0];

    int color_end = stage + 1;
    if (color_a == CC_ZERO) {
        set_in(s[stage].color, CC_ZERO, color_b, color_c, color_d);
    } else if (color_a == color_d) {
        set_in(s[stage].color, color_a, color_b, color_c, CC_ZERO);
    } else {
        set_in(s[stage].color, CC_ZERO, color_b, color_c, color_d);
        set_op(s[color_end].color, SUB);
        set_in(s[color_end].color, CC_ZERO, color_a, color_c, CC_CPREV);
        ++color_end;
    }

    int alpha_end = stage + 1;
    if (alpha_a == CA_ZERO) {
        set_in(s[stage].alpha, CA_ZERO, alpha_b, alpha_c, alpha_d);
    } else if (alpha_a == alpha_d) {
        set_in(s[stage].alpha, alpha_a, alpha_b, alpha_c, CA_ZERO);
    } else {
        set_in(s[stage].alpha, CA_ZERO, alpha_b, alpha_c, alpha_d);
        set_op(s[alpha_end].alpha, SUB);
        set_in(s[alpha_end].alpha, CA_ZERO, alpha_a, alpha_c, CA_APREV);
        ++alpha_end;
    }
    return color_end > alpha_end ? color_end : alpha_end;
}

// combine_auto: false, setting nothing, for a mode that reads TEXEL1.
bool combine_auto(sl_combiner_desc& desc, const Mode& m, bool two_cycle) {
    if (m.a0 == texel1 || m.b0 == texel1 || m.c0 == texel1 || m.d0 == texel1 || m.c0 == C_TEXEL1_ALPHA ||
        m.Aa0 == texel1 || m.Ab0 == texel1 || m.Ac0 == texel1 || m.Ad0 == texel1 ||
        (two_cycle &&
         (m.a1 == texel1 || m.b1 == texel1 || m.c1 == texel1 || m.d1 == texel1 || m.c1 == C_TEXEL1_ALPHA)) ||
        m.Aa1 == texel1 || m.Ab1 == texel1 || m.Ac1 == texel1 || m.Ad1 == texel1)
        return false;

    int end = auto_cycle(desc, 0, m.a0, m.b0, m.c0, m.d0, m.Aa0, m.Ab0, m.Ac0, m.Ad0);
    for (int i = 0; i < end; ++i)
        set_order(desc.stages[i], Order::tex0);
    if (two_cycle) {
        // emu64 skips the second cycle when it only passes PREV on, but compares the alpha's c with GX_CC_ZERO,
        // which no alpha input is, so never does.
        const int start = end;
        end = auto_cycle(desc, start, m.a1, m.b1, m.c1, m.d1, m.Aa1, m.Ab1, m.Ac1, m.Ad1);
        for (int i = start; i < end; ++i)
            set_order(desc.stages[i], Order::tex1);
    }
    desc.stage_count = static_cast<uint8_t>(end);
    return true;
}

// One cycle of replace_combine_to_tev: GX's (a, b, c, d) for N64's (a - b) * c + d, whose b must be zero or d, as
// one color input then one alpha input each; false where it is neither.
bool tev_cycle(uint8_t (&color)[4], uint8_t (&alpha)[4], uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint8_t Aa,
               uint8_t Ab, uint8_t Ac, uint8_t Ad) {
    const uint8_t color_a = tblc[a][0], color_b = tblc[b][1], color_c = tblc[c][2], color_d = tblc[d][3];
    const uint8_t alpha_a = tbla[Aa][0], alpha_b = tbla[Ab][0], alpha_c = tbla[Ac][1], alpha_d = tbla[Ad][0];
    if (color_b == CC_ZERO) {
        color[0] = CC_ZERO, color[1] = color_a, color[2] = color_c, color[3] = color_d;
    } else if (color_b == color_d) {
        color[0] = color_b, color[1] = color_a, color[2] = color_c, color[3] = CC_ZERO;
    } else {
        return false;
    }
    if (alpha_b == CA_ZERO) {
        alpha[0] = CA_ZERO, alpha[1] = alpha_a, alpha[2] = alpha_c, alpha[3] = alpha_d;
    } else if (alpha_b == alpha_d) {
        alpha[0] = alpha_b, alpha[1] = alpha_a, alpha[2] = alpha_c, alpha[3] = CA_ZERO;
    } else {
        return false;
    }
    return true;
}

} // namespace

namespace sonar::emu64 {

bool combine_to_tev(uint32_t w0, uint32_t w1, uint32_t& tev_w0, uint32_t& tev_w1) {
    const Mode m = fields(w0, w1);
    if (m.a0 == texel1 || m.b0 == texel1 || m.c0 == texel1 || m.d0 == texel1 || m.c0 == C_TEXEL1_ALPHA ||
        m.Aa0 == texel1 || m.Ab0 == texel1 || m.Ac0 == texel1 || m.Ad0 == texel1 || m.a1 == texel1 || m.b1 == texel1 ||
        m.c1 == texel1 || m.d1 == texel1 || m.c1 == C_TEXEL1_ALPHA || m.Aa1 == texel1 || m.Ab1 == texel1 ||
        m.Ac1 == texel1 || m.Ad1 == texel1)
        return false;
    uint8_t color0[4], alpha0[4], color1[4], alpha1[4];
    if (!tev_cycle(color0, alpha0, m.a0, m.b0, m.c0, m.d0, m.Aa0, m.Ab0, m.Ac0, m.Ad0) ||
        !tev_cycle(color1, alpha1, m.a1, m.b1, m.c1, m.d1, m.Aa1, m.Ab1, m.Ac1, m.Ad1))
        return false;
    // Gsetcombine_tev: the command byte, alpha 0's a to d and alpha 1's in w0; color 0's a to d and color 1's in w1.
    tev_w0 = SL_EMU64_G_SETCOMBINE_TEV << 24;
    tev_w1 = 0;
    for (int i = 0; i < 4; ++i) {
        tev_w0 |= uint32_t{alpha0[i]} << (21 - 3 * i) | uint32_t{alpha1[i]} << (9 - 3 * i);
        tev_w1 |= uint32_t{color0[i]} << (28 - 4 * i) | uint32_t{color1[i]} << (12 - 4 * i);
    }
    return true;
}

void combiner_init(sl_combiner_desc* desc) {
    if (!desc)
        return;
    // GXInit's TEV registers are zero but for stage 0's GX_REPLACE, and emu64_init2 and emu64_init set stages 0 to 7
    // over them, and every stage's konst selections and swap tables.
    for (int i = 0; i < SL_COMBINER_MAX_STAGES; ++i) {
        sl_combiner_stage& s = desc->stages[i];
        s = sl_combiner_stage{};
        set_in(s.color, CC_CPREV, CC_CPREV, CC_CPREV, CC_CPREV);
        set_in(s.alpha, CA_APREV, CA_APREV, CA_APREV, CA_APREV);
        if (i < 8)
            set_pass(s);
        set_order(s, i < 8 ? Order::ras : Order::none);
        s.konst_color = SL_KCSEL_1_4;
        s.konst_alpha = SL_KCSEL_1; // GX_TEV_KASEL_1
    }
    sl_combiner_stage* s = desc->stages;
    set_white(s[0]);
    set_order(s[0], Order::tex0);
    s[1].texture = 1; // TEXCOORD0, TEXMAP1, COLOR0A0
    s[1].texcoord = 0;
    s[1].channel = SL_COLOR0A0;
    desc->stage_count = 2;

    static constexpr uint8_t swap[4][4] = {{0, 1, 2, 3}, {0, 0, 0, 3}, {1, 1, 1, 3}, {2, 2, 2, 3}};
    for (int t = 0; t < 4; ++t)
        for (int c = 0; c < 4; ++c)
            desc->swap[t][c] = swap[t][c];
}

CombineResult combine(sl_combiner_desc* desc, uint32_t w0, uint32_t w1, uint32_t cycle_type) {
    sl_combiner_desc scratch{};
    if (!desc) {
        combiner_init(&scratch);
        desc = &scratch;
    }
    const bool two_cycle = (cycle_type & 1) != 0;
    if ((w0 >> 24) == SL_EMU64_G_SETCOMBINE_TEV) {
        const uint8_t texgens = combine_tev(*desc, w0, w1, two_cycle);
        return {SL_EMU64_COMBINE_TEV, texgens};
    }

    // combine's reset of stages 0 to 2, which every mode below starts from.
    sl_combiner_stage* s = desc->stages;
    desc->stage_count = 1;
    set_white(s[0]);
    set_pass(s[1]);
    set_pass(s[2]);
    for (int i = 0; i < 3; ++i)
        set_order(s[i], Order::none);

    const uint64_t key = uint64_t{SL_EMU64_G_SETCOMBINE << 24 | (w0 & 0xFFFFFF)} << 32 | w1;
    for (const ManualMode& m : manual_modes) {
        if (m.mode != key)
            continue;
        desc->stage_count = m.stage_count;
        for (int i = 0; i < m.stage_count; ++i) {
            const ManualStage& ms = m.stages[i];
            set_in(s[i].color, ms.color.a, ms.color.b, ms.color.c, ms.color.d);
            set_in(s[i].alpha, ms.alpha.a, ms.alpha.b, ms.alpha.c, ms.alpha.d);
            set_op(s[i].color, ms.color_op);
            set_op(s[i].alpha, ms.alpha_op);
            set_order(s[i], ms.order);
        }
        return {SL_EMU64_COMBINE_MANUAL, 2};
    }

    if (combine_auto(*desc, fields(w0, w1), two_cycle))
        return {SL_EMU64_COMBINE_AUTO, 2};

    // emu64 reports the mode and draws white.
    desc->stage_count = 1;
    set_white(s[0]);
    set_order(s[0], Order::ras);
    return {SL_EMU64_COMBINE_UNSUPPORTED, 2};
}

} // namespace sonar::emu64
