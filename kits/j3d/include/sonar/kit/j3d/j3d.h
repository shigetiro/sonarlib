// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   JSystem J3D kit (sonar::kit_j3d): retained 3D model, shape, material, texture, lighting, fog, and EFB copy
   rendering for JSystem J3D games (Twilight Princess, Wind Waker, Super Mario Sunshine, etc.) directly on
   sonarlib's core renderer, with zero GX calls and zero TEV interpretation.

   - Shapes (J3DShape + J3DShapeDraw display lists + J3DShapeMtx matrix groups) compile once through formats/gx's
     stateless display-list decoder into cached sl_mesh handles with per-vertex joint indices (local 0..9 slots per
     matrix group), normals, optional NBT binormals/tangents, vertex colors, and up to 8 texcoord sets.
   - Materials (J3DMaterial blocks) lower directly into classic sl_combiner_desc + sl_material_desc cached via
     sl_material_cache, always setting SL_MATERIAL_INDIRECT_STATED so sonarlib's water shading, reflections, ray-traced
     shadows, bounce lighting, ambient occlusion, and bloom operate accurately on J3D scenes.
   - Textures (ResTIMG / BTI) upload once via formats/gx's sl_gx_texture_cache (automatically supporting Dolphin HD
     texture packs and scene class rules) or resolve live EFB copy targets recorded via sl_j3d_copy_efb.
   - Eye-space matrices produced by J3DMtxBuffer convert cleanly to world-space via the view's inverse matrix so
     camera interpolation, shadow maps/rays, reflections, and bounce probes operate in true world space.

   Game thread, as sonarlib's render module. Registers itself with <sonar/kit.h> as "j3d". */
#ifndef SONAR_KIT_J3D_J3D_H
#define SONAR_KIT_J3D_J3D_H

#include <sonar/config.h>
#include <sonar/fmt/gx/display_list.h>
#include <sonar/fmt/gx/fog.h>
#include <sonar/fmt/gx/material.h>
#include <sonar/fmt/gx/texture.h>
#include <sonar/fmt/rarc/bti.h>
#include <sonar/render.h>
#include <sonar/result.h>

#include <stddef.h>
#include <stdint.h>

SL_EXTERN_C_BEGIN

/** Opaque J3D kit instance. Created by sl_j3d_create, destroyed by sl_j3d_destroy. */
typedef struct sl_j3d sl_j3d;

/** Maximum matrix slots per J3DShapeMtx group (matches GX's 10 PNMTX slots). */
#define SL_J3D_MAX_GROUP_MATRICES 10u
/** Sentinel in use_mtx_indices meaning "keep the matrix index inherited from the previous group" (0xFFFF). */
#define SL_J3D_MTX_KEEP 0xFFFFu

/** Creation descriptor for sl_j3d_create. */
typedef struct sl_j3d_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_j3d_desc); /**< in C: SL_SIZE(sl_j3d_desc) */
    uint32_t frame_width;                           /**< logical frame width in pixels (e.g. 608 or 640) */
    uint32_t frame_height;                          /**< logical frame height in pixels (e.g. 448 or 480) */
    sl_combiner_output output;                      /**< EFB output precision; 0 is SL_COMBINER_OUTPUT_RGBA8 */
    int32_t register_kit;                           /**< nonzero: register "j3d" with sl_kit_register; 0: skip */
} sl_j3d_desc;

