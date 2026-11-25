// SPDX-License-Identifier: GPL-3.0-or-later
/* A classic material's combiner, the GameCube's TEV as the GPU sink runs it, and its per-draw values. Part of
   render.h. */
#ifndef SONAR_RENDER_COMBINER_H
#define SONAR_RENDER_COMBINER_H

#include <sonar/config.h>

SL_EXTERN_C_BEGIN

/* A classic material's combiner: up to 16 stages, each with a color unit for red, green and blue and an alpha unit for
   alpha, that combine four inputs into a register as the GameCube's TEV does. Every value is numbered as the GX API
   numbers it (GX_CC_*, GX_CA_*, GX_TEV_*, GX_TEVPREV, GX_TEVREG*, GX_TB_*, GX_CS_*, GX_KCSEL_*, GX_KASEL_* and
   GX_COLOR*), and the structures keep the fields of formats/gx's sl_gx_tev_combiner, sl_gx_tev_stage and swap tables in
   their meanings and order, so a format module copies them across as they are. Those values keep GX's names with SL_
   for GX_: SL_CC_CPREV is GX_CC_CPREV, SL_TEVPREV is GX_TEVPREV and SL_COLOR0A0 is GX_COLOR0A0.

   The GPU sink runs it with the hardware's integer precision. Inputs a, b and c are 8 bits: a register's value is
   taken modulo 256. Input d and the registers are signed 11 bits, -1024 to 1023. A unit adds the bias to d,
   scales, rounds and clamps as the hardware does. The fragment's color is the last stage's output registers modulo
   256, over 255. */

/* A color unit's inputs. */
typedef enum sl_combiner_color_input {
    SL_CC_CPREV = 0, /* PREV's red, green and blue */
    SL_CC_APREV = 1, /* PREV's alpha in all three */
    SL_CC_C0 = 2,
    SL_CC_A0 = 3,
    SL_CC_C1 = 4,
    SL_CC_A1 = 5,
    SL_CC_C2 = 6,
    SL_CC_A2 = 7,
    SL_CC_TEXC = 8,
    SL_CC_TEXA = 9,
    SL_CC_RASC = 10, /* the rasterized color */
    SL_CC_RASA = 11,
    SL_CC_ONE = 12,  /* 255 */
    SL_CC_HALF = 13, /* 128 */
    SL_CC_KONST = 14,
    SL_CC_ZERO = 15
} sl_combiner_color_input;

/* An alpha unit's inputs. */
typedef enum sl_combiner_alpha_input {
    SL_CA_APREV = 0,
    SL_CA_A0 = 1,
    SL_CA_A1 = 2,
    SL_CA_A2 = 3,
    SL_CA_TEXA = 4,
    SL_CA_RASA = 5,
    SL_CA_KONST = 6,
    SL_CA_ZERO = 7
} sl_combiner_alpha_input;

/* What a unit does: d + lerp(a, b, c) or d - lerp(a, b, c), where lerp(a, b, c) = (a * (256 - c') + b * c') / 256
   with c' = c + c / 128; or d plus c where a comparison of a and b holds, plus 0 where it does not. The comparisons
   are of red, of green and red as one 16-bit number, of blue, green and red as one 24-bit number, or of each
   channel apart. In an alpha unit the first three compare the color inputs a and b, as on the hardware, and the
   last compares alpha (GX_TEV_COMP_A8_*). */
typedef enum sl_combiner_op {
    SL_TEV_ADD = 0,
    SL_TEV_SUB = 1,
    SL_TEV_COMP_R8_GT = 8,
    SL_TEV_COMP_R8_EQ = 9,
    SL_TEV_COMP_GR16_GT = 10,
    SL_TEV_COMP_GR16_EQ = 11,
    SL_TEV_COMP_BGR24_GT = 12,
    SL_TEV_COMP_BGR24_EQ = 13,
    SL_TEV_COMP_RGB8_GT = 14, /* SL_TEV_COMP_A8_GT in an alpha unit */
    SL_TEV_COMP_RGB8_EQ = 15  /* SL_TEV_COMP_A8_EQ in an alpha unit */
} sl_combiner_op;

