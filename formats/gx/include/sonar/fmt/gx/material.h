// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   GX materials from register state: tracking the BP and XF registers a display list or a FIFO log writes, and decoding
   the material they describe.

   The register state is plain data. sl_gx_register_bp_write() and sl_gx_register_xf_write() apply writes as the
   GPU does, BP masks included, and take values as sl_gx_dl_callbacks delivers them, so a decode's callbacks can
   feed them directly. A development tool, sl_gx_dff_register_state(), loads a FIFO log's starting state into one, as
   Dolphin's FIFO player loads it.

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

#define SL_GX_BP_REGISTER_COUNT 256u /**< BP addresses 0x00 to 0xFF */
#define SL_GX_XF_REGISTER_COUNT 88u  /**< XF addresses 0x1000 to 0x1057 */

/** The registers materials come from. */
typedef struct sl_gx_register_state {
    /** Each BP register's last value, 24 bits; 0xFE holds the mask the next write takes. */
    uint32_t bp[SL_GX_BP_REGISTER_COUNT];
    /** BP 0xE0 to 0xE7 hold the combiner registers and the konst colors, by bit 23 of each write: these keep the
        last write of each kind, red and alpha then blue and green for each of PREV, REG0, REG1 and REG2 (K0 to K3). */
    uint32_t tev_color[8];
    uint32_t konst_color[8];              /**< the writes with bit 23 set, K0 to K3, laid out as tev_color is */
    uint32_t xf[SL_GX_XF_REGISTER_COUNT]; /**< each XF register's last value, from 0x1000 */
} sl_gx_register_state;

/** The state the GPU starts in: every register 0 but the BP mask, 0xFE, which holds 0xFFFFFF, so the next write
    sets every bit. A NULL state is ignored. Any thread; no other call may use the state meanwhile. */
SL_API void sl_gx_register_state_init(sl_gx_register_state* state);

/** A BP write: the register in the top 8 bits, the value in the low 24. The bits outside the mask a write to 0xFE
    set keep their values; any other register's write then ends the mask, so the next write sets every bit. A write
    to 0xE0 to 0xE7 also goes to tev_color or konst_color, by its bit 23. A NULL state is ignored. Any thread; no
    other call may use the state meanwhile. */
SL_API void sl_gx_register_bp_write(sl_gx_register_state* state, uint32_t value);

/** count XF registers written from address, as big-endian 32-bit values. Addresses outside the registers (XF
    memory's matrices and lights) are skipped. A NULL state, or NULL values with a count, is ignored. Any thread; no
    other call may use the state meanwhile. */
SL_API void sl_gx_register_xf_write(sl_gx_register_state* state, uint32_t address, const void* values, uint32_t count);

/** A combiner input: the color inputs, or the alpha inputs (SL_GX_CA_*). */
typedef enum sl_gx_tev_color_arg {
    SL_GX_CC_CPREV = 0,  /**< PREV's color */
    SL_GX_CC_APREV = 1,  /**< PREV's alpha */
    SL_GX_CC_C0 = 2,     /**< REG0's color */
    SL_GX_CC_A0 = 3,     /**< REG0's alpha */
    SL_GX_CC_C1 = 4,     /**< REG1's color */
    SL_GX_CC_A1 = 5,     /**< REG1's alpha */
    SL_GX_CC_C2 = 6,     /**< REG2's color */
    SL_GX_CC_A2 = 7,     /**< REG2's alpha */
    SL_GX_CC_TEXC = 8,   /**< the texture's color */
    SL_GX_CC_TEXA = 9,   /**< the texture's alpha */
    SL_GX_CC_RASC = 10,  /**< the rasterized color */
    SL_GX_CC_RASA = 11,  /**< the rasterized alpha */
    SL_GX_CC_ONE = 12,   /**< 1 */
    SL_GX_CC_HALF = 13,  /**< 0.5 */
    SL_GX_CC_KONST = 14, /**< the konst color the stage selects */
    SL_GX_CC_ZERO = 15   /**< 0 */
} sl_gx_tev_color_arg;

/** A combiner's alpha input (GX_CA_*), in an alpha combiner. */
typedef enum sl_gx_tev_alpha_arg {
    SL_GX_CA_APREV = 0, /**< PREV's alpha */
    SL_GX_CA_A0 = 1,    /**< REG0's alpha */
    SL_GX_CA_A1 = 2,    /**< REG1's alpha */
    SL_GX_CA_A2 = 3,    /**< REG2's alpha */
    SL_GX_CA_TEXA = 4,  /**< the texture's alpha */
    SL_GX_CA_RASA = 5,  /**< the rasterized alpha */
    SL_GX_CA_KONST = 6, /**< the konst alpha the stage selects */
    SL_GX_CA_ZERO = 7   /**< 0 */
} sl_gx_tev_alpha_arg;