/** View / camera state passed to sl_j3d_set_view. */
typedef struct sl_j3d_view_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_j3d_view_desc); /**< in C: SL_SIZE(sl_j3d_view_desc) */
    sl_mat34 view_mtx;                                   /**< world -> eye (j3dSys.mViewMtx) */
    float gx_projection[4][4];                           /**< GXSetProjection matrix */
    int32_t orthographic;                                /**< 0: GX_PERSPECTIVE, nonzero: GX_ORTHOGRAPHIC */
    sl_viewport viewport;                                /**< logical pixels; 0 width/height = full frame */
    sl_rect scissor;                                     /**< logical pixels; 0 width = full frame */
    uint32_t view_flags;                                 /**< SL_VIEW_* (e.g. SL_VIEW_CLEAR_*, SL_VIEW_SHADOW_MAP) */
    sl_vec4 clear_color;                                 /**< RGBA 0..1 when SL_VIEW_CLEAR_COLOR set */
    float clear_depth;                                   /**< 0..1 (typically 1.0f) when SL_VIEW_CLEAR_DEPTH set */
    sl_anchor anchor;                                    /**< SL_ANCHOR_STRETCH for 3D scene; 0 uses default */
    uint32_t tag;                                        /**< sl_view_ids tag (e.g. 0 scene, 1 shadow, 2 sky) */
    int32_t snap_camera;                                 /**< nonzero: snap camera interpolation this frame */
} sl_j3d_view_desc;

/** One GX light slot (0..7) set via sl_j3d_set_light. */
typedef struct sl_j3d_light {
    float position[3];   /**< position in eye space (if eye_space != 0) or world space */
    float direction[3];  /**< direction in eye space (if eye_space != 0) or world space */
    uint8_t color[4];    /**< RGBA8 */
    float angle_attn[3]; /**< a0, a1, a2 (from sl_gx_light_spot) */
    float dist_attn[3];  /**< k0, k1, k2 (from sl_gx_light_distance) */
    int32_t eye_space;   /**< nonzero: position/direction are in eye space (GX default); 0: world space */
    int32_t enabled;     /**< nonzero: active light */
} sl_j3d_light;

/** Fog parameters set via sl_j3d_set_fog or per-material. */
typedef struct sl_j3d_fog {
    uint8_t type;             /**< GXFogType (sl_gx_fog_type); 0 = SL_GX_FOG_NONE */
    uint8_t color[4];         /**< RGBA8 (RGB used) */
    float start_z;            /**< eye-space depth where fog begins */
    float end_z;              /**< eye-space depth where fog reaches full density */
    float near_z;             /**< camera near clip plane */
    float far_z;              /**< camera far clip plane */
    int32_t range_enable;     /**< nonzero: apply range adjustment table */
    uint16_t range_center;    /**< horizontal center pixel for range adjustment */
    uint16_t range_table[10]; /**< 10-entry GX fog range adjustment table */
} sl_j3d_fog;

/** One J3DShapeMtx / J3DShapeDraw matrix group inside a J3DShape. */
typedef struct sl_j3d_mtx_group {
    const void* dl_bytes; /**< GX display list bytes (big-endian commands/indices) */
    size_t dl_size;       /**< display list byte size */
    uint16_t
        use_mtx_indices[SL_J3D_MAX_GROUP_MATRICES]; /**< slot 0..9 -> model draw-matrix index, or SL_J3D_MTX_KEEP */
    uint32_t use_mtx_count;                         /**< valid entries in use_mtx_indices (1..10) */
} sl_j3d_mtx_group;

/** @name sl_j3d_shape_desc.flags */
/** @{ */
/** Vertex arrays (POS, NRM, CLR, TEX) are already in host little-endian order instead of GC big-endian bytes. */
#define SL_J3D_SHAPE_HOST_ENDIAN_ARRAYS 0x1u
/** Shape vertices mutate dynamically on the CPU (e.g. J3DDeformer); re-hash or rebuild on update. */
#define SL_J3D_SHAPE_DYNAMIC 0x2u
/** @} */