#define SL_TEV_COMP_A8_GT SL_TEV_COMP_RGB8_GT
#define SL_TEV_COMP_A8_EQ SL_TEV_COMP_RGB8_EQ

/* Added to d: 0, 128 or -128. */
typedef enum sl_combiner_bias { SL_TB_ZERO = 0, SL_TB_ADDHALF = 1, SL_TB_SUBHALF = 2 } sl_combiner_bias;

typedef enum sl_combiner_scale {
    SL_CS_SCALE_1 = 0,
    SL_CS_SCALE_2 = 1,
    SL_CS_SCALE_4 = 2,
    SL_CS_DIVIDE_2 = 3
} sl_combiner_scale;

/* The registers: PREV, then REG0 to REG2, which the inputs C0 to C2 and A0 to A2 read. */
typedef enum sl_combiner_register {
    SL_TEVPREV = 0,
    SL_TEVREG0 = 1,
    SL_TEVREG1 = 2,
    SL_TEVREG2 = 3
} sl_combiner_register;

/* A stage's rasterized color: color 0 or color 1, or zero, or the bump alpha in all four channels
   (sl_combiner_stage_indirect), 0 until a stage sets it. The colors are the mesh's, each channel clamped to 0 to 1
   and rounded to 0 to 255, or with lighting channels (sl_combiner_lighting) the channels'. */
typedef enum sl_combiner_channel {
    SL_COLOR0A0 = 4,
    SL_COLOR1A1 = 5,
    SL_COLOR_ZERO = 6,
    SL_ALPHA_BUMP = 7,
    SL_ALPHA_BUMPN = 8
} sl_combiner_channel;

/* sl_combiner_stage.texture of a stage that reads no texture: its texture inputs read 255. */
#define SL_COMBINER_NO_TEXTURE 0xFFu

/* What a stage's KONST input reads: a fraction of 255 (255, 223, 191, 159, 128, 96, 64 and 32), a whole konst
   color, or one channel of one in every channel. An alpha unit's selections are the same values (GX_KASEL_*),
   except that a whole konst color reads 0 there. 8 to 11 read 0 too, as on the hardware. */
typedef enum sl_combiner_konst {
    SL_KCSEL_1 = 0x00,
    SL_KCSEL_7_8 = 0x01,
    SL_KCSEL_3_4 = 0x02,
    SL_KCSEL_5_8 = 0x03,
    SL_KCSEL_1_2 = 0x04,
    SL_KCSEL_3_8 = 0x05,
    SL_KCSEL_1_4 = 0x06,
    SL_KCSEL_1_8 = 0x07,
    SL_KCSEL_K0 = 0x0C,
    SL_KCSEL_K1 = 0x0D,
    SL_KCSEL_K2 = 0x0E,
    SL_KCSEL_K3 = 0x0F,
    SL_KCSEL_K0_R = 0x10,
    SL_KCSEL_K1_R = 0x11,
    SL_KCSEL_K2_R = 0x12,
    SL_KCSEL_K3_R = 0x13,
    SL_KCSEL_K0_G = 0x14,
    SL_KCSEL_K1_G = 0x15,
    SL_KCSEL_K2_G = 0x16,
    SL_KCSEL_K3_G = 0x17,
    SL_KCSEL_K0_B = 0x18,
    SL_KCSEL_K1_B = 0x19,
    SL_KCSEL_K2_B = 0x1A,
    SL_KCSEL_K3_B = 0x1B,
    SL_KCSEL_K0_A = 0x1C,
    SL_KCSEL_K1_A = 0x1D,
    SL_KCSEL_K2_A = 0x1E,
    SL_KCSEL_K3_A = 0x1F
} sl_combiner_konst;

/* Most stages one combiner has. */
#define SL_COMBINER_MAX_STAGES 16