/** What a combiner does with its inputs: d + (a * (1 - c) + b * c), added or subtracted, or a comparison of a and b
    choosing c or 0, added to d. A comparison compares the red channel, red and green as 16 bits, blue, green and
    red as 24 bits, or each channel apart; in an alpha combiner, the last compares alpha. */
typedef enum sl_gx_tev_op {
    SL_GX_TEV_ADD = 0,            /**< added to d */
    SL_GX_TEV_SUB = 1,            /**< subtracted from d */
    SL_GX_TEV_COMP_R8_GT = 8,     /**< c where a's red is greater than b's */
    SL_GX_TEV_COMP_R8_EQ = 9,     /**< c where a's red equals b's */
    SL_GX_TEV_COMP_GR16_GT = 10,  /**< c where a's green and red, as 16 bits, are greater than b's */
    SL_GX_TEV_COMP_GR16_EQ = 11,  /**< c where a's green and red equal b's */
    SL_GX_TEV_COMP_BGR24_GT = 12, /**< c where a's blue, green and red, as 24 bits, are greater than b's */
    SL_GX_TEV_COMP_BGR24_EQ = 13, /**< c where a's blue, green and red equal b's */
    SL_GX_TEV_COMP_RGB8_GT = 14,  /**< per channel, c where a's is greater; SL_GX_TEV_COMP_A8_GT in an alpha combiner */
    SL_GX_TEV_COMP_RGB8_EQ = 15   /**< per channel, c where a's equals b's; SL_GX_TEV_COMP_A8_EQ in an alpha combiner */
} sl_gx_tev_op;

/** A combiner's bias (GX_TB_*), added before the scale: SL_GX_TB_ZERO adds 0, SL_GX_TB_ADDHALF 0.5 and
    SL_GX_TB_SUBHALF -0.5. */
typedef enum sl_gx_tev_bias { SL_GX_TB_ZERO = 0, SL_GX_TB_ADDHALF = 1, SL_GX_TB_SUBHALF = 2 } sl_gx_tev_bias;

/** A combiner's scale (GX_CS_*), applied last. */
typedef enum sl_gx_tev_scale {
    SL_GX_CS_SCALE_1 = 0, /**< times 1 */
    SL_GX_CS_SCALE_2 = 1, /**< times 2 */
    SL_GX_CS_SCALE_4 = 2, /**< times 4 */
    SL_GX_CS_DIVIDE_2 = 3 /**< divided by 2 */
} sl_gx_tev_scale;

/** A combiner's destination register (GX_TEVPREV, GX_TEVREG0 to GX_TEVREG2): SL_GX_TEVPREV, SL_GX_TEVREG0,
    SL_GX_TEVREG1 or SL_GX_TEVREG2, which the inputs CPREV and APREV, C0 and A0, and so on read. */
typedef enum sl_gx_tev_reg { SL_GX_TEVPREV = 0, SL_GX_TEVREG0 = 1, SL_GX_TEVREG1 = 2, SL_GX_TEVREG2 = 3 } sl_gx_tev_reg;

/** A stage's rasterized color. */
typedef enum sl_gx_channel {
    SL_GX_COLOR0A0 = 4,   /**< lighting channel 0's color and alpha */
    SL_GX_COLOR1A1 = 5,   /**< lighting channel 1's color and alpha */
    SL_GX_COLOR_ZERO = 6, /**< 0; also what the reserved selections decode to */
    SL_GX_ALPHA_BUMP = 7, /**< the bump alpha of the stage's indirect lookup (sl_gx_ind_alpha) */
    SL_GX_ALPHA_BUMPN = 8 /**< the bump alpha, normalized to 0 to 255 */
} sl_gx_channel;

#define SL_GX_TEXMAP_NULL 0xFFu /**< sl_gx_tev_stage.texmap of a stage that reads no texture */

/** The konst color a stage's KONST input reads: a fraction, a whole konst color (color only), or one of its
    channels. */
