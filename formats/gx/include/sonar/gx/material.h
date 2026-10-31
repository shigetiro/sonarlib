/* GX materials from register state (rendering.md, Classic materials): tracking the BP and XF registers a display
   list or a FIFO log writes, and decoding the material they describe.

   The register state is plain data. sl_gx_register_bp_write() and sl_gx_register_xf_write() apply writes as the
   GPU does, BP masks included, and take values as sl_gx_dl_callbacks delivers them, so a decode's callbacks can
   feed them directly. A FIFO log's starting state is its BP bank written register by register, as Dolphin's FIFO
   player loads it.

   sl_gx_material_decode() turns the state into a material: the combiner, the pixel engine's state and the lighting
   channels, with values numbered as the GX API numbers them, and the texture coordinate generators, as the XF unit
   holds them. Two states describe the same material when their materials' bytes are equal: the struct has no
   padding, and the decode writes every byte, zeroing the stages, generators and channels past their counts. The
   colors a material's draws use (the combiner registers' starting values, the konst colors, and the lighting
   channels' ambient and material colors) are per-draw parameters, decoded apart by sl_gx_material_colors_decode().

   Every function is pure and thread-safe, and never allocates. */
#ifndef SONAR_GX_MATERIAL_H
#define SONAR_GX_MATERIAL_H

#include <sonar/base/config.h>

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
} sl_gx_tev_stage;

typedef struct sl_gx_material {
    uint8_t stage_count;    /* 1 to 16 */
    uint8_t texgen_count;   /* 0 to 15; GX sets 0 to 8 */
    uint8_t channel_count;  /* 0 to 7; GX sets 0 to 2 */
    uint8_t indirect_count; /* 0 to 7; GX sets 0 to 4 */
    uint8_t cull;           /* sl_gx_cull */
    sl_gx_tev_stage stages[16];
    uint8_t swap[4][4]; /* each swap table's sources for red, green, blue and alpha: 0 to 3, red to alpha */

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

    /* The vertex side, from the XF registers, which count generators and channels apart from the BP's. The
       generators and channels past their counts are zeroed. */
    uint8_t xf_texgen_count;  /* 0 to 15; GX sets 0 to 8 */
    uint8_t xf_channel_count; /* 0 to 3; GX sets 0 to 2 */
    uint8_t dual_texture;     /* 1 when the generators' post-transform matrices apply */
    uint8_t reserved;         /* 0 */
    sl_gx_texgen texgens[8];
    sl_gx_channel_ctrl channels[4]; /* COLOR0, COLOR1, ALPHA0, ALPHA1 */
    uint32_t ztex_bias;             /* 24 bits, added to a depth texture's value */
} sl_gx_material;

/* The colors a material's draws use. The combiner's are signed 11-bit RGBA, -1024 to 1023: the registers'
   starting values, and the konst colors, to which GX writes 0 to 255; other values are kept as written. The
   lighting channels' are RGBA8. */
typedef struct sl_gx_material_colors {
    int16_t tev[4][4]; /* PREV, REG0, REG1 and REG2 */
    int16_t konst[4][4];
    uint8_t ambient[2][4]; /* channels 0 and 1: COLOR0 and ALPHA0's, COLOR1 and ALPHA1's */
    uint8_t material[2][4];
} sl_gx_material_colors;

SL_API void sl_gx_material_decode(const sl_gx_register_state* state, sl_gx_material* material);

SL_API void sl_gx_material_colors_decode(const sl_gx_register_state* state, sl_gx_material_colors* colors);

SL_EXTERN_C_END

#endif