/* A stage's use of an indirect lookup, numbered as GXSetTevIndirect numbers it (render.h, sl_combiner_desc). */
typedef enum sl_indirect_format { /* the bits of each of the lookup's components that offset */
                                  SL_ITF_8 = 0,
                                  SL_ITF_5 = 1,
                                  SL_ITF_4 = 2,
                                  SL_ITF_3 = 3
} sl_indirect_format;

typedef enum sl_indirect_bias { /* bit 0 biases s, bit 1 t and bit 2 u */
                                SL_ITB_NONE = 0,
                                SL_ITB_S = 1,
                                SL_ITB_T = 2,
                                SL_ITB_ST = 3,
                                SL_ITB_U = 4,
                                SL_ITB_SU = 5,
                                SL_ITB_TU = 6,
                                SL_ITB_STU = 7
} sl_indirect_bias;

typedef enum sl_indirect_alpha { /* the component the bump alpha comes from */
                                 SL_ITBA_OFF = 0,
                                 SL_ITBA_S = 1,
                                 SL_ITBA_T = 2,
                                 SL_ITBA_U = 3
} sl_indirect_alpha;

typedef enum sl_indirect_matrix { /* the offset's matrix: in bits 0 and 1 its number, 1 to 3, in bits 2 and 3 its kind
                                   */
                                  SL_ITM_OFF = 0,
                                  SL_ITM_0 = 1,
                                  SL_ITM_1 = 2,
                                  SL_ITM_2 = 3,
                                  SL_ITM_S0 = 5,
                                  SL_ITM_S1 = 6,
                                  SL_ITM_S2 = 7,
                                  SL_ITM_T0 = 9,
                                  SL_ITM_T1 = 10,
                                  SL_ITM_T2 = 11
} sl_indirect_matrix;

typedef enum sl_indirect_wrap { /* the coordinate before its offset, wrapped to 256 to 16 texels, or 0 */
                                SL_ITW_OFF = 0,
                                SL_ITW_256 = 1,
                                SL_ITW_128 = 2,
                                SL_ITW_64 = 3,
                                SL_ITW_32 = 4,
                                SL_ITW_16 = 5,
                                SL_ITW_0 = 6
} sl_indirect_wrap;

/* Most indirect lookups one combiner has. */
#define SL_COMBINER_MAX_INDIRECTS 4

/* An indirect lookup: the draw's texture `texture` sampled at the combiner's coordinates `texcoord`, divided by 2 to
   the scale_s and scale_t (GXSetIndTexOrder, GXSetIndTexCoordScale). */
typedef struct sl_combiner_indirect {
    uint8_t texture;          /* 0 to 7 */
    uint8_t texcoord;         /* 0 to 7 */
    uint8_t scale_s, scale_t; /* 0 to 15 */
} sl_combiner_indirect;

/* Most coordinate generators one combiner has. */
#define SL_COMBINER_MAX_TEXGENS 8

/* What a coordinate generator makes. The values equal formats/gx's sl_gx_texgen_type's. */
typedef enum sl_texgen_type {
    SL_TEXGEN_MATRIX = 0, /* its source through its texture matrix, then its post matrix */
    SL_TEXGEN_EMBOSS = 1, /* an earlier generator's coordinates, moved toward a light */
    SL_TEXGEN_COLOR0 = 2, /* color 0's red and green as s and t */
    SL_TEXGEN_COLOR1 = 3  /* color 1's */
} sl_texgen_type;

/* What a matrix generator reads from the mesh. The values equal formats/gx's sl_gx_texgen_row's. */
typedef enum sl_texgen_source {
    SL_TEXGEN_FROM_POSITION = 0,
    SL_TEXGEN_FROM_NORMAL = 1,
    SL_TEXGEN_FROM_COLOR = 2, /* color 0 */
    SL_TEXGEN_FROM_BINORMAL = 3,
    SL_TEXGEN_FROM_TANGENT = 4,
    SL_TEXGEN_FROM_TEXCOORD0 = 5 /* to SL_TEXGEN_FROM_TEXCOORD0 + 7: texture coordinates 0 to 7 */
} sl_texgen_source;

