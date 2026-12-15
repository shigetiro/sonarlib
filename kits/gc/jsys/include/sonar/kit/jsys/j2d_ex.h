// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   JSystem J2D Extended + JParticle + ScreenFX helpers (part of sonar::kit_jsys):
   - Textured and multi-stage TEV 2D quads/meshes for J2DPicture, J2DWindow, J2DTextBox, J2DMaterial, and J2DScreen,
     with automatic widescreen anchoring (SL_VIEW_2D, sl_anchor_of_rect, SL_ANCHOR_STRETCH for full-screen fades) and
     independent sonar.video.ui_scale.
   - Retained/immediate JParticle billboard, stripe, line, and point drawing (JPABaseShape, JPAChildShape,
     JPAExTexShape) with full TEV & indirect textures into SL_VIEW_OVER_SCENE or the active 3D scene view.
   - Generic JSystem 3D/2D immediate-mode strip/quad/line primitives for game-level seam files (weather, rain,
     cloth/capes, minimap/dungeon map, fade overlays, bloom/blur screen quads) with zero GX calls.

   Game thread. */
#ifndef SONAR_KIT_JSYS_J2D_EX_H
#define SONAR_KIT_JSYS_J2D_EX_H

#include <sonar/config.h>
#include <sonar/fmt/gx/material.h>
#include <sonar/fmt/rarc/bti.h>
#include <sonar/kit/jsys/j2d.h>
#include <sonar/render.h>
#include <sonar/result.h>

#include <stddef.h>
#include <stdint.h>

SL_EXTERN_C_BEGIN

/** Opaque extended JSystem 2D/particle/FX recorder. Created with sl_jsys_ex_create, freed with sl_jsys_ex_destroy. */
typedef struct sl_jsys_ex sl_jsys_ex;

/** Creation descriptor for sl_jsys_ex_create. */
typedef struct sl_jsys_ex_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_jsys_ex_desc); /**< in C: SL_SIZE(sl_jsys_ex_desc) */
    uint32_t frame_width;                               /**< logical frame width (e.g. 608 or 640) */
    uint32_t frame_height;                              /**< logical frame height (e.g. 448 or 480) */
    sl_combiner_output output;                          /**< 0: SL_COMBINER_OUTPUT_RGBA8 */
    int32_t register_kit;                               /**< nonzero: register "jsys_ex" with sl_kit_register */
} sl_jsys_ex_desc;

/** One textured/colored vertex for J2D Ex, JParticle, or 3D ScreenFX primitives. */
typedef struct sl_jsys_ex_vertex {
    float x;          /**< position X */
    float y;          /**< position Y */
    float z;          /**< position Z */
    uint8_t color[4]; /**< RGBA8 vertex color 0 */
    float s;          /**< primary texture coordinate U (texcoord 0) */
    float t;          /**< primary texture coordinate V (texcoord 0) */
    float s1;         /**< optional secondary texture coordinate U (texcoord 1) */
    float t1;         /**< optional secondary texture coordinate V (texcoord 1) */
} sl_jsys_ex_vertex;

/** Blend/depth/TEV state for a J2D Ex, JParticle, or ScreenFX draw. */
typedef struct sl_jsys_ex_state {
    uint32_t struct_size SL_SIZE_INIT(sl_jsys_ex_state); /**< in C: SL_SIZE(sl_jsys_ex_state) */
    /** When combiner_override is non-NULL, uses full GX TEV combiner + params; otherwise builds a fast 1- or 2-stage
        textured/tinted/black-white-remapped combiner from the fields below. */
    const sl_combiner_desc* combiner_override;
    const sl_combiner_params* params_override; /**< combiner params paired with combiner_override */
    /* Simple J2D / JParticle color-remap mode (when combiner_override is NULL):
       color = lerp(black_color, white_color, tex_or_one) * vertex_color */
    uint8_t black_color[4];                            /**< default {0, 0, 0, 0} */
    uint8_t white_color[4];                            /**< default {255, 255, 255, 255} */
    sl_texture_binding textures[SL_DRAW_MAX_TEXTURES]; /**< bound texture handles and samplers */
    uint32_t texture_count;                            /**< number of valid entries in textures */
    uint8_t blend_mode;                                /**< sl_gx_blend_mode (0 none, 1 blend, 3 subtract) */
    uint8_t blend_src;                                 /**< sl_gx_blend_factor (default SL_GX_BL_SRCALPHA) */
    uint8_t blend_dst;                                 /**< sl_gx_blend_factor (default SL_GX_BL_INVSRCALPHA) */
    uint8_t cull;                                      /**< sl_gx_cull (default SL_GX_CULL_NONE) */
    uint8_t z_enable;                                  /**< 0: no depth test */
    uint8_t z_write;                                   /**< 0: no depth write */
    uint8_t z_func;                                    /**< sl_gx_compare (default SL_GX_LEQUAL) */
    uint8_t alpha_test;                                /**< nonzero: enable alpha compare below */
    uint8_t alpha_comp[2];                             /**< sl_alpha_compare pair */
    uint8_t alpha_ref[2];                              /**< 8-bit alpha reference values */
    uint8_t alpha_op;                                  /**< sl_alpha_op combining alpha_comp[0] and [1] */
    sl_draw_class draw_class;                          /**< SL_DRAW_CLASS_HUD, SL_DRAW_CLASS_EFFECT, etc. */
    uint32_t draw_flags;    /**< extra SL_DRAW_* (e.g. SL_DRAW_SMOOTH_2D, SL_DRAW_TEXT, SL_DRAW_GIVES_LIGHT) */
    sl_anchor anchor;       /**< explicit widescreen anchor; 0 = auto from bounds / stretch */
    uint32_t view_flags;    /**< SL_VIEW_2D, SL_VIEW_EDGES, SL_VIEW_OVER_SCENE, etc. */
    const char* debug_name; /**< optional debug label */
} sl_jsys_ex_state;