/** Description of a J3DShape to compile once into cached sonarlib meshes. */
typedef struct sl_j3d_shape_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_j3d_shape_desc); /**< in C: SL_SIZE(sl_j3d_shape_desc) */
    uint64_t shape_key;                                   /**< unique key (e.g. (uintptr_t)J3DShape*) */
    sl_gx_vertex_state vtx_state;                         /**< VCD/VAT/strides; array_base overwritten by kit */
    /** Host pointers to the 12 GX vertex arrays: 0=POS, 1=NRM/NBT, 2=CLR0, 3=CLR1, 4..11=TEX0..TEX7. */
    const void* arrays[12];
    size_t array_sizes[12];         /**< byte sizes of each non-NULL array */
    const sl_j3d_mtx_group* groups; /**< matrix groups (mShapeMtx / mShapeDraw) */
    uint32_t group_count;           /**< number of groups (>= 1) */
    uint32_t flags;                 /**< SL_J3D_SHAPE_* */
    const char* debug_name;         /**< optional debug label */
} sl_j3d_shape_desc;

/** Material state extracted from a J3DMaterial (or J3DMaterial's blocks). */
typedef struct sl_j3d_material_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_j3d_material_desc); /**< in C: SL_SIZE(sl_j3d_material_desc) */
    /* TEV stages & swap tables */
    uint8_t stage_count;                              /**< 1..16 */
    sl_combiner_stage stages[SL_COMBINER_MAX_STAGES]; /**< active TEV combiner stages */
    uint8_t swap[4][4];                               /**< 4 TEV channel swap tables (RGBA indices) */
    /* Indirect texture stages & matrices */
    uint8_t ind_stage_count;                                    /**< 0..4 */
    sl_combiner_indirect ind_stages[SL_COMBINER_MAX_INDIRECTS]; /**< indirect texture stages */
    int16_t ind_matrix[3][2][3];                                /**< 3 indirect 2x3 offset matrices */
    int8_t ind_scale_exp[3];                                    /**< power-of-two scale exponents for ind_matrix */
    /* TexCoordGens & texture matrices */
    uint8_t texgen_count;                                /**< 0..8 */
    sl_combiner_texgen texgens[SL_COMBINER_MAX_TEXGENS]; /**< texture coordinate generators */
    sl_mat34 tex_mtx[SL_COMBINER_MAX_TEXGENS];           /**< generator n's texture matrix (identity if bit n unset) */
    sl_mat34 post_tex_mtx[SL_COMBINER_MAX_TEXGENS];      /**< generator n's post-transform matrix */
    uint8_t tex_mtx_mask;                                /**< bit n: tex_mtx[n] is non-identity */
    uint8_t post_tex_mtx_mask;                           /**< bit n: post_tex_mtx[n] is non-identity */
    /* Lighting channels & registers */
    uint8_t channel_count;                                        /**< 0..2 */
    sl_combiner_lighting lighting[SL_COMBINER_LIGHTING_CHANNELS]; /**< GX color/alpha channel configs */
    uint8_t ambient[2][4];                                        /**< RGBA8 channel ambient colors */
    uint8_t material[2][4];                                       /**< RGBA8 channel material colors */
    int16_t tev_reg[4][4];                                        /**< PREV, REG0..REG2 */
    int16_t tev_konst[4][4];                                      /**< K0..K3 */
    /* Pixel engine state */
    uint8_t cull;             /**< sl_gx_cull (0 none, 1 front, 2 back, 3 all) */
    uint8_t alpha_comp[2];    /**< sl_alpha_compare */
    uint8_t alpha_ref[2];     /**< 8-bit alpha test reference values */
    uint8_t alpha_op;         /**< sl_alpha_op */
    uint8_t blend_mode;       /**< sl_gx_blend_mode */
    uint8_t blend_src;        /**< sl_gx_blend_factor */
    uint8_t blend_dst;        /**< sl_gx_blend_factor */
    uint8_t logic_op;         /**< sl_gx_logic_op */
    uint8_t z_enable;         /**< nonzero: enable depth test */
    uint8_t z_func;           /**< sl_gx_compare */
    uint8_t z_write;          /**< nonzero: write depth buffer */
    uint8_t z_comp_loc;       /**< 1: early depth (before tex) */
    uint8_t color_update;     /**< 1: write RGB */
    uint8_t alpha_update;     /**< 1: write A */
    uint8_t dither;           /**< nonzero: enable framebuffer dithering */
    uint8_t dst_alpha_enable; /**< nonzero: write constant dst_alpha */
    uint8_t dst_alpha;        /**< constant destination alpha value */
    uint8_t use_fog;          /**< 1: apply active/material fog */
    sl_j3d_fog fog;           /**< material-specific fog if fog.type != 0; otherwise active view fog */
    /* Textures bound in slots 0..7 */
    sl_texture_binding textures[SL_DRAW_MAX_TEXTURES]; /**< bound texture handles and samplers */
    uint16_t tex_sizes[SL_DRAW_MAX_TEXTURES][2];       /**< width, height for texcoord_size */
    uint32_t texture_count;                            /**< number of valid entries in textures */
    /* Classification & debug */
    sl_draw_class draw_class; /**< scene draw classification hint */
    uint32_t draw_flags;      /**< extra SL_DRAW_* (e.g. SL_DRAW_ORDER_INDEPENDENT, SL_DRAW_GIVES_LIGHT) */
    const char* debug_name;   /**< optional debug label */
} sl_j3d_material_desc;