/* A coordinate generator, as GXSetTexCoordGen2 sets one: a combiner with generators reads generator n's coordinates
   as its coordinates n, where one without reads the mesh's set n. A matrix generator takes its source as (x, y, z,
   1), a texture coordinate as (s, t, 1, 1) and the color as (r, g, b, a), with z read as 1 without abc1, and
   multiplies it by the draw's texture matrix for it (sl_draw_desc.texture_xforms): its three rows give s, t and q
   when projected, and its first two give s and t, with q 1, when not. With normalize, (s, t, q) is then made unit
   length; the post matrix's three rows take (s, t, q, 1) to the coordinates. A projected generator's s and t are
   divided by q at each fragment, unless q is 0 there. A color generator's s and t are color 0's or color 1's red
   and green, 0 to 1, and its q is 1; with lighting channels (sl_combiner_lighting) the channel's, whatever the
   channel count. An emboss generator, GX's bump mapping, takes the coordinates of an earlier generator, its source,
   and adds to s and t the unit direction from the vertex to the draw's light `light` dotted with the tangent and
   with the binormal, all in view space as lighting has them; the tangent and binormal are not made unit length, so
   the scale of the transform, or of its normal matrix (sl_xform_set_normal), sets the bump's strength. Its q is the
   source's, and it is projected when the source is. A source the mesh lacks reads 0. Particles take no generators:
   their coordinates are always their own. */
typedef struct sl_combiner_texgen {
    uint8_t type;      /* sl_texgen_type */
    uint8_t source;    /* sl_texgen_source, for a matrix generator; an earlier generator, for emboss; 0 otherwise */
    uint8_t projected; /* 1: three rows, then the division by q; 0: two; 0 for emboss */
    uint8_t abc1;      /* 1: a position, normal, binormal, tangent or color keeps its z; 0: its z reads 1 */
    uint8_t normalize; /* 1: (s, t, q) at unit length before the post matrix; 0: as it is */
    uint8_t light;     /* emboss: the draw's light, 0 to SL_COMBINER_MAX_LIGHTS - 1 (sl_draw_desc.lights); else 0 */
} sl_combiner_texgen;

/* Most lights one draw names, and the lighting channels a combiner has: COLOR0, COLOR1, ALPHA0 and ALPHA1. */
#define SL_COMBINER_MAX_LIGHTS 8
#define SL_COMBINER_LIGHTING_CHANNELS 4

/* Where a lighting channel's material or ambient color comes from. The values equal formats/gx's
   sl_gx_color_src's. */
typedef enum sl_channel_source {
    SL_CHANNEL_FROM_REGISTER = 0, /* the draw's (sl_combiner_params.ambient and material) */
    SL_CHANNEL_FROM_VERTEX = 1    /* the vertex's color */
} sl_channel_source;

/* How a light's angle to the surface scales it. The values equal formats/gx's sl_gx_diffuse_fn's. */
typedef enum sl_diffuse {
    SL_DIFFUSE_NONE = 0, /* not at all */
    SL_DIFFUSE_SIGN = 1, /* by the cosine */
    SL_DIFFUSE_CLAMP = 2 /* by the cosine, at least 0 */
} sl_diffuse;

/* How a light fades. The values equal formats/gx's sl_gx_attn_fn's. */
typedef enum sl_attenuation {
    SL_ATTENUATION_SPECULAR = 0,
    SL_ATTENUATION_SPOT = 1,
    SL_ATTENUATION_NONE = 2
} sl_attenuation;

