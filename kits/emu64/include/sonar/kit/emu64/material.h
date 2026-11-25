// SPDX-License-Identifier: GPL-3.0-or-later
/* emu64's materials. emu64, Animal Crossing's F3DEX2 interpreter, keeps the N64's combine mode, othermode, geometry
   mode, colors, fog, lights, G_TEXTURE and look-at, marks what each command changes dirty, and before each draw turns
   what is dirty into GX's tiles, TEV stages, blending, depth, alpha test, culling, fog, lighting channels and texture
   matrices (dirty_check, texture_matrix, texture_gen), which a rectangle then partly overrides (fill_rectangle,
   draw_rectangle). The kit keeps the same state, takes the same commands and makes the same choices, sets up the tiles
   of the textures it is made with (texture.h), and gives each draw a cached native material, the combiner values it
   draws with and its texture matrices. The port's emu64 glue calls it where emu64 handles those commands and draws; it
   never sees GX's state.

   GX's state is kept as emu64 leaves it, history included: a combine mode sets only the stages emu64 sets, and the
   others keep what earlier modes and rectangles left, a new blend color reaches the alpha test only when othermode
   low is next dirtied, and a fill rectangle's lighting channel and coordinate generators stay until emu64 sets them
   again. G_TEXTURE's scales and the look-at reach a texture matrix only when it is next made, after tile 0 or 1 is
   next dirty. A draw's material is the material that state draws as, found again by its description (render.h,
   sl_material_cache), so the same look keeps one material however it was reached.

   The mapping is emu64's, with its debug flags (aflags) clear, as the game leaves them, onto an RGBA6 EFB:
   - The combine mode is emu64's (combine_tev, combine_manual and combine_auto), and reads the registers as emu64 sets
     them: REG0 the fill color with the primitive color's LOD fraction as its alpha, REG1 the primitive color and
     REG2 the environment color; KONST alpha is 255.
   - GX's state becomes core's as the GX front end maps it (sl_gxf_material): blending by SL_BLEND_CUSTOM equations
     whose alpha takes the color's factors, and culling with front and back swapped, since GX's front faces wind
     clockwise on screen and core's counter-clockwise. State that draws the same is described the same.
   - Fog is linear between the depths the projection gives G_MW_FOG's factors, when the first cycle of othermode low's
     blender takes the fog color, the geometry mode has G_FOG and the multiplier is not 0, with the values GXSetFog's
     registers decode to (formats/gx), computed as the console computes them.
   - A stage's texture n is emu64's texture map n, the tile of that number (texture.h's sl_emu64_bind_tile), and its
     coordinates n are coordinate generator n's. A stage whose units read no TEXC or TEXA has no texture
     (SL_COMBINER_NO_TEXTURE), as the GX front end binds none for it, and nothing is bound for it. A generator reads the
   mesh's coordinates 0 through the draw's texture matrix for it (sl_draw_desc.texture_xforms); one past GX's count
   reads coordinates 7, which an emu64 mesh never has, and gives 0 as GX does. Generators 0 and 1 keep what emu64 last
   set them to: coordinates 0 through no matrix, as emu64_init and a texture rectangle leave them; through the 2x4
   matrix texture_matrix makes from the tile's corner, size and shifts and G_TEXTURE's scales; or, under G_TEXTURE_GEN,
   the normal through the 3x4 one texture_gen makes with the look-at. The normal reaches it in world space, by its
   joint's normal matrix, so the recorder multiplies the 3x4 matrix by the camera's rotation (normal_matrices).
   - A triangle's decal under othermode low's ZMODE_DEC, with G_ZBUFFER and without G_DECAL_EQUAL, moves its depth
     by -0.0001 under G_DECAL_LEQUAL and +0.0001 under G_DECAL_GEQUAL (sl_material_desc.depth_offset), as
     set_position moves its vertices.
   - One lighting channel: lit by the draw's lights 0 to n - 1 with the ambient color for G_LIGHTING, with SPOT
     attenuation for G_LIGHTING_POSITIONAL, its alpha the vertex's; the vertex's color and alpha otherwise; a
     rectangle's white.

   Game thread, as the render module's materials are. */
#ifndef SONAR_KIT_EMU64_MATERIAL_H
#define SONAR_KIT_EMU64_MATERIAL_H