/** @name sl_j3d_draw_desc.flags */
/** @{ */
/** Draw matrices are in eye space (J3DMtxBuffer's default: V * M); kit premultiplies by V^-1 to recover world M. */
#define SL_J3D_DRAW_EYE_SPACE_MTX 0x1u
/** Snap all transforms of this draw (no motion interpolation this frame). */
#define SL_J3D_DRAW_SNAP 0x2u
/** @} */

/** Draw call for one J3DShape with a material and pose matrix array. */
typedef struct sl_j3d_draw_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_j3d_draw_desc); /**< in C: SL_SIZE(sl_j3d_draw_desc) */
    uint64_t shape_key;                                  /**< previously compiled shape key */
    uint64_t owner_id;                                   /**< model/actor owner for SL_ID interpolation */
    uint32_t ordinal_base;                               /**< base ordinal offset within owner_id */
    const sl_j3d_material_desc* material;                /**< material & textures */
    const sl_mat34* draw_matrices;                       /**< model's J3DMtxBuffer draw matrices */
    uint32_t draw_matrix_count;                          /**< entries in draw_matrices */
    const sl_mat34* normal_matrices; /**< optional per-matrix normal 3x3 (upper-left); NULL = auto */
    uint32_t flags;                  /**< SL_J3D_DRAW_* */
    uint32_t light_mask_override;    /**< 0: use material's lights; nonzero: override mask */
    sl_anchor anchor;                /**< 0: default */
} sl_j3d_draw_desc;

/** EFB-to-texture copy request keyed by the game's destination texture pointer. */
typedef struct sl_j3d_efb_copy_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_j3d_efb_copy_desc); /**< in C: SL_SIZE(sl_j3d_efb_copy_desc) */
    sl_rect source;                                          /**< source rectangle in logical EFB pixels */
    uint32_t width;                                          /**< destination texture width */
    uint32_t height;                                         /**< destination texture height */
    sl_copy_format format;                                   /**< GX copy format */
    uint32_t flags;                                          /**< SL_COPY_FLAG_* */
    uint8_t filter[3];                                       /**< vertical copy filter weights */
    float gamma;                                             /**< copy gamma adjustment */
    sl_vec4 clear_color;                                     /**< RGBA clear color when clear flag is set */
    float clear_depth;                                       /**< depth clear value when clear flag is set */
} sl_j3d_efb_copy_desc;

/** Cumulative statistics for diagnostics and testing. */
typedef struct sl_j3d_stats {
    uint32_t struct_size SL_SIZE_INIT(sl_j3d_stats); /**< in C: SL_SIZE(sl_j3d_stats) */
    uint64_t shapes_compiled;                        /**< total shapes compiled into meshes */
    uint64_t shapes_cached;                          /**< currently cached compiled shapes */
    uint64_t draws;                                  /**< total draw calls submitted */
    uint64_t draws_skipped;                          /**< draw calls skipped (empty or culled) */
    uint64_t draws_refused;                          /**< draw calls refused by core renderer */
    uint64_t views_opened;                           /**< total 3D views opened */
    uint64_t efb_copies;                             /**< total EFB copy operations recorded */
} sl_j3d_stats;