/* A lighting channel, as GXSetChanCtrl sets one, done per vertex as Dolphin's software renderer does it
   (Source/Core/VideoBackends/Software/TransformUnit.cpp). COLOR0 and COLOR1 give red, green and blue, ALPHA0 and
   ALPHA1 alpha. With m the material color and l, unlit, 255, or lit, the ambient color plus each light in the mask
   added as a float, the sum truncated to 0 to 255, the channel is (m * (l + (l >> 7))) >> 8. A light adds its color
   times its attenuation, and unless diffuse is NONE times the cosine between the normal and the unit direction L
   to the light (sl_diffuse); where the vertex is at the light, L is the normal under NONE attenuation and zero
   otherwise. With a, k and D the light's angle
   and distance coefficients and direction (sl_light_desc) and d its distance, the attenuation is
   max(0, a0 + a1 c + a2 c^2) / (k0 + k1 x + k2 x^2): SPOT takes c = max(0, L . D) and x = d; SPECULAR takes
   c = x = max(0, N . D) where N . L is at least 0, else 0, with k at unit length unless diffuse is NONE; NONE is 1.
   A division by 0 gives 1 where the numerator is above 0, else 0.

   All of it is in view space: the vertex's position through the draw's first transform, or its joint's for a mesh
   with joints, and the camera's view, the normal N through their upper 3 x 3, then at unit length, or 0 where the
   mesh has none. The vertex color is color 0's for the color channels and the alpha channels of channel 0, and color
   1's for channel 1, as the mesh has them 0 to 1 and rounded to 0 to 255; a mesh with color 1 alone gives it to
   channel 0, and the channels without one read white. */
typedef struct sl_combiner_lighting {
    uint8_t lit;             /* 1: the ambient color and lights below; 0: the material color alone */
    uint8_t material_source; /* sl_channel_source */
    uint8_t ambient_source;  /* sl_channel_source */
    uint8_t lights;          /* bit n: the draw's light n (sl_draw_desc.lights) */
    uint8_t diffuse;         /* sl_diffuse */
    uint8_t attenuation;     /* sl_attenuation */
} sl_combiner_lighting;

typedef struct sl_combiner_stage_indirect {
    uint8_t lookup;         /* the indirect lookup, 0 to 3; one past the combiner's count offsets nothing */
    uint8_t format;         /* sl_indirect_format */
    uint8_t bias;           /* sl_indirect_bias */
    uint8_t bump_alpha;     /* sl_indirect_alpha */
    uint8_t matrix;         /* sl_indirect_matrix, 0 to 15: a number of 0 or a kind of 3 offsets nothing */
    uint8_t wrap_s, wrap_t; /* sl_indirect_wrap, 0 to 7: 7 wraps as 6 does */
    uint8_t add_prev;       /* 1: the previous stage's coordinates are added */
} sl_combiner_stage_indirect;

/* A stage's color or alpha unit. */
typedef struct sl_combiner_unit {
    uint8_t a, b, c, d; /* sl_combiner_color_input, or sl_combiner_alpha_input */
    uint8_t op;         /* sl_combiner_op */
    uint8_t bias;       /* sl_combiner_bias; 0 for a comparison */
    uint8_t scale;      /* sl_combiner_scale; 0 for a comparison */
    uint8_t clamp;      /* 1: the result is clamped to 0 to 255; 0: to -1024 to 1023 */
    uint8_t dest;       /* sl_combiner_register */
} sl_combiner_unit;

/* A stage samples the draw's texture `texture` at the mesh's coordinates `texcoord`. A texture the draw does not
   bind reads 255, and coordinates or a color the mesh lacks read 0.

   Coordinates are taken to texels, times the texels they span (sl_combiner_params.texcoord_size), and kept in 128ths
   of a texel, rounded toward 0, as Dolphin keeps them. Each indirect lookup samples its texture at its coordinates
   divided by 2 to its scales, rounded down; its s, t and u are the sample's alpha, blue and green, 0 to 255. A stage
   whose lookup is below the combiner's count offsets its coordinates by it: the components, shifted right by 0, 3, 4
   or 5 for ITF_8 to ITF_3, and biased by -128 for ITF_8 or by 1 for the others, go through the matrix. Matrix 0 to 2
   takes its rows' dot products with s, t and u, shifted right by 3; S0 to S2 and T0 to T2 take the coordinates times
   s or t, shifted right by 8. The offset is then shifted right by minus the matrix's ind_scale_exp, or left by it
   where that is positive. The coordinates before the offset are wrapped to a multiple
   of 256 to 16 texels, or 0, and the stage samples at their sum with the offset, plus the previous stage's coordinates
   with add_prev, all wrapped to signed 24 bits. Its bump alpha, kept until a later stage sets it, is the component it
   names shifted left by 0, 5, 4 or 3 for ITF_8 to ITF_3, in its top 5 of 8 bits; BUMPN repeats them in the low 3. The
   level of detail always comes from the coordinates before their offset, whatever GX's utc_lod. */
