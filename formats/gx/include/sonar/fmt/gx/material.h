// SPDX-License-Identifier: GPL-3.0-or-later
/* GX materials from register state: tracking the BP and XF registers a display list or a FIFO log writes, and decoding
   the material they describe.

   The register state is plain data. sl_gx_register_bp_write() and sl_gx_register_xf_write() apply writes as the
   GPU does, BP masks included, and take values as sl_gx_dl_callbacks delivers them, so a decode's callbacks can
   feed them directly. sl_gx_dff_register_state() (dff.h) loads a FIFO log's starting state, as Dolphin's FIFO
   player loads it.

   sl_gx_material_decode() turns the state into a material: the combiner and its indirect lookups, fog, the pixel
   engine's state and the lighting channels, with values numbered as the GX API numbers them, and the texture
   coordinate generators, as the XF unit holds them. Two states describe the same material when their materials'
   bytes are equal: the struct has no padding, and the decode writes every byte, zeroing the stages, generators and
   channels past their counts. The values a material's draws use (the combiner registers' starting values, the
   konst colors, the lighting channels' ambient and material colors, the indirect matrices and the fog's
   coefficients) are per-draw parameters, decoded apart by sl_gx_material_params_decode().

   Every function is pure and thread-safe, and never allocates. */
#ifndef SONAR_FMT_GX_MATERIAL_H
#define SONAR_FMT_GX_MATERIAL_H

#include <sonar/config.h>

SL_EXTERN_C_BEGIN

#define SL_GX_BP_REGISTER_COUNT 256u
#define SL_GX_XF_REGISTER_COUNT 88u /* XF addresses 0x1000 to 0x1057 */

/* The registers materials come from. */
typedef struct sl_gx_register_state {
    /* Each BP register's last value, 24 bits; 0xFE holds the mask the next write takes. */
    uint32_t bp[SL_GX_BP_REGISTER_COUNT];
    /* BP 0xE0 to 0xE7 hold the combiner registers and the konst colors, by bit 23 of each write: these keep the
       last write of each kind, red and alpha then blue and green for each of PREV, REG0, REG1 and REG2 (K0 to K3). */
    uint32_t tev_color[8];
    uint32_t konst_color[8];
    uint32_t xf[SL_GX_XF_REGISTER_COUNT];
} sl_gx_register_state;

/* The state the GPU starts in: every register 0, and no BP mask. */
SL_API void sl_gx_register_state_init(sl_gx_register_state* state);

/* A BP write: the register in the top 8 bits, the value in the low 24. The bits outside the mask a write to 0xFE
   set keep their values; any other register's write then clears the mask. */
SL_API void sl_gx_register_bp_write(sl_gx_register_state* state, uint32_t value);

/* count XF registers written from address, as big-endian 32-bit values. Addresses outside the registers (XF
   memory's matrices and lights) are skipped. */
SL_API void sl_gx_register_xf_write(sl_gx_register_state* state, uint32_t address, const void* values, uint32_t count);

/* A combiner input: the color inputs, or the alpha inputs (SL_GX_CA_*). */
typedef enum sl_gx_tev_color_arg {
    SL_GX_CC_CPREV = 0,
    SL_GX_CC_APREV = 1,
    SL_GX_CC_C0 = 2,
    SL_GX_CC_A0 = 3,
    SL_GX_CC_C1 = 4,
    SL_GX_CC_A1 = 5,
    SL_GX_CC_C2 = 6,
    SL_GX_CC_A2 = 7,
    SL_GX_CC_TEXC = 8,
    SL_GX_CC_TEXA = 9,
    SL_GX_CC_RASC = 10,
    SL_GX_CC_RASA = 11,
    SL_GX_CC_ONE = 12,
    SL_GX_CC_HALF = 13,
    SL_GX_CC_KONST = 14,
    SL_GX_CC_ZERO = 15
} sl_gx_tev_color_arg;