#include <sonar/config.h>
#include <sonar/math.h>
#include <sonar/kit/emu64/texture.h>
#include <sonar/render.h>

#include <stdint.h>

SL_EXTERN_C_BEGIN

/* The command bytes of a combine mode: N64's, and the TEV form emu64 rewrites a static display list's to the first
   time it runs. */
#define SL_EMU64_G_SETCOMBINE 0xFCu
#define SL_EMU64_G_SETCOMBINE_TEV 0xD0u

/* Which of emu64's mappings made the combine mode's stages. */
typedef enum sl_emu64_combine_path {
    SL_EMU64_COMBINE_TEV = 0,        /* a G_SETCOMBINE_TEV command's own stages */
    SL_EMU64_COMBINE_MANUAL = 1,     /* one of the 33 modes emu64 maps by hand */
    SL_EMU64_COMBINE_AUTO = 2,       /* the general mapping */
    SL_EMU64_COMBINE_UNSUPPORTED = 3 /* none, for a mode that reads TEXEL1: one stage of white and KONST alpha */
} sl_emu64_combine_path;

/* emu64's projection as its fog reads it, as a G_MTX command that loads one leaves it: the matrix (projection_mtx),
   the near and far distances emu64 finds in it, and its type (projection_type): 0, GX_PERSPECTIVE, or else
   orthographic. */
typedef struct sl_emu64_projection {
    float mtx[4][4];
    float nearz, farz;
    uint8_t type;
} sl_emu64_projection;

/* What emu64 draws. */
typedef enum sl_emu64_draw {
    SL_EMU64_DRAW_TRIANGLES = 0,        /* triangles, quads and lines, after dirty_check of the texture's tile */
    SL_EMU64_DRAW_FILL_RECTANGLE = 1,   /* G_FILLRECT: fill_rectangle */
    SL_EMU64_DRAW_TEXTURE_RECTANGLE = 2 /* G_TEXRECT: draw_rectangle of a tile */
} sl_emu64_draw;

/* A draw's material and values. */
typedef struct sl_emu64_draw_material {
    sl_material material;      /* the zero handle when the render module refuses it, or has stopped */
    sl_combiner_params params; /* the registers, lighting channels' colors and fog */
    uint8_t textures;          /* bit n: a stage samples texture n, to bind as emu64's tile n */
    uint8_t cull_all;          /* 1: GX_CULL_ALL, under which triangles draw nothing, and lines still draw */
    uint8_t combine_path;      /* sl_emu64_combine_path of the last combine mode emu64 mapped */
    uint8_t texture_matrices;  /* bit n: coordinate generator n reads through texture_mtx[n] */
    uint8_t normal_matrices;   /* bit n: generator n reads the normal (texture_gen), a subset of texture_matrices */
    uint8_t order_independent; /* 1: triangles that draw the same in any order among others of this kind: opaque,
                                  not a decal, testing depth LESS and writing it, writing color and not alpha */
    sl_mat34 texture_mtx[2];   /* generator 0's and 1's matrix: a 2x4's rows with row 2 (0, 0, 1, 0), a normal
                                  generator's 3x4, or, with its bit clear, the identity */
} sl_emu64_draw_material;

typedef struct sl_emu64_materials sl_emu64_materials;

/* emu64's state as emu64_init leaves it, with every flag dirty, setting up the tiles of textures, which outlive the
   materials. NULL for NULL textures, or when out of memory. */
SL_API sl_emu64_materials* sl_emu64_materials_create(sl_emu64_textures* textures);
/* Releases the materials it made: before the render module stops, whose materials they are. NULL is ignored. */
SL_API void sl_emu64_materials_destroy(sl_emu64_materials* materials);

/* emu64_init, which the game runs before each display list task: emu64's and GX's state as create leaves them, with
   coordinate generators 0 and 1 reading through no matrix. The materials stay cached. The textures' part is
   sl_emu64_textures_reset: the port calls both. */
SL_API void sl_emu64_materials_reset(sl_emu64_materials* materials);

/* A combine mode, G_SETCOMBINE's, G_SETCOMBINE_NOTEV's or G_SETCOMBINE_TEV's two words, w0 the one with the command
   byte. A command byte other than G_SETCOMBINE_TEV reads as G_SETCOMBINE. Marks it dirty when it changes. */