typedef struct sl_combiner_stage {
    sl_combiner_unit color, alpha;
    uint8_t texture;                  /* 0 to 7, or SL_COMBINER_NO_TEXTURE */
    uint8_t texcoord;                 /* 0 to 7 */
    uint8_t channel;                  /* sl_combiner_channel */
    uint8_t konst_color, konst_alpha; /* sl_combiner_konst, or 8 to 11 */
    uint8_t ras_swap, tex_swap;       /* the swap tables the rasterized color and the texture's sample go through */
    sl_combiner_stage_indirect indirect;
} sl_combiner_stage;

/* An alpha test's comparisons of the combiner's alpha with a reference: alpha < reference for LESS, and so on. */
typedef enum sl_alpha_compare {
    SL_ALPHA_COMPARE_NEVER = 0,
    SL_ALPHA_COMPARE_LESS = 1,
    SL_ALPHA_COMPARE_EQUAL = 2,
    SL_ALPHA_COMPARE_LEQUAL = 3,
    SL_ALPHA_COMPARE_GREATER = 4,
    SL_ALPHA_COMPARE_NEQUAL = 5,
    SL_ALPHA_COMPARE_GEQUAL = 6,
    SL_ALPHA_COMPARE_ALWAYS = 7
} sl_alpha_compare;

/* How an alpha test combines its two comparisons' results. */
typedef enum sl_alpha_op { SL_AOP_AND = 0, SL_AOP_OR = 1, SL_AOP_XOR = 2, SL_AOP_XNOR = 3 } sl_alpha_op;

/* A combiner's fog, numbered as GXSetFog numbers it: the function, or'd with ORTHO for an orthographic
   projection's depth. A function of NONE has no fog. */
typedef enum sl_fog {
    SL_FOG_NONE = 0,
    SL_FOG_LINEAR = 2,
    SL_FOG_EXP = 4,
    SL_FOG_EXP2 = 5,
    SL_FOG_REVEXP = 6,
    SL_FOG_REVEXP2 = 7,
    SL_FOG_ORTHO = 8
} sl_fog;

/* What a combiner writes, as Dolphin writes GX's EFB formats: RGBA8 each channel's 8 bits; RGBA6 their top 6, as an
   RGBA6 EFB keeps them, read back with their top bits repeated below as the GameCube reads them (Dolphin, dividing by
   63, can differ by 1); and RGBA6_DITHER the same after Dolphin's 2 x 2 ordered dither of the color, in the target's
   pixels. The pattern starts where the view's logical frame does: at the target's pixel its column 0 and row 0 land
   on, a stretched view's frame being the centered one's. So on a wider display a centered view's picture and a
   stretched view's middle are dithered as at the logical ratio, a view anchored left or right keeps its pattern
   where it is placed, and in a window's 2D layer the pattern starts at the game's picture, not at the window's
   corner. A draw anchored left or right in a stretched view takes the view's pattern. Both quantize after the alpha
   test, and the dither comes before fog. */
typedef enum sl_combiner_output {
    SL_COMBINER_OUTPUT_RGBA8 = 0,
    SL_COMBINER_OUTPUT_RGBA6 = 1,
    SL_COMBINER_OUTPUT_RGBA6_DITHER = 2
} sl_combiner_output;