typedef enum sl_gx_konst_sel {
    SL_GX_KCSEL_1 = 0x00,    /**< 1 */
    SL_GX_KCSEL_7_8 = 0x01,  /**< 7/8 */
    SL_GX_KCSEL_3_4 = 0x02,  /**< 3/4 */
    SL_GX_KCSEL_5_8 = 0x03,  /**< 5/8 */
    SL_GX_KCSEL_1_2 = 0x04,  /**< 1/2 */
    SL_GX_KCSEL_3_8 = 0x05,  /**< 3/8 */
    SL_GX_KCSEL_1_4 = 0x06,  /**< 1/4 */
    SL_GX_KCSEL_1_8 = 0x07,  /**< 1/8 */
    SL_GX_KCSEL_K0 = 0x0C,   /**< konst color 0, whole */
    SL_GX_KCSEL_K1 = 0x0D,   /**< konst color 1, whole */
    SL_GX_KCSEL_K2 = 0x0E,   /**< konst color 2, whole */
    SL_GX_KCSEL_K3 = 0x0F,   /**< konst color 3, whole */
    SL_GX_KCSEL_K0_R = 0x10, /**< konst color 0's red */
    SL_GX_KCSEL_K1_R = 0x11, /**< konst color 1's red */
    SL_GX_KCSEL_K2_R = 0x12, /**< konst color 2's red */
    SL_GX_KCSEL_K3_R = 0x13, /**< konst color 3's red */
    SL_GX_KCSEL_K0_G = 0x14, /**< konst color 0's green */
    SL_GX_KCSEL_K1_G = 0x15, /**< konst color 1's green */
    SL_GX_KCSEL_K2_G = 0x16, /**< konst color 2's green */
    SL_GX_KCSEL_K3_G = 0x17, /**< konst color 3's green */
    SL_GX_KCSEL_K0_B = 0x18, /**< konst color 0's blue */
    SL_GX_KCSEL_K1_B = 0x19, /**< konst color 1's blue */
    SL_GX_KCSEL_K2_B = 0x1A, /**< konst color 2's blue */
    SL_GX_KCSEL_K3_B = 0x1B, /**< konst color 3's blue */
    SL_GX_KCSEL_K0_A = 0x1C, /**< konst color 0's alpha */
    SL_GX_KCSEL_K1_A = 0x1D, /**< konst color 1's alpha */
    SL_GX_KCSEL_K2_A = 0x1E, /**< konst color 2's alpha */
    SL_GX_KCSEL_K3_A = 0x1F  /**< konst color 3's alpha */
} sl_gx_konst_sel;

/** NEVER, LESS, EQUAL, LEQUAL, GREATER, NEQUAL, GEQUAL and ALWAYS, in that order. */
typedef enum sl_gx_compare {
    SL_GX_NEVER = 0,   /**< never passes */
    SL_GX_LESS = 1,    /**< less than */
    SL_GX_EQUAL = 2,   /**< equal */
    SL_GX_LEQUAL = 3,  /**< less than or equal */
    SL_GX_GREATER = 4, /**< greater than */
    SL_GX_NEQUAL = 5,  /**< not equal */
    SL_GX_GEQUAL = 6,  /**< greater than or equal */
    SL_GX_ALWAYS = 7   /**< always passes */
} sl_gx_compare;

/** How the alpha test combines its two comparisons (GX_AOP_*). */
typedef enum sl_gx_alpha_op {
    SL_GX_AOP_AND = 0, /**< both pass */
    SL_GX_AOP_OR = 1,  /**< either passes */
    SL_GX_AOP_XOR = 2, /**< one passes and the other fails */
    SL_GX_AOP_XNOR = 3 /**< both pass or both fail */
} sl_gx_alpha_op;

/** The triangles culled, as GX numbers them (GX_CULL_*). */
typedef enum sl_gx_cull {
    SL_GX_CULL_NONE = 0,  /**< none */
    SL_GX_CULL_FRONT = 1, /**< front faces */
    SL_GX_CULL_BACK = 2,  /**< back faces */
    SL_GX_CULL_ALL = 3    /**< all */
} sl_gx_cull;

/** Blending wins over the logic operation when both are on, as on the GPU. */
typedef enum sl_gx_blend_mode {
    SL_GX_BM_NONE = 0,    /**< the source as it is */
    SL_GX_BM_BLEND = 1,   /**< blending by the factors */
    SL_GX_BM_LOGIC = 2,   /**< the logic operation */
    SL_GX_BM_SUBTRACT = 3 /**< destination minus source, whatever the factors */
} sl_gx_blend_mode;

/** COLOR is the other side's color: the destination's in the source factor, the source's in the destination's. */
typedef enum sl_gx_blend_factor {
    SL_GX_BL_ZERO = 0,        /**< 0 */
    SL_GX_BL_ONE = 1,         /**< 1 */
    SL_GX_BL_COLOR = 2,       /**< the other side's color */
    SL_GX_BL_INVCOLOR = 3,    /**< 1 minus the other side's color */
    SL_GX_BL_SRCALPHA = 4,    /**< the source's alpha */
    SL_GX_BL_INVSRCALPHA = 5, /**< 1 minus the source's alpha */
    SL_GX_BL_DSTALPHA = 6,    /**< the destination's alpha */
    SL_GX_BL_INVDSTALPHA = 7  /**< 1 minus the destination's alpha */
} sl_gx_blend_factor;