typedef enum sl_gx_tev_alpha_arg {
    SL_GX_CA_APREV = 0,
    SL_GX_CA_A0 = 1,
    SL_GX_CA_A1 = 2,
    SL_GX_CA_A2 = 3,
    SL_GX_CA_TEXA = 4,
    SL_GX_CA_RASA = 5,
    SL_GX_CA_KONST = 6,
    SL_GX_CA_ZERO = 7
} sl_gx_tev_alpha_arg;

/* What a combiner does with its inputs: d + (a * (1 - c) + b * c), added or subtracted, or a comparison of a and b
   choosing c or 0, added to d. A comparison compares the red channel, red and green as 16 bits, blue, green and
   red as 24 bits, or each channel apart; in an alpha combiner, the last compares alpha. */
typedef enum sl_gx_tev_op {
    SL_GX_TEV_ADD = 0,
    SL_GX_TEV_SUB = 1,
    SL_GX_TEV_COMP_R8_GT = 8,
    SL_GX_TEV_COMP_R8_EQ = 9,
    SL_GX_TEV_COMP_GR16_GT = 10,
    SL_GX_TEV_COMP_GR16_EQ = 11,
    SL_GX_TEV_COMP_BGR24_GT = 12,
    SL_GX_TEV_COMP_BGR24_EQ = 13,
    SL_GX_TEV_COMP_RGB8_GT = 14, /* SL_GX_TEV_COMP_A8_GT in an alpha combiner */
    SL_GX_TEV_COMP_RGB8_EQ = 15
} sl_gx_tev_op;

typedef enum sl_gx_tev_bias { SL_GX_TB_ZERO = 0, SL_GX_TB_ADDHALF = 1, SL_GX_TB_SUBHALF = 2 } sl_gx_tev_bias;

typedef enum sl_gx_tev_scale {
    SL_GX_CS_SCALE_1 = 0,
    SL_GX_CS_SCALE_2 = 1,
    SL_GX_CS_SCALE_4 = 2,
    SL_GX_CS_DIVIDE_2 = 3
} sl_gx_tev_scale;

typedef enum sl_gx_tev_reg { SL_GX_TEVPREV = 0, SL_GX_TEVREG0 = 1, SL_GX_TEVREG1 = 2, SL_GX_TEVREG2 = 3 } sl_gx_tev_reg;

/* A stage's rasterized color. */
typedef enum sl_gx_channel {
    SL_GX_COLOR0A0 = 4,
    SL_GX_COLOR1A1 = 5,
    SL_GX_COLOR_ZERO = 6, /* also what the reserved selections decode to */
    SL_GX_ALPHA_BUMP = 7,
    SL_GX_ALPHA_BUMPN = 8
} sl_gx_channel;

#define SL_GX_TEXMAP_NULL 0xFFu /* sl_gx_tev_stage.texmap of a stage that reads no texture */

/* The konst color a stage's KONST input reads: a fraction, a whole konst color (color only), or one of its
   channels. */
typedef enum sl_gx_konst_sel {
    SL_GX_KCSEL_1 = 0x00,
    SL_GX_KCSEL_7_8 = 0x01,
    SL_GX_KCSEL_3_4 = 0x02,
    SL_GX_KCSEL_5_8 = 0x03,
    SL_GX_KCSEL_1_2 = 0x04,
    SL_GX_KCSEL_3_8 = 0x05,
    SL_GX_KCSEL_1_4 = 0x06,
    SL_GX_KCSEL_1_8 = 0x07,
    SL_GX_KCSEL_K0 = 0x0C,
    SL_GX_KCSEL_K1 = 0x0D,
    SL_GX_KCSEL_K2 = 0x0E,
    SL_GX_KCSEL_K3 = 0x0F,
    SL_GX_KCSEL_K0_R = 0x10,
    SL_GX_KCSEL_K1_R = 0x11,
    SL_GX_KCSEL_K2_R = 0x12,
    SL_GX_KCSEL_K3_R = 0x13,
    SL_GX_KCSEL_K0_G = 0x14,
    SL_GX_KCSEL_K1_G = 0x15,
    SL_GX_KCSEL_K2_G = 0x16,
    SL_GX_KCSEL_K3_G = 0x17,
    SL_GX_KCSEL_K0_B = 0x18,
    SL_GX_KCSEL_K1_B = 0x19,
    SL_GX_KCSEL_K2_B = 0x1A,
    SL_GX_KCSEL_K3_B = 0x1B,
    SL_GX_KCSEL_K0_A = 0x1C,
    SL_GX_KCSEL_K1_A = 0x1D,
    SL_GX_KCSEL_K2_A = 0x1E,
    SL_GX_KCSEL_K3_A = 0x1F
} sl_gx_konst_sel;