/** Creates a J3D kit instance (and optionally registers "j3d" with sl_kit_register). Game thread. */
SL_API sl_j3d* sl_j3d_create(const sl_j3d_desc* desc);
/** Releases all cached meshes, copy targets, materials, and textures, and frees j3d. Game thread. */
SL_API void sl_j3d_destroy(sl_j3d* j3d);

/** Begins a new frame on j3d (resets per-frame view/light state). Game thread. */
SL_API void sl_j3d_begin_frame(sl_j3d* j3d, sl_frame* frame);
/** Ends the current frame on j3d (advances material and texture caches). Game thread. */
SL_API void sl_j3d_end_frame(sl_j3d* j3d);

/** Opens or updates the active 3D view on frame and returns its sl_view handle. Game thread. */
SL_API sl_view sl_j3d_set_view(sl_j3d* j3d, sl_frame* frame, const sl_j3d_view_desc* view);
/** Returns the active sl_view handle for the current frame (zero if none opened yet). Game thread. */
SL_API sl_view sl_j3d_current_view(const sl_j3d* j3d);

/** Sets GX light slot [0..7] for subsequent draws in the current frame. Game thread. */
SL_API sl_result sl_j3d_set_light(sl_j3d* j3d, uint32_t slot, const sl_j3d_light* light);
/** Sets the default scene fog for subsequent draws whose material enables fog. Game thread. */
SL_API void sl_j3d_set_fog(sl_j3d* j3d, const sl_j3d_fog* fog);

/** Uploads/caches a texture from a decoded sl_bti_header + raw image/palette bytes, or resolves a live EFB copy
    target if target_key matches a prior sl_j3d_copy_efb call. Game thread. */
SL_API sl_texture sl_j3d_texture_from_bti(sl_j3d* j3d, const sl_bti_header* header, const void* image_data,
                                          size_t image_bytes, const void* palette_data, size_t palette_bytes,
                                          uint64_t copy_target_key, sl_sampler_desc* out_sampler);

/** Looks up a live EFB copy target previously created for target_key, or zero handle if none. Game thread. */
SL_API sl_texture sl_j3d_find_copy_texture(const sl_j3d* j3d, uint64_t target_key);

/** Records an EFB copy into a cached SL_TEXTURE_COPY_TARGET associated with target_key. Game thread. */
SL_API sl_result sl_j3d_copy_efb(sl_j3d* j3d, sl_frame* frame, uint64_t target_key, const sl_j3d_efb_copy_desc* desc);

/** Compiles a J3DShape's display-list groups into cached sl_mesh handles (no-op if already cached unless
    SL_J3D_SHAPE_DYNAMIC is set). Game thread. */
SL_API sl_result sl_j3d_compile_shape(sl_j3d* j3d, const sl_j3d_shape_desc* desc);
/** Returns nonzero if shape_key is currently compiled and cached. Game thread. */
SL_API int sl_j3d_has_shape(const sl_j3d* j3d, uint64_t shape_key);
/** Releases cached meshes for shape_key (e.g. when a J3DModelData is freed). Game thread. */
SL_API void sl_j3d_release_shape(sl_j3d* j3d, uint64_t shape_key);

/** Records draws for a compiled shape with the given material and pose matrices into the active view. Game thread. */
SL_API sl_result sl_j3d_draw_shape(sl_j3d* j3d, sl_frame* frame, const sl_j3d_draw_desc* desc);

/** Copies cumulative stats into *out. Game thread. */
SL_API sl_result sl_j3d_get_stats(const sl_j3d* j3d, sl_j3d_stats* out);

SL_EXTERN_C_END

#endif