/** The logic operations, CLEAR to SET, as GX numbers them (GX_LO_*), of the source `s` and the destination `d`. */
typedef enum sl_gx_logic_op {
    SL_GX_LO_CLEAR = 0,    /**< `0` */
    SL_GX_LO_AND = 1,      /**< `s & d` */
    SL_GX_LO_REVAND = 2,   /**< `s & ~d` */
    SL_GX_LO_COPY = 3,     /**< `s` */
    SL_GX_LO_INVAND = 4,   /**< `~s & d` */
    SL_GX_LO_NOOP = 5,     /**< `d` */
    SL_GX_LO_XOR = 6,      /**< `s ^ d` */
    SL_GX_LO_OR = 7,       /**< `s | d` */
    SL_GX_LO_NOR = 8,      /**< `~(s | d)` */
    SL_GX_LO_EQUIV = 9,    /**< `~(s ^ d)` */
    SL_GX_LO_INV = 10,     /**< `~d` */
    SL_GX_LO_REVOR = 11,   /**< `s | ~d` */
    SL_GX_LO_INVCOPY = 12, /**< `~s` */
    SL_GX_LO_INVOR = 13,   /**< `~s | d` */
    SL_GX_LO_NAND = 14,    /**< `~(s & d)` */
    SL_GX_LO_SET = 15      /**< every bit set */
} sl_gx_logic_op;

/** The framebuffer's format (GX_PF_*). */
typedef enum sl_gx_pixel_format {
    SL_GX_PF_RGB8_Z24 = 0,   /**< 8-bit red, green and blue, no alpha, 24-bit depth */
    SL_GX_PF_RGBA6_Z24 = 1,  /**< 6-bit red, green, blue and alpha, 24-bit depth */
    SL_GX_PF_RGB565_Z16 = 2, /**< RGB565, no alpha, 16-bit depth: GX's multisampled format */
    SL_GX_PF_Z24 = 3,        /**< 24-bit depth, for copies of depth */
    SL_GX_PF_Y8 = 4,         /**< GX_PF_Y8 */
    SL_GX_PF_U8 = 5,         /**< GX_PF_U8 */
    SL_GX_PF_V8 = 6,         /**< GX_PF_V8 */
    SL_GX_PF_YUV420 = 7      /**< GX_PF_YUV420 */
} sl_gx_pixel_format;

/** The offset GXSetLineWidth and GXSetPointSize add to texture coordinates across a line's width or a point's
    square (GX_TO_*). */
typedef enum sl_gx_tex_offset {
    SL_GX_TO_ZERO = 0,      /**< 0 */
    SL_GX_TO_SIXTEENTH = 1, /**< 1/16 */
    SL_GX_TO_EIGHTH = 2,    /**< 1/8 */
    SL_GX_TO_FOURTH = 3,    /**< 1/4 */
    SL_GX_TO_HALF = 4,      /**< 1/2 */
    SL_GX_TO_ONE = 5        /**< 1 */
} sl_gx_tex_offset;

/** What a depth texture does to a fragment's depth (GXSetZTexture's GX_ZT_*): SL_GX_ZT_DISABLE nothing,
    SL_GX_ZT_ADD adds the texel to it, SL_GX_ZT_REPLACE replaces it with the texel. */
typedef enum sl_gx_ztex_op { SL_GX_ZT_DISABLE = 0, SL_GX_ZT_ADD = 1, SL_GX_ZT_REPLACE = 2 } sl_gx_ztex_op;

/** How a depth texture's texel is read (GXSetZTexture's format): SL_GX_ZTF_Z8 as 8 bits of depth, SL_GX_ZTF_Z16
    as 16 and SL_GX_ZTF_Z24X8 as 24. */
typedef enum sl_gx_ztex_format { SL_GX_ZTF_Z8 = 0, SL_GX_ZTF_Z16 = 1, SL_GX_ZTF_Z24X8 = 2 } sl_gx_ztex_format;

/** What a texture coordinate generator makes, as the XF unit numbers it. */
typedef enum sl_gx_texgen_type {
    SL_GX_TEXGEN_REGULAR = 0, /**< the source row times the texture matrix */
    SL_GX_TEXGEN_EMBOSS = 1,  /**< an earlier coordinate, offset towards a light (GX_TG_BUMP0 to 7) */
    SL_GX_TEXGEN_COLOR0 = 2,  /**< color 0's red and green (GX_TG_SRTG) */
    SL_GX_TEXGEN_COLOR1 = 3   /**< color 1's red and green */
} sl_gx_texgen_type;

/** The vertex data a generator reads. Position, normal, binormal and tangent come as ABC1; texture coordinates as
    AB11. */
typedef enum sl_gx_texgen_row {
    SL_GX_ROW_POSITION = 0, /**< the position */
    SL_GX_ROW_NORMAL = 1,   /**< the normal */
    SL_GX_ROW_COLORS = 2,   /**< the colors */
    SL_GX_ROW_BINORMAL = 3, /**< the binormal */
    SL_GX_ROW_TANGENT = 4,  /**< the tangent */
    SL_GX_ROW_TEX0 = 5      /**< texture coordinates 0, through SL_GX_ROW_TEX0 + 7 */
} sl_gx_texgen_row;