/* NEVER, LESS, EQUAL, LEQUAL, GREATER, NEQUAL, GEQUAL and ALWAYS, in that order. */
typedef enum sl_gx_compare {
    SL_GX_NEVER = 0,
    SL_GX_LESS = 1,
    SL_GX_EQUAL = 2,
    SL_GX_LEQUAL = 3,
    SL_GX_GREATER = 4,
    SL_GX_NEQUAL = 5,
    SL_GX_GEQUAL = 6,
    SL_GX_ALWAYS = 7
} sl_gx_compare;

typedef enum sl_gx_alpha_op {
    SL_GX_AOP_AND = 0,
    SL_GX_AOP_OR = 1,
    SL_GX_AOP_XOR = 2,
    SL_GX_AOP_XNOR = 3
} sl_gx_alpha_op;

typedef enum sl_gx_cull {
    SL_GX_CULL_NONE = 0,
    SL_GX_CULL_FRONT = 1,
    SL_GX_CULL_BACK = 2,
    SL_GX_CULL_ALL = 3
} sl_gx_cull;

/* Blending wins over the logic operation when both are on, as on the GPU. */
typedef enum sl_gx_blend_mode {
    SL_GX_BM_NONE = 0,
    SL_GX_BM_BLEND = 1,
    SL_GX_BM_LOGIC = 2,
    SL_GX_BM_SUBTRACT = 3 /* destination minus source, whatever the factors */
} sl_gx_blend_mode;

/* COLOR is the other side's color: the destination's in the source factor, the source's in the destination's. */
typedef enum sl_gx_blend_factor {
    SL_GX_BL_ZERO = 0,
    SL_GX_BL_ONE = 1,
    SL_GX_BL_COLOR = 2,
    SL_GX_BL_INVCOLOR = 3,
    SL_GX_BL_SRCALPHA = 4,
    SL_GX_BL_INVSRCALPHA = 5,
    SL_GX_BL_DSTALPHA = 6,
    SL_GX_BL_INVDSTALPHA = 7
} sl_gx_blend_factor;

/* The logic operations, CLEAR to SET, as GX numbers them (GX_LO_*). */
typedef enum sl_gx_logic_op {
    SL_GX_LO_CLEAR = 0,
    SL_GX_LO_AND = 1,
    SL_GX_LO_REVAND = 2,
    SL_GX_LO_COPY = 3,
    SL_GX_LO_INVAND = 4,
    SL_GX_LO_NOOP = 5,
    SL_GX_LO_XOR = 6,
    SL_GX_LO_OR = 7,
    SL_GX_LO_NOR = 8,
    SL_GX_LO_EQUIV = 9,
    SL_GX_LO_INV = 10,
    SL_GX_LO_REVOR = 11,
    SL_GX_LO_INVCOPY = 12,
    SL_GX_LO_INVOR = 13,
    SL_GX_LO_NAND = 14,
    SL_GX_LO_SET = 15
} sl_gx_logic_op;

/* The framebuffer's format (GX_PF_*). */
typedef enum sl_gx_pixel_format {
    SL_GX_PF_RGB8_Z24 = 0,
    SL_GX_PF_RGBA6_Z24 = 1,
    SL_GX_PF_RGB565_Z16 = 2,
    SL_GX_PF_Z24 = 3,
    SL_GX_PF_Y8 = 4,
    SL_GX_PF_U8 = 5,
    SL_GX_PF_V8 = 6,
    SL_GX_PF_YUV420 = 7
} sl_gx_pixel_format;