/* What a combiner writes in place of its value, on all four channels: GX's logic ops that need no destination, as
   Dolphin draws them without logic ops. ZERO writes 0 (CLEAR), ONES 255 (SET, and INVERT, whose destination half
   the blend approximates) and INVERTED 255 less the value (COPY_INVERTED). It comes after the output's quantization,
   with which it commutes, and after the alpha cutoff, which still reads the combiner's alpha. */
typedef enum sl_combiner_write {
    SL_COMBINER_WRITE_VALUE = 0,
    SL_COMBINER_WRITE_ZERO = 1,
    SL_COMBINER_WRITE_ONES = 2,
    SL_COMBINER_WRITE_INVERTED = 3
} sl_combiner_write;

/* A depth texture, GX's z texture: what the last stage to sample a texture read gives the fragment's depth, as
   Dolphin reads it. ADD adds it to the depth, REPLACE replaces the depth with it. */
typedef enum sl_combiner_depth_texture {
    SL_COMBINER_DEPTH_TEXTURE_OFF = 0,
    SL_COMBINER_DEPTH_TEXTURE_ADD = 1,
    SL_COMBINER_DEPTH_TEXTURE_REPLACE = 2
} sl_combiner_depth_texture;

/* How the texel is read as depth: Z8 its alpha; Z16 its alpha in the high 8 bits and its red in the low; Z24X8 its
   red, green and blue, from the top. */
typedef enum sl_combiner_depth_format {
    SL_COMBINER_DEPTH_Z8 = 0,
    SL_COMBINER_DEPTH_Z16 = 1,
    SL_COMBINER_DEPTH_Z24X8 = 2
} sl_combiner_depth_format;

/* The alpha test, on the last stage's alpha in its low 8 bits: alpha_comp[i] compares it with alpha_ref[i], and
   alpha_op combines the two results; a fragment that fails is discarded. Off, every fragment is kept.

   Fog then moves the color toward the draw's fog color, with the draw's values (sl_combiner_params). With z the
   fragment's depth in 24 bits, its depth times 16777215, rounded, the fog's distance is
   fog_a * 2^24 / (fog_b_magnitude - (z >> fog_b_shift)), or fog_a * z / 2^24 with ORTHO. With fog_range, it is
   multiplied by sqrt(x^2 + k^2) / k: x is the fragment's distance from fog_range_center in half the viewport's
   width, and k the range table read at 9 - 9|x|, clamped to 0 to 9, between its entries, and at least 2^-20. The
   density d is the distance less fog_c, clamped to 0 to 1, through the function: LINEAR keeps it, EXP is 1 - 2^(-8d),
   EXP2 1 - 2^(-8d^2), REVEXP 2^(-8(1 - d)) and REVEXP2 2^(-8(1 - d)^2); a distance that is not a number has a density
   of 0. With f the density in 256ths, rounded, each color channel becomes (color * (256 - f) + fog color * f) / 256,
   rounded down.

   With constant_alpha, GX's destination alpha, the target's alpha is written as constant_alpha_value, quantized as
   the output is, in place of what the blend's alpha equation would write; the color's blend factors and the alpha
   cutoff still read the combiner's alpha. The GPU sink draws such a draw twice when its color blends by the
   source's alpha, the second time writing the constant alone where the first passed the depth test.

   With depth_texture, the depth in 24 bits, as fog reads it, takes the texel plus the draw's depth_bias
   (sl_combiner_params), the sum wrapped to 24 bits; fog reads the result, and the draw tests and writes it as its
   depth. With early_depth, GX's early depth test, the depth test and write come before the combiner: the fragments
   the alpha test or the cutoff discards keep the depth they wrote, and a depth texture changes fog alone. */