/** A texture coordinate generator, as the XF unit holds it: GX's generator functions each set several of these. */
typedef struct sl_gx_texgen {
    uint8_t type;           /**< sl_gx_texgen_type; 4 to 7 are kept as written */
    uint8_t projected;      /**< 1 for a 3x4 matrix and STQ coordinates, 0 for 2x4 and ST */
    uint8_t abc1;           /**< 1 when the source's third component is read, 0 when it is 1 */
    uint8_t row;            /**< sl_gx_texgen_row; up to 31 */
    uint8_t emboss_source;  /**< an emboss generator's coordinate, 0 to 7 */
    uint8_t emboss_light;   /**< and its light, 0 to 7 */
    uint8_t post_normalize; /**< 1 to normalize before the post-transform matrix */
    uint8_t post_matrix;    /**< the post-transform matrix: GX_PTTEXMTXn - 64, 61 for GX_PTIDENTITY */
} sl_gx_texgen;

/** Where a lighting channel's material or ambient color comes from (GX_SRC_*): SL_GX_SRC_REG the channel's
    register, SL_GX_SRC_VTX the vertex's color. */
typedef enum sl_gx_color_src { SL_GX_SRC_REG = 0, SL_GX_SRC_VTX = 1 } sl_gx_color_src;
/** How a light's angle to the surface scales it (GX_DF_*): SL_GX_DF_NONE not at all, SL_GX_DF_SIGN by the cosine,
    SL_GX_DF_CLAMP by the cosine, at least 0. */
typedef enum sl_gx_diffuse_fn { SL_GX_DF_NONE = 0, SL_GX_DF_SIGN = 1, SL_GX_DF_CLAMP = 2 } sl_gx_diffuse_fn;
/** How a light fades (GX_AF_*): SL_GX_AF_SPEC as a specular light, SL_GX_AF_SPOT by its spot and distance
    attenuation, SL_GX_AF_NONE not at all. */
typedef enum sl_gx_attn_fn { SL_GX_AF_SPEC = 0, SL_GX_AF_SPOT = 1, SL_GX_AF_NONE = 2 } sl_gx_attn_fn;

/** A lighting channel's control: COLOR0, COLOR1, ALPHA0 or ALPHA1. */
typedef struct sl_gx_channel_ctrl {
    uint8_t lighting;     /**< 1 when the channel is lit */
    uint8_t material_src; /**< sl_gx_color_src */
    uint8_t ambient_src;  /**< sl_gx_color_src */
    uint8_t lights;       /**< bit n for light n */
    uint8_t diffuse;      /**< sl_gx_diffuse_fn; 3 is kept as written */
    uint8_t attenuation;  /**< sl_gx_attn_fn; the GPU's fourth setting attenuates as NONE */
} sl_gx_channel_ctrl;

/** What an indirect lookup divides a coordinate by before it reads its texture (GX_ITS_*). */
typedef enum sl_gx_ind_scale {
    SL_GX_ITS_1 = 0,   /**< divided by 1 */
    SL_GX_ITS_2 = 1,   /**< divided by 2 */
    SL_GX_ITS_4 = 2,   /**< divided by 4 */
    SL_GX_ITS_8 = 3,   /**< divided by 8 */
    SL_GX_ITS_16 = 4,  /**< divided by 16 */
    SL_GX_ITS_32 = 5,  /**< divided by 32 */
    SL_GX_ITS_64 = 6,  /**< divided by 64 */
    SL_GX_ITS_128 = 7, /**< divided by 128 */
    SL_GX_ITS_256 = 8  /**< divided by 256 */
} sl_gx_ind_scale;

/** An indirect lookup, before the stages that use it: GXSetIndTexOrder and GXSetIndTexCoordScale. */
typedef struct sl_gx_ind_stage {
    /** The texture map the lookup reads, 0 to 7. */
    uint8_t texmap, texcoord; /**< the texture coordinates it reads it at, 0 to 7 */
    /** What it divides the S coordinate by: sl_gx_ind_scale; up to 15. */
    uint8_t scale_s, scale_t; /**< what it divides the T coordinate by, the same way */
} sl_gx_ind_stage;

/** How many bits of each of an indirect texel's components make its offset (GX_ITF_*): SL_GX_ITF_8 8, SL_GX_ITF_5 5,
    SL_GX_ITF_4 4 and SL_GX_ITF_3 3. */
typedef enum sl_gx_ind_format { SL_GX_ITF_8 = 0, SL_GX_ITF_5 = 1, SL_GX_ITF_4 = 2, SL_GX_ITF_3 = 3 } sl_gx_ind_format;

/** The components of an indirect texel that are biased before they offset (GX_ITB_*): bit 0 biases S, bit 1 T and
    bit 2 U. */