typedef enum sl_gx_tex_offset {
    SL_GX_TO_ZERO = 0,
    SL_GX_TO_SIXTEENTH = 1,
    SL_GX_TO_EIGHTH = 2,
    SL_GX_TO_FOURTH = 3,
    SL_GX_TO_HALF = 4,
    SL_GX_TO_ONE = 5
} sl_gx_tex_offset;

typedef enum sl_gx_ztex_op { SL_GX_ZT_DISABLE = 0, SL_GX_ZT_ADD = 1, SL_GX_ZT_REPLACE = 2 } sl_gx_ztex_op;

typedef enum sl_gx_ztex_format { SL_GX_ZTF_Z8 = 0, SL_GX_ZTF_Z16 = 1, SL_GX_ZTF_Z24X8 = 2 } sl_gx_ztex_format;

/* A texture coordinate generator, as the XF unit holds it: GX's generator functions each set several of these. */
typedef enum sl_gx_texgen_type {
    SL_GX_TEXGEN_REGULAR = 0, /* the source row times the texture matrix */
    SL_GX_TEXGEN_EMBOSS = 1,  /* an earlier coordinate, offset towards a light (GX_TG_BUMP0 to 7) */
    SL_GX_TEXGEN_COLOR0 = 2,  /* color 0's red and green (GX_TG_SRTG) */
    SL_GX_TEXGEN_COLOR1 = 3
} sl_gx_texgen_type;

/* The vertex data a generator reads. Position, normal, binormal and tangent come as ABC1; texture coordinates as
   AB11. */
typedef enum sl_gx_texgen_row {
    SL_GX_ROW_POSITION = 0,
    SL_GX_ROW_NORMAL = 1,
    SL_GX_ROW_COLORS = 2,
    SL_GX_ROW_BINORMAL = 3,
    SL_GX_ROW_TANGENT = 4,
    SL_GX_ROW_TEX0 = 5 /* through SL_GX_ROW_TEX0 + 7 */
} sl_gx_texgen_row;

typedef struct sl_gx_texgen {
    uint8_t type;           /* sl_gx_texgen_type; 4 to 7 are kept as written */
    uint8_t projected;      /* 1 for a 3x4 matrix and STQ coordinates, 0 for 2x4 and ST */
    uint8_t abc1;           /* 1 when the source's third component is read, 0 when it is 1 */
    uint8_t row;            /* sl_gx_texgen_row; up to 31 */
    uint8_t emboss_source;  /* an emboss generator's coordinate, 0 to 7 */
    uint8_t emboss_light;   /* and its light, 0 to 7 */
    uint8_t post_normalize; /* 1 to normalize before the post-transform matrix */
    uint8_t post_matrix;    /* the post-transform matrix: GX_PTTEXMTXn - 64, 61 for GX_PTIDENTITY */
} sl_gx_texgen;

typedef enum sl_gx_color_src { SL_GX_SRC_REG = 0, SL_GX_SRC_VTX = 1 } sl_gx_color_src;
typedef enum sl_gx_diffuse_fn { SL_GX_DF_NONE = 0, SL_GX_DF_SIGN = 1, SL_GX_DF_CLAMP = 2 } sl_gx_diffuse_fn;
typedef enum sl_gx_attn_fn { SL_GX_AF_SPEC = 0, SL_GX_AF_SPOT = 1, SL_GX_AF_NONE = 2 } sl_gx_attn_fn;