/** Cumulative stats for sl_jsys_ex. */
typedef struct sl_jsys_ex_stats {
    uint32_t struct_size SL_SIZE_INIT(sl_jsys_ex_stats); /**< in C: SL_SIZE(sl_jsys_ex_stats) */
    uint64_t draws_2d;                                   /**< total 2D draw calls recorded */
    uint64_t draws_3d;                                   /**< total 3D immediate draw calls recorded */
    uint64_t draws_particles;                            /**< total particle batch draws recorded */
    uint64_t draws_refused;                              /**< draw calls refused by core renderer */
} sl_jsys_ex_stats;

/** Creates an extended JSystem recorder. Game thread. */
SL_API sl_jsys_ex* sl_jsys_ex_create(const sl_jsys_ex_desc* desc);
/** Releases resources and destroys ex. Game thread. */
SL_API void sl_jsys_ex_destroy(sl_jsys_ex* ex);

/** Begins a new frame (resets per-frame view IDs and state). Game thread. */
SL_API void sl_jsys_ex_begin_frame(sl_jsys_ex* ex, sl_frame* frame);
/** Ends the current frame (advances material & texture caches). Game thread. */
SL_API void sl_jsys_ex_end_frame(sl_jsys_ex* ex);

/** Sets the current 2D viewport, scissor, and projection matrix (ortho or persp) for subsequent 2D draws. */
SL_API void sl_jsys_ex_set_2d_port(sl_jsys_ex* ex, const sl_viewport* viewport, const sl_rect* scissor,
                                   const float gx_projection[4][4], int orthographic);

/** Uploads/caches a GX texture from a decoded sl_bti_header + image/palette data. */
SL_API sl_texture sl_jsys_ex_texture_from_bti(sl_jsys_ex* ex, const sl_bti_header* header, const void* image_data,
                                              size_t image_bytes, const void* palette_data, size_t palette_bytes,
                                              sl_sampler_desc* out_sampler);

/** Draws a 2D primitive (SL_PRIMITIVE_TRIANGLES, SL_PRIMITIVE_TRIANGLE_STRIP, SL_PRIMITIVE_LINES, SL_PRIMITIVE_POINTS,
    or quads triangulated via indices) transformed by position into a 2D view. Game thread. */
SL_API sl_result sl_jsys_ex_draw_2d(sl_jsys_ex* ex, sl_frame* frame, const sl_mat34* position,
                                    const sl_jsys_ex_vertex* vertices, uint32_t vertex_count, const uint16_t* indices,
                                    uint32_t index_count, sl_primitive primitive, uint64_t mesh_id,
                                    const sl_jsys_ex_state* state);

/** Convenience: draws a single 2D quad (4 corners in clockwise or CCW fan order: 0-1-2, 0-2-3). Game thread. */
SL_API sl_result sl_jsys_ex_draw_2d_quad(sl_jsys_ex* ex, sl_frame* frame, const sl_mat34* position,
                                         const sl_jsys_ex_vertex corners[4], uint64_t mesh_id,
                                         const sl_jsys_ex_state* state);

/** Draws a 3D immediate-mode primitive (particles, stripes, rain, trails, cloth, map lines) into an existing 3D
    sl_view (or opens an SL_VIEW_OVER_SCENE view when view.id == 0 and camera is provided). Game thread. */
SL_API sl_result sl_jsys_ex_draw_3d(sl_jsys_ex* ex, sl_frame* frame, sl_view view, const sl_mat34* world_xform,
                                    uint64_t xform_id, const sl_jsys_ex_vertex* vertices, uint32_t vertex_count,
                                    const uint16_t* indices, uint32_t index_count, sl_primitive primitive,
                                    uint64_t mesh_id, const sl_jsys_ex_state* state);

/** Draws a JParticle billboard set using core's native sl_frame_particles into view (interpolated per particle ID). */
SL_API sl_result sl_jsys_ex_draw_particles(sl_jsys_ex* ex, sl_frame* frame, sl_view view, const sl_mat34* emitter_world,
                                           uint64_t emitter_id, const sl_particle* particles, uint32_t count,
                                           const sl_jsys_ex_state* state);

/** Copies stats into *out. Game thread. */
SL_API sl_result sl_jsys_ex_get_stats(const sl_jsys_ex* ex, sl_jsys_ex_stats* out);

SL_EXTERN_C_END

#endif