typedef struct sl_combiner_desc {
    uint8_t stage_count;                              /* 1 to SL_COMBINER_MAX_STAGES */
    sl_combiner_stage stages[SL_COMBINER_MAX_STAGES]; /* those past the count are ignored */
    uint8_t swap[4][4];    /* each swap table's sources for red, green, blue and alpha: 0 to 3, red to alpha */
    uint8_t alpha_test;    /* 1: the alpha test below decides which fragments are kept; 0: off */
    uint8_t alpha_comp[2]; /* sl_alpha_compare */
    uint8_t alpha_ref[2];
    uint8_t alpha_op;       /* sl_alpha_op */
    uint8_t fog;            /* sl_fog */
    uint8_t fog_range;      /* 1: the fog's distance is adjusted across the viewport's width; 0: not */
    uint8_t indirect_count; /* 0 to SL_COMBINER_MAX_INDIRECTS */
    sl_combiner_indirect indirects[SL_COMBINER_MAX_INDIRECTS]; /* those past the count are ignored */
    uint8_t output;                                            /* sl_combiner_output */
    uint8_t constant_alpha;       /* 1: the target's alpha is written as constant_alpha_value; 0: the combiner's */
    uint8_t constant_alpha_value; /* 0 to 255 */
    uint8_t write;                /* sl_combiner_write; a constant alpha still replaces its alpha */
    uint8_t depth_texture;        /* sl_combiner_depth_texture */
    uint8_t depth_format;         /* sl_combiner_depth_format */
    uint8_t early_depth;          /* 1: the depth test and write come before the combiner; 0: after it */
    uint8_t texgen_count;         /* 0 to SL_COMBINER_MAX_TEXGENS; 0: the mesh's coordinates, as they are */
    sl_combiner_texgen texgens[SL_COMBINER_MAX_TEXGENS]; /* those past the count are ignored */
    /* The rasterized colors the lighting channels give, GX's color channel count: 0, the mesh's colors as they
       are, unlit; 1, color 0 from COLOR0 and ALPHA0 and color 1 zero; 2, color 1 from COLOR1 and ALPHA1 too.
       Particles are never lit. */
    uint8_t channel_count;
    sl_combiner_lighting lighting[SL_COMBINER_LIGHTING_CHANNELS]; /* COLOR0, COLOR1, ALPHA0, ALPHA1 */
} sl_combiner_desc;

/* A combiner's per-draw values. The registers' starting values and the konst colors are laid out as formats/gx's
   sl_gx_material_params keeps them, red, green, blue and alpha, each signed 11 bits (-1024 to 1023); the GPU sink
   reads the low 11 bits of each. The fog's are as sl_gx_material_params keeps them too, but for its range table,
   whose entries run from the viewport's edge (0) to its center (9), and its center, in the target's pixels. A draw
   whose fog_a or fog_c is not finite is skipped. */
typedef struct sl_combiner_params {
    int16_t registers[4][4]; /* PREV, REG0, REG1 and REG2 */
    int16_t konst[4][4];     /* K0 to K3 */
    float fog_a, fog_c;
    uint32_t fog_b_magnitude; /* 24 bits */
    uint16_t fog_range_k[10]; /* in 64ths, 12 bits each */
    int16_t fog_range_center;
    uint8_t fog_color[3];        /* RGB8 */
    uint8_t fog_b_shift;         /* 0 to 31 */
    uint8_t reserved[2];         /* 0 */
    int16_t ind_matrix[3][2][3]; /* the indirect matrices' rows of three entries, signed 11 bits, in 1024ths */
    int8_t ind_scale_exp[3];     /* each matrix scaled by 2 to this, -17 to 14 */
    uint8_t reserved1;           /* 0 */
    /* The texels each set of coordinates spans in s and t, as GX's coordinate scale holds them; 0: the size of the
       texture they sample, or 0 for a stage that samples none. */
    uint16_t texcoord_size[8][2];
    uint32_t depth_bias; /* 24 bits, added to a depth texture's texel */
    /* The lighting channels' registers (sl_combiner_lighting), channel 0's then channel 1's, RGBA8: their alpha is
       the alpha channels'. */
    uint8_t ambient[2][4];
    uint8_t material[2][4];
} sl_combiner_params;

SL_EXTERN_C_END

#endif