/* A lighting channel's control: COLOR0, COLOR1, ALPHA0 or ALPHA1. */
typedef struct sl_gx_channel_ctrl {
    uint8_t lighting;     /* 1 when the channel is lit */
    uint8_t material_src; /* sl_gx_color_src */
    uint8_t ambient_src;  /* sl_gx_color_src */
    uint8_t lights;       /* bit n for light n */
    uint8_t diffuse;      /* sl_gx_diffuse_fn; 3 is kept as written */
    uint8_t attenuation;  /* sl_gx_attn_fn; the GPU's fourth setting attenuates as NONE */
} sl_gx_channel_ctrl;

/* An indirect lookup, before the stages that use it: GXSetIndTexOrder and GXSetIndTexCoordScale. */
typedef enum sl_gx_ind_scale { /* the coordinate divided by 1 to 256 */
                               SL_GX_ITS_1 = 0,
                               SL_GX_ITS_2 = 1,
                               SL_GX_ITS_4 = 2,
                               SL_GX_ITS_8 = 3,
                               SL_GX_ITS_16 = 4,
                               SL_GX_ITS_32 = 5,
                               SL_GX_ITS_64 = 6,
                               SL_GX_ITS_128 = 7,
                               SL_GX_ITS_256 = 8
} sl_gx_ind_scale;

typedef struct sl_gx_ind_stage {
    uint8_t texmap, texcoord; /* 0 to 7 */
    uint8_t scale_s, scale_t; /* sl_gx_ind_scale; up to 15 */
} sl_gx_ind_stage;

/* A TEV stage's use of an indirect lookup: GXSetTevIndirect. */
typedef enum sl_gx_ind_format { SL_GX_ITF_8 = 0, SL_GX_ITF_5 = 1, SL_GX_ITF_4 = 2, SL_GX_ITF_3 = 3 } sl_gx_ind_format;

typedef enum sl_gx_ind_bias {
    SL_GX_ITB_NONE = 0, /* bit 0 biases S, bit 1 T, bit 2 U */
    SL_GX_ITB_S = 1,
    SL_GX_ITB_T = 2,
    SL_GX_ITB_ST = 3,
    SL_GX_ITB_U = 4,
    SL_GX_ITB_SU = 5,
    SL_GX_ITB_TU = 6,
    SL_GX_ITB_STU = 7
} sl_gx_ind_bias;

typedef enum sl_gx_ind_alpha {
    SL_GX_ITBA_OFF = 0,
    SL_GX_ITBA_S = 1,
    SL_GX_ITBA_T = 2,
    SL_GX_ITBA_U = 3
} sl_gx_ind_alpha;

/* The offset matrix: one of the three, or one built from the S or T coordinate scaled as the matrix of that
   number is. */
typedef enum sl_gx_ind_mtx {
    SL_GX_ITM_OFF = 0,
    SL_GX_ITM_0 = 1,
    SL_GX_ITM_1 = 2,
    SL_GX_ITM_2 = 3,
    SL_GX_ITM_S0 = 5,
    SL_GX_ITM_S1 = 6,
    SL_GX_ITM_S2 = 7,
    SL_GX_ITM_T0 = 9,
    SL_GX_ITM_T1 = 10,
    SL_GX_ITM_T2 = 11
} sl_gx_ind_mtx;

typedef enum sl_gx_ind_wrap {
    SL_GX_ITW_OFF = 0,
    SL_GX_ITW_256 = 1,
    SL_GX_ITW_128 = 2,
    SL_GX_ITW_64 = 3,
    SL_GX_ITW_32 = 4,
    SL_GX_ITW_16 = 5,
    SL_GX_ITW_0 = 6
} sl_gx_ind_wrap;

typedef struct sl_gx_tev_indirect {
    uint8_t ind_stage;      /* 0 to 3 */
    uint8_t format;         /* sl_gx_ind_format */
    uint8_t bias;           /* sl_gx_ind_bias */
    uint8_t bump_alpha;     /* sl_gx_ind_alpha */
    uint8_t matrix;         /* sl_gx_ind_mtx; the others up to 15 are kept as written */
    uint8_t wrap_s, wrap_t; /* sl_gx_ind_wrap; 7 is kept as written */
    uint8_t add_prev;       /* 1 to add the previous stage's coordinate */
    uint8_t utc_lod;        /* 1 to pick the level of detail from the coordinate before its offset */
} sl_gx_tev_indirect;