typedef enum sl_gx_ind_bias {
    SL_GX_ITB_NONE = 0, /**< none */
    SL_GX_ITB_S = 1,    /**< S */
    SL_GX_ITB_T = 2,    /**< T */
    SL_GX_ITB_ST = 3,   /**< S and T */
    SL_GX_ITB_U = 4,    /**< U */
    SL_GX_ITB_SU = 5,   /**< S and U */
    SL_GX_ITB_TU = 6,   /**< T and U */
    SL_GX_ITB_STU = 7   /**< S, T and U */
} sl_gx_ind_bias;

/** The component of an indirect texel a stage's bump alpha comes from (GX_ITBA_*). */
typedef enum sl_gx_ind_alpha {
    SL_GX_ITBA_OFF = 0, /**< none: the stage sets no bump alpha */
    SL_GX_ITBA_S = 1,   /**< the S component */
    SL_GX_ITBA_T = 2,   /**< the T component */
    SL_GX_ITBA_U = 3    /**< the U component */
} sl_gx_ind_alpha;

/** The offset matrix: one of the three, or one built from the S or T coordinate scaled as the matrix of that
    number is. */
typedef enum sl_gx_ind_mtx {
    SL_GX_ITM_OFF = 0, /**< no offset */
    SL_GX_ITM_0 = 1,   /**< matrix 0 */
    SL_GX_ITM_1 = 2,   /**< matrix 1 */
    SL_GX_ITM_2 = 3,   /**< matrix 2 */
    SL_GX_ITM_S0 = 5,  /**< built from S, scaled as matrix 0 */
    SL_GX_ITM_S1 = 6,  /**< built from S, scaled as matrix 1 */
    SL_GX_ITM_S2 = 7,  /**< built from S, scaled as matrix 2 */
    SL_GX_ITM_T0 = 9,  /**< built from T, scaled as matrix 0 */
    SL_GX_ITM_T1 = 10, /**< built from T, scaled as matrix 1 */
    SL_GX_ITM_T2 = 11  /**< built from T, scaled as matrix 2 */
} sl_gx_ind_mtx;

/** How a stage wraps its texture coordinate before it adds the offset (GX_ITW_*). */
typedef enum sl_gx_ind_wrap {
    SL_GX_ITW_OFF = 0, /**< not wrapped */
    SL_GX_ITW_256 = 1, /**< wrapped to 256 texels */
    SL_GX_ITW_128 = 2, /**< wrapped to 128 texels */
    SL_GX_ITW_64 = 3,  /**< wrapped to 64 texels */
    SL_GX_ITW_32 = 4,  /**< wrapped to 32 texels */
    SL_GX_ITW_16 = 5,  /**< wrapped to 16 texels */
    SL_GX_ITW_0 = 6    /**< 0: the offset alone */
} sl_gx_ind_wrap;

/** A TEV stage's use of an indirect lookup: GXSetTevIndirect. */
typedef struct sl_gx_tev_indirect {
    uint8_t ind_stage;      /**< 0 to 3 */
    uint8_t format;         /**< sl_gx_ind_format */
    uint8_t bias;           /**< sl_gx_ind_bias */
    uint8_t bump_alpha;     /**< sl_gx_ind_alpha */
    uint8_t matrix;         /**< sl_gx_ind_mtx; the others up to 15 are kept as written */
    /** How the S coordinate wraps: sl_gx_ind_wrap; 7 is kept as written. */
    uint8_t wrap_s, wrap_t; /**< how the T coordinate wraps, the same way */
    uint8_t add_prev;       /**< 1 to add the previous stage's coordinate */
    uint8_t utc_lod;        /**< 1 to pick the level of detail from the coordinate before its offset */
} sl_gx_tev_indirect;

/** Fog, as GXSetFog numbers it: bit 3 for an orthographic projection, then the function. */
typedef enum sl_gx_fog_type {
    SL_GX_FOG_NONE = 0,          /**< no fog */
    SL_GX_FOG_PERSP_LIN = 2,     /**< linear */
    SL_GX_FOG_PERSP_EXP = 4,     /**< exponential */
    SL_GX_FOG_PERSP_EXP2 = 5,    /**< exponential squared */
    SL_GX_FOG_PERSP_REVEXP = 6,  /**< reverse exponential */
    SL_GX_FOG_PERSP_REVEXP2 = 7, /**< reverse exponential squared */
    SL_GX_FOG_ORTHO_LIN = 10,    /**< linear, orthographic */
    SL_GX_FOG_ORTHO_EXP = 12,    /**< exponential, orthographic */
    SL_GX_FOG_ORTHO_EXP2 = 13,   /**< exponential squared, orthographic */
    SL_GX_FOG_ORTHO_REVEXP = 14, /**< reverse exponential, orthographic */
    SL_GX_FOG_ORTHO_REVEXP2 = 15 /**< reverse exponential squared, orthographic */
} sl_gx_fog_type;