SL_API void sl_emu64_set_combine(sl_emu64_materials* materials, uint32_t w0, uint32_t w1);

/* Othermode high and low as G_SETOTHERMODE_H, G_SETOTHERMODE_L and G_RDPSETOTHERMODE leave them, and the geometry
   mode as G_GEOMETRYMODE does: the whole word, which emu64 merges from the command's bits. Each marks what it
   changes dirty, as emu64 does. */
SL_API void sl_emu64_set_othermode_high(sl_emu64_materials* materials, uint32_t othermode_high);
SL_API void sl_emu64_set_othermode_low(sl_emu64_materials* materials, uint32_t othermode_low);
SL_API void sl_emu64_set_geometry_mode(sl_emu64_materials* materials, uint32_t geometry_mode);

/* G_SETPRIMCOLOR's color, 0xRRGGBBAA, and LOD fraction (prim_level); G_SETENVCOLOR's, G_SETBLENDCOLOR's and
   G_SETFOGCOLOR's colors; G_SETFILLCOLOR's word, whose high 16 bits are an RGBA5551 color; and G_SETTEXEDGEALPHA's
   alpha, 144 until the game sets it. */
SL_API void sl_emu64_set_prim_color(sl_emu64_materials* materials, uint32_t color, uint8_t lod_fraction);
SL_API void sl_emu64_set_env_color(sl_emu64_materials* materials, uint32_t color);
SL_API void sl_emu64_set_blend_color(sl_emu64_materials* materials, uint32_t color);
SL_API void sl_emu64_set_fog_color(sl_emu64_materials* materials, uint32_t color);
SL_API void sl_emu64_set_fill_color(sl_emu64_materials* materials, uint32_t fill);
SL_API void sl_emu64_set_tex_edge_alpha(sl_emu64_materials* materials, uint8_t alpha);

/* G_TEXTURE's words: on, tile and level in w0, the S and T scales in w1. */
SL_API void sl_emu64_set_texture(sl_emu64_materials* materials, uint32_t w0, uint32_t w1);

/* G_SPECIAL_1's G_SPECIAL_TA_MODE parameter: G_TA_N64 (0) or G_TA_DOLPHIN (1). */
SL_API void sl_emu64_set_texture_adjust(sl_emu64_materials* materials, uint32_t mode);

/* G_MOVEMEM's look-at direction: axis 0 for G_MVO_LOOKATX, 1 for G_MVO_LOOKATY. Another axis, or a NULL dir, is
   ignored. */
SL_API void sl_emu64_set_look_at(sl_emu64_materials* materials, uint32_t axis, const int8_t dir[3]);

/* G_MW_FOG's fog factors: the multiplier and offset. */
SL_API void sl_emu64_set_fog_factors(sl_emu64_materials* materials, int16_t zmult, int16_t zoffset);

/* A projection G_MTX command loads. NULL is ignored. */
SL_API void sl_emu64_set_projection(sl_emu64_materials* materials, const sl_emu64_projection* projection);

/* The lights G_MW_NUMLIGHT counts and G_MOVEMEM or G_MW_LIGHTCOL loads: their count, 0 to 7, and the color of the
   light after them, the ambient one, 0xRRGGBBAA. */
SL_API void sl_emu64_set_lights(sl_emu64_materials* materials, uint32_t count, uint32_t ambient);

/* The material and values a draw of kind draw (sl_emu64_draw) draws with: emu64's dirty_check, its texture block
   first, setting up the dirty tiles from G_TEXTURE's tile through its level plus one for triangles and from tile
   through the one after it for a texture rectangle, and texture_matrix for triangles; then for a rectangle what
   fill_rectangle or draw_rectangle sets before it draws. tile is a texture rectangle's tile, 0 to 7, and is
   otherwise ignored. Returns 1, or 0, with out zeroed, for a draw past TEXTURE_RECTANGLE, a tile past 7 or a NULL
   argument; out's material is the zero handle when the render module refuses it. */
SL_API int sl_emu64_material(sl_emu64_materials* materials, uint32_t draw, uint32_t tile, sl_emu64_draw_material* out);

/* Starts a new frame, once per frame emu64 draws: materials no draw has used for 30 frames are released. */
SL_API void sl_emu64_materials_frame(sl_emu64_materials* materials);

SL_EXTERN_C_END

#endif