/* Fog, as GXSetFog numbers it: bit 3 for an orthographic projection, then the function. */
typedef enum sl_gx_fog_type {
    SL_GX_FOG_NONE = 0,
    SL_GX_FOG_PERSP_LIN = 2,
    SL_GX_FOG_PERSP_EXP = 4,
    SL_GX_FOG_PERSP_EXP2 = 5,
    SL_GX_FOG_PERSP_REVEXP = 6,
    SL_GX_FOG_PERSP_REVEXP2 = 7,
    SL_GX_FOG_ORTHO_LIN = 10,
    SL_GX_FOG_ORTHO_EXP = 12,
    SL_GX_FOG_ORTHO_EXP2 = 13,
    SL_GX_FOG_ORTHO_REVEXP = 14,
    SL_GX_FOG_ORTHO_REVEXP2 = 15
} sl_gx_fog_type;

typedef struct sl_gx_tev_combiner {
    uint8_t a, b, c, d; /* sl_gx_tev_color_arg, or sl_gx_tev_alpha_arg */
    uint8_t op;         /* sl_gx_tev_op */
    uint8_t bias;       /* sl_gx_tev_bias; 0 for a comparison */
    uint8_t scale;      /* sl_gx_tev_scale; 0 for a comparison */
    uint8_t clamp;      /* 1 to clamp the result to 0 to 255 */
    uint8_t dest;       /* sl_gx_tev_reg */
} sl_gx_tev_combiner;

typedef struct sl_gx_tev_stage {
    sl_gx_tev_combiner color, alpha;
    uint8_t texmap;                   /* 0 to 7, or SL_GX_TEXMAP_NULL */
    uint8_t texcoord;                 /* 0 to 7 */
    uint8_t channel;                  /* sl_gx_channel */
    uint8_t konst_color, konst_alpha; /* sl_gx_konst_sel */
    uint8_t ras_swap, tex_swap;       /* swap tables, 0 to 3 */
    sl_gx_tev_indirect indirect;
} sl_gx_tev_stage;

typedef struct sl_gx_material {
    uint8_t stage_count;    /* 1 to 16 */
    uint8_t texgen_count;   /* 0 to 15; GX sets 0 to 8 */
    uint8_t channel_count;  /* 0 to 7; GX sets 0 to 2 */
    uint8_t indirect_count; /* 0 to 7; GX sets 0 to 4 */
    uint8_t cull;           /* sl_gx_cull */
    sl_gx_tev_stage stages[16];
    uint8_t swap[4][4];            /* each swap table's sources for red, green, blue and alpha: 0 to 3, red to alpha */
    sl_gx_ind_stage ind_stages[4]; /* those past the indirect count are zeroed */

    /* The alpha test passes when comp0 against ref0, op, comp1 against ref1 holds. */
    uint8_t alpha_comp0, alpha_ref0, alpha_op, alpha_comp1, alpha_ref1; /* sl_gx_compare, sl_gx_alpha_op */

    uint8_t blend_mode;               /* sl_gx_blend_mode */
    uint8_t blend_src, blend_dst;     /* sl_gx_blend_factor */
    uint8_t logic_op;                 /* sl_gx_logic_op */
    uint8_t color_write, alpha_write; /* 1 when the framebuffer's color or alpha is written */
    uint8_t dither;
    uint8_t dst_alpha_enable, dst_alpha; /* when enabled, the alpha written is dst_alpha */

    uint8_t depth_test, depth_func, depth_write; /* depth_func: sl_gx_compare */
    uint8_t early_depth;                         /* 1 when the depth test runs before texturing */
    uint8_t depth_freeze;                        /* 1 when triangles take a reference triangle's depth slope */
    uint8_t pixel_format;                        /* sl_gx_pixel_format */
    uint8_t depth_format;                        /* the compressed depth format of RGB565_Z16: 0 linear to 3 far */
    uint8_t ztex_op, ztex_format;                /* sl_gx_ztex_op, sl_gx_ztex_format */
    uint8_t fog_type;                            /* sl_gx_fog_type; 1, 3, 8, 9 and 11 are kept as written */
    uint8_t fog_range;                           /* 1 when fog is adjusted across the screen's width */

    /* The vertex side, from the XF registers, which count generators and channels apart from the BP's. The
       generators and channels past their counts are zeroed. */
    uint8_t xf_texgen_count;  /* 0 to 15; GX sets 0 to 8 */
    uint8_t xf_channel_count; /* 0 to 3; GX sets 0 to 2 */
    uint8_t dual_texture;     /* 1 when the generators' post-transform matrices apply */
    uint8_t reserved[3];      /* 0 */
    sl_gx_texgen texgens[8];
    sl_gx_channel_ctrl channels[4]; /* COLOR0, COLOR1, ALPHA0, ALPHA1 */
    uint32_t ztex_bias;             /* 24 bits, added to a depth texture's value */
} sl_gx_material;