/** One of a TEV stage's two combiners: GXSetTevColorIn and GXSetTevColorOp, or GXSetTevAlphaIn and
    GXSetTevAlphaOp. */
typedef struct sl_gx_tev_combiner {
    /** @name Inputs */
    /** @{ */
    /** The inputs a, b, c and d that sl_gx_tev_op names: sl_gx_tev_color_arg in a color combiner, or
        sl_gx_tev_alpha_arg in an alpha combiner. */
    uint8_t a, b, c, d;
    /** @} */
    uint8_t op;         /**< sl_gx_tev_op */
    uint8_t bias;       /**< sl_gx_tev_bias; 0 for a comparison */
    uint8_t scale;      /**< sl_gx_tev_scale; 0 for a comparison */
    uint8_t clamp;      /**< 1 to clamp the result to 0 to 255 */
    uint8_t dest;       /**< sl_gx_tev_reg */
} sl_gx_tev_combiner;

/** A TEV stage: its combiners, the texture and rasterized color they read, its konst selections and swap tables,
    and its use of an indirect lookup. */
typedef struct sl_gx_tev_stage {
    /** The color combiner. */
    sl_gx_tev_combiner color, alpha;  /**< the alpha combiner */
    uint8_t texmap;                   /**< 0 to 7, or SL_GX_TEXMAP_NULL */
    uint8_t texcoord;                 /**< 0 to 7 */
    uint8_t channel;                  /**< sl_gx_channel */
    /** What the color combiner's KONST input reads: sl_gx_konst_sel. */
    uint8_t konst_color, konst_alpha; /**< what the alpha combiner's reads: sl_gx_konst_sel, not a whole color */
    /** The swap table the rasterized color goes through, 0 to 3. */
    uint8_t ras_swap, tex_swap;  /**< the swap table the texture's color goes through, 0 to 3 */
    sl_gx_tev_indirect indirect; /**< the stage's use of an indirect lookup */
} sl_gx_tev_stage;

/** The material a register state describes, as sl_gx_material_decode() writes it. */
typedef struct sl_gx_material {
    uint8_t stage_count;    /**< 1 to 16; 0 only when decoded from a NULL state */
    uint8_t texgen_count;   /**< 0 to 15; GX sets 0 to 8 */
    uint8_t channel_count;  /**< 0 to 7; GX sets 0 to 2 */
    uint8_t indirect_count; /**< 0 to 7; GX sets 0 to 4 */
    uint8_t cull;           /**< sl_gx_cull */
    /** The TEV stages; those past stage_count are zeroed. */
    sl_gx_tev_stage stages[16];
    uint8_t swap[4][4];            /**< each swap table's sources for red, green, blue and alpha: 0 to 3, red to
                                        alpha */
    sl_gx_ind_stage ind_stages[4]; /**< those past the indirect count are zeroed */

    /** @name Alpha test */
    /** @{ */
    /** The alpha test passes when comp0 against ref0, op, comp1 against ref1 holds, as GXSetAlphaCompare sets them:
        a fragment's alpha compared by alpha_comp0, an sl_gx_compare, with alpha_ref0, 0 to 255, and by alpha_comp1
        with alpha_ref1, the two results combined by alpha_op, an sl_gx_alpha_op. */
    uint8_t alpha_comp0, alpha_ref0, alpha_op, alpha_comp1, alpha_ref1;
    /** @} */

    uint8_t blend_mode;               /**< sl_gx_blend_mode */
    /** The source's blend factor: sl_gx_blend_factor. */
    uint8_t blend_src, blend_dst;     /**< the destination's: sl_gx_blend_factor */
    uint8_t logic_op;                 /**< sl_gx_logic_op */
    /** 1 when the framebuffer's color is written. */
    uint8_t color_write, alpha_write; /**< 1 when its alpha is written */
    uint8_t dither;                   /**< 1 when the color is dithered (GXSetDither) */
    /** 1 when the alpha written is dst_alpha (GXSetDstAlpha). */
    uint8_t dst_alpha_enable, dst_alpha; /**< the alpha written when dst_alpha_enable is 1, 0 to 255 */

    /** @name Depth test */
    /** @{ */
    /** The depth test, as GXSetZMode sets it: depth_test 1 when it is on, depth_func its sl_gx_compare, and
        depth_write 1 when depth is written. */
    uint8_t depth_test, depth_func, depth_write;
    /** @} */
    uint8_t early_depth;                         /**< 1 when the depth test runs before texturing */
    uint8_t depth_freeze;                        /**< 1 when triangles take a reference triangle's depth slope */
    uint8_t pixel_format;                        /**< sl_gx_pixel_format */
    uint8_t depth_format;                        /**< the compressed depth format of RGB565_Z16: 0 linear to 3 far */
    /** What a depth texture does: sl_gx_ztex_op. */
    uint8_t ztex_op, ztex_format;                /**< its format: sl_gx_ztex_format */
    uint8_t fog_type;                            /**< sl_gx_fog_type; 1, 3, 8, 9 and 11 are kept as written */
    uint8_t fog_range;                           /**< 1 when fog is adjusted across the screen's width */

    /** The vertex side, from the XF registers, which count generators and channels apart from the BP's. The
        generators and channels past their counts are zeroed. This is the generator count, 0 to 15, of which GX
        sets 0 to 8. */
    uint8_t xf_texgen_count;
    uint8_t xf_channel_count; /**< 0 to 3; GX sets 0 to 2 */
    uint8_t dual_texture;     /**< 1 when the generators' post-transform matrices apply */
    uint8_t reserved[3];      /**< 0 */
    /** The texture coordinate generators; those past xf_texgen_count are zeroed. */
    sl_gx_texgen texgens[8];
    sl_gx_channel_ctrl channels[4]; /**< COLOR0, COLOR1, ALPHA0, ALPHA1; zeroed for channels past the count */
    uint32_t ztex_bias;             /**< 24 bits, added to a depth texture's value */
} sl_gx_material;