/* The values a material's draws use. The combiner's colors are signed 11-bit RGBA, -1024 to 1023: the registers'
   starting values, and the konst colors, to which GX writes 0 to 255; other values are kept as written. The
   lighting channels' are RGBA8. */
typedef struct sl_gx_material_params {
    int16_t tev[4][4]; /* PREV, REG0, REG1 and REG2 */
    int16_t konst[4][4];
    uint8_t ambient[2][4]; /* channels 0 and 1: COLOR0 and ALPHA0's, COLOR1 and ALPHA1's */
    uint8_t material[2][4];

    /* Fog as GXSetFog and GXSetFogRangeAdj write it. GXSetFog's A, B and C become a = A / 2 to the b_shift,
       b_magnitude = B's mantissa, 0.5 to 1, in 2^23ths, b_shift = B's exponent + 1, and c = C. a and c are floats
       with their low 12 mantissa bits cleared. */
    float fog_a, fog_c;
    uint32_t fog_b_magnitude; /* 24 bits */

    /* The indirect matrices, ITM_0 to ITM_2: each row's three entries in 1024ths, -1024 to 1023, scaled by 2 to the
       ind_scale_exp. */
    int16_t ind_matrix[3][2][3];
    uint16_t fog_range_k[10]; /* GXFogAdjTable's, 12 bits each */
    int16_t fog_range_center; /* GXSetFogRangeAdj's center, -342 to 681 */
    int8_t ind_scale_exp[3];  /* -17 to 14 */
    uint8_t fog_color[3];     /* RGB8 */
    uint8_t fog_b_shift;      /* 0 to 31 */
    uint8_t reserved[3];      /* 0 */

    /* The texels coordinates n span in s and t, 1 to 65536: the coordinate scale GX sets to the size of the texture
       they sample, or GXSetTexCoordScaleManually's. */
    uint32_t texcoord_size[8][2];

    /* GXSetLineWidth and GXSetPointSize: the width and size in sixths of a pixel, the offsets added to the
       coordinates that take them across a line's width and a point's square, and the aspect-ratio flag, which
       Dolphin ignores. Coordinates n take a line's or a point's offset when bit n of line_texcoords or
       point_texcoords is set, as GXEnableTexOffsets sets it. */
    uint8_t line_width, point_size;
    uint8_t line_tex_offset, point_tex_offset; /* sl_gx_tex_offset; 6 and 7 are kept as written */
    uint8_t line_texcoords, point_texcoords;
    uint8_t line_aspect; /* 1 when the width is adjusted for the aspect ratio */
    uint8_t reserved2;   /* 0 */
} sl_gx_material_params;

SL_API void sl_gx_material_decode(const sl_gx_register_state* state, sl_gx_material* material);

SL_API void sl_gx_material_params_decode(const sl_gx_register_state* state, sl_gx_material_params* params);

SL_EXTERN_C_END

#endif