/** The values a material's draws use. The combiner's colors are signed 11-bit RGBA, -1024 to 1023: the registers'
    starting values, and the konst colors, to which GX writes 0 to 255; other values are kept as written. The
    lighting channels' are RGBA8. */
typedef struct sl_gx_material_params {
    int16_t tev[4][4];      /**< PREV, REG0, REG1 and REG2 */
    int16_t konst[4][4];    /**< konst colors 0 to 3 */
    uint8_t ambient[2][4];  /**< channels 0 and 1: COLOR0 and ALPHA0's, COLOR1 and ALPHA1's */
    uint8_t material[2][4]; /**< the material colors, the same way */

    /** Fog as GXSetFog and GXSetFogRangeAdj write it. GXSetFog's A, B and C become a = A / 2 to the b_shift,
        b_magnitude = B's mantissa, 0.5 to 1, in 2^23ths, b_shift = B's exponent + 1, and c = C. a and c are floats
        with their low 12 mantissa bits cleared. */
    float fog_a, fog_c;       /**< c, a float the same way as a */
    uint32_t fog_b_magnitude; /**< 24 bits */

    /** The indirect matrices, ITM_0 to ITM_2: each row's three entries in 1024ths, -1024 to 1023, scaled by 2 to the
        ind_scale_exp. */
    int16_t ind_matrix[3][2][3];
    uint16_t fog_range_k[10]; /**< GXFogAdjTable's, 12 bits each */
    int16_t fog_range_center; /**< GXSetFogRangeAdj's center, -342 to 681 */
    int8_t ind_scale_exp[3];  /**< -17 to 14 */
    uint8_t fog_color[3];     /**< RGB8 */
    uint8_t fog_b_shift;      /**< 0 to 31 */
    uint8_t reserved[3];      /**< 0 */

    /** The texels coordinates n span in s and t, 1 to 65536: the coordinate scale GX sets to the size of the texture
        they sample, or GXSetTexCoordScaleManually's. */
    uint32_t texcoord_size[8][2];

    /** GXSetLineWidth and GXSetPointSize: the width and size in sixths of a pixel, the offsets added to the
        coordinates that take them across a line's width and a point's square, and the aspect-ratio flag, which
        Dolphin ignores. Coordinates n take a line's or a point's offset when bit n of line_texcoords or
        point_texcoords is set, as GXEnableTexOffsets sets it. line_width is the line's width. */
    uint8_t line_width, point_size; /**< the point's size */
    /** The line's offset: sl_gx_tex_offset; 6 and 7 are kept as written. */
    uint8_t line_tex_offset, point_tex_offset; /**< the point's offset, the same way */
    /** @name Coordinates with offsets */
    /** @{ */
    /** Bit n set when coordinates n take the line's offset (line_texcoords) or the point's (point_texcoords). */
    uint8_t line_texcoords, point_texcoords;
    /** @} */
    uint8_t line_aspect; /**< 1 when the width is adjusted for the aspect ratio */
    uint8_t reserved2;   /**< 0 */
} sl_gx_material_params;

/** Decodes the material state describes into material, writing every byte. A NULL state gives a zeroed material, its
    stage_count 0; a NULL material is ignored. Any thread. */
SL_API void sl_gx_material_decode(const sl_gx_register_state* state, sl_gx_material* material);

/** Decodes the values the draws of state's material use into params, writing every byte. A NULL state gives zeroed
    params; a NULL params is ignored. Any thread. */
SL_API void sl_gx_material_params_decode(const sl_gx_register_state* state, sl_gx_material_params* params);

SL_EXTERN_C_END

#endif
