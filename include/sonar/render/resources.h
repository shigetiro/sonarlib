// SPDX-License-Identifier: GPL-3.0-or-later
/* Meshes, materials and textures: made and released on the game thread, and drawn by the frames recorded while
   they live. Texture packs and texture names. Part of render.h. */
#ifndef SONAR_RENDER_RESOURCES_H
#define SONAR_RENDER_RESOURCES_H

#include <sonar/config.h>
#include <sonar/result.h>
#include <sonar/render/combiner.h>

SL_EXTERN_C_BEGIN

/* A mesh, a texture or a material. A zero handle is invalid; a released one is stale. A frame's own mesh
   (sl_frame_mesh) is valid in that frame only. */
typedef struct sl_mesh {
    uint32_t id;
} sl_mesh;

typedef struct sl_texture {
    uint32_t id;
} sl_texture;

typedef struct sl_material {
    uint32_t id;
} sl_material;

/* ---- Resources --------------------------------------------------------------------------------------------- */

/* What one vertex attribute means. COLOR and TEXCOORD are color 0 and texture coordinates 0; a combiner also reads
   color 1 and coordinates 1 to 7, and its coordinate generators the normal, binormal and tangent. */
typedef enum sl_vertex_semantic {
    SL_VERTEX_POSITION = 0,
    SL_VERTEX_NORMAL = 1,
    SL_VERTEX_COLOR = 2,
    SL_VERTEX_TEXCOORD = 3,
    SL_VERTEX_JOINTS = 4,  /* UINT8X4: x is the vertex's joint, an index into the draw's transforms */
    SL_VERTEX_WEIGHTS = 5, /* accepted and ignored */
    SL_VERTEX_COLOR1 = 6,
    SL_VERTEX_TEXCOORD1 = 7, /* to SL_VERTEX_TEXCOORD7, in order */
    SL_VERTEX_TEXCOORD2 = 8,
    SL_VERTEX_TEXCOORD3 = 9,
    SL_VERTEX_TEXCOORD4 = 10,
    SL_VERTEX_TEXCOORD5 = 11,
    SL_VERTEX_TEXCOORD6 = 12,
    SL_VERTEX_TEXCOORD7 = 13,
    SL_VERTEX_BINORMAL = 14,
    SL_VERTEX_TANGENT = 15
} sl_vertex_semantic;

typedef enum sl_vertex_format {
    SL_VERTEX_FLOAT1 = 0,
    SL_VERTEX_FLOAT2 = 1,
    SL_VERTEX_FLOAT3 = 2,
    SL_VERTEX_FLOAT4 = 3,
    SL_VERTEX_UNORM8X4 = 4,
    SL_VERTEX_UINT8X4 = 5,
    SL_VERTEX_SNORM16X2 = 6,
    SL_VERTEX_SNORM16X4 = 7
} sl_vertex_format;

/* Most attributes one mesh describes. */
#define SL_MESH_MAX_ATTRIBUTES 16

typedef struct sl_vertex_attribute {
    sl_vertex_semantic semantic;
    sl_vertex_format format;
    uint32_t offset; /* bytes into the vertex */
} sl_vertex_attribute;

typedef enum sl_index_format {
    SL_INDEX_NONE = 0, /* unindexed: ranges count vertices */
    SL_INDEX_U16 = 1,
    SL_INDEX_U32 = 2
} sl_index_format;

/* PARTICLES is a particle set's (sl_frame_particles) alone: its vertices are sl_particle records, one quad each. */
typedef enum sl_primitive {
    SL_PRIMITIVE_TRIANGLES = 0,
    SL_PRIMITIVE_LINES = 1,
    SL_PRIMITIVE_POINTS = 2,
    SL_PRIMITIVE_PARTICLES = 3
} sl_primitive;

/* A mesh's layout, sizes and data. The data pointers are read only during sl_mesh_create: the GPU sink copies the data
   to the device, and data left NULL is zero there. The GPU sink draws the position (FLOAT2 to FLOAT4 or SNORM16), the
   color (FLOAT3, FLOAT4 or UNORM8X4, else white) and the first texture coordinates (FLOAT2 or SNORM16X2, which needs a
   texture to show). A combiner also reads color 1 and texture coordinates 1 to 7, in the same formats; the GPU sink
   ignores the other attributes. Lines and points are one pixel of the main target wide, at any render scale. A triangle
   mesh may have joints (SL_VERTEX_JOINTS, UINT8X4 alone): each vertex is then drawn by the transform its joint names, x
   of the four, its position, normal, binormal and tangent taken to world space by it. Joints in another format, or on
   lines or points, make the desc invalid. Weights are ignored. */
typedef struct sl_mesh_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_mesh_desc); /* in C: SL_SIZE(sl_mesh_desc) */
    uint32_t vertex_count;
    uint32_t vertex_stride; /* bytes; at least the end of every attribute */
    const sl_vertex_attribute* attributes;
    uint32_t attribute_count; /* 1 to SL_MESH_MAX_ATTRIBUTES */
    uint32_t index_count;     /* 0 with SL_INDEX_NONE */
    sl_index_format index_format;
    sl_primitive primitive;
    const void* vertices; /* vertex_count * vertex_stride bytes, or NULL */
    const void* indices;  /* index_count indices, or NULL; when given, every index must be below vertex_count */
    const char* debug_name;
} sl_mesh_desc;

/* How a fragment's color c meets the target's d: OPAQUE replaces it, ALPHA gives c * c.a + d * (1 - c.a), ADD
   c * c.a + d, MULTIPLY c * d, and CUSTOM the material's blend_equation. */
typedef enum sl_blend {
    SL_BLEND_OPAQUE = 0,
    SL_BLEND_ALPHA = 1,
    SL_BLEND_ADD = 2,
    SL_BLEND_MULTIPLY = 3,
    SL_BLEND_CUSTOM = 4
} sl_blend;

/* What a blend equation scales the fragment's color (the source) or the target's (the destination) by: zero, one,
   either's color or alpha, or one less it. A color factor scales the alpha by its alpha. */
typedef enum sl_blend_factor {
    SL_BLEND_FACTOR_ZERO = 0,
    SL_BLEND_FACTOR_ONE = 1,
    SL_BLEND_FACTOR_SRC_COLOR = 2,
    SL_BLEND_FACTOR_INV_SRC_COLOR = 3,
    SL_BLEND_FACTOR_DST_COLOR = 4,
    SL_BLEND_FACTOR_INV_DST_COLOR = 5,
    SL_BLEND_FACTOR_SRC_ALPHA = 6,
    SL_BLEND_FACTOR_INV_SRC_ALPHA = 7,
    SL_BLEND_FACTOR_DST_ALPHA = 8,
    SL_BLEND_FACTOR_INV_DST_ALPHA = 9
} sl_blend_factor;

/* ADD gives source * src + destination * dst, SUBTRACT destination * dst - source * src, as GX subtracts; each is
   clamped to 0 to 1. */
typedef enum sl_blend_op { SL_BLEND_OP_ADD = 0, SL_BLEND_OP_SUBTRACT = 1 } sl_blend_op;

/* SL_BLEND_CUSTOM's equation, one for red, green and blue and one for alpha. */
typedef struct sl_blend_equation {
    uint8_t color_src, color_dst, color_op; /* sl_blend_factor, sl_blend_factor, sl_blend_op */
    uint8_t alpha_src, alpha_dst, alpha_op;
} sl_blend_equation;

/* Front faces wind counter-clockwise in clip space with y up. */
typedef enum sl_cull { SL_CULL_BACK = 0, SL_CULL_FRONT = 1, SL_CULL_NONE = 2 } sl_cull;

/* sl_material_desc.depth_compare: the depth test, which keeps a fragment whose depth is less than or equal to the
   target's for LEQUAL, and so on. SL_MATERIAL_NO_DEPTH_TEST keeps every fragment. Unlike sl_alpha_compare, which keeps
   GX's numbering, the usual test is 0, so a zeroed sl_material_desc tests depth as most draws do, and there is no
   ALWAYS: that is SL_MATERIAL_NO_DEPTH_TEST. */
typedef enum sl_depth_compare {
    SL_DEPTH_LEQUAL = 0,
    SL_DEPTH_LESS = 1,
    SL_DEPTH_EQUAL = 2,
    SL_DEPTH_GEQUAL = 3,
    SL_DEPTH_GREATER = 4,
    SL_DEPTH_NEQUAL = 5,
    SL_DEPTH_NEVER = 6
} sl_depth_compare;

/* sl_material_desc.flags. NO_DEPTH_TEST draws over what is drawn but still writes depth, unless NO_DEPTH_WRITE.
   NO_COLOR_WRITE leaves the target's red, green and blue, NO_ALPHA_WRITE its alpha; with both, a draw writes depth
   alone. */
#define SL_MATERIAL_NO_DEPTH_TEST 0x1u
#define SL_MATERIAL_NO_DEPTH_WRITE 0x2u
#define SL_MATERIAL_UNLIT 0x4u
#define SL_MATERIAL_NO_COLOR_WRITE 0x8u
#define SL_MATERIAL_NO_ALPHA_WRITE 0x10u

/* A material: blend, cull and depth state, and where the fragment's color comes from: the fixed function described at
   sl_draw_desc or, when combiner is not NULL, a classic material's combiner. */
typedef struct sl_material_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_material_desc); /* in C: SL_SIZE(sl_material_desc) */
    sl_blend blend;
    sl_cull cull;
    uint32_t flags; /* SL_MATERIAL_* */
    /* Fragments below this alpha are discarded, and on a multisampled target the edge it cuts is smoothed; 0: none. A
       combiner's alpha test is not smoothed. */
    float alpha_cutoff;
    const char* debug_name;
    const sl_combiner_desc* combiner; /* copied; NULL: the fixed function */
    sl_blend_equation blend_equation; /* SL_BLEND_CUSTOM's; ignored for the other blends */
    sl_depth_compare depth_compare;   /* ignored with SL_MATERIAL_NO_DEPTH_TEST */
    float depth_offset;               /* added to clip z times w: depth moves by it; 0: none */
} sl_material_desc;

/* How a texture's texels are stored. The values equal formats/gx's sl_gx_target 0 to 4, so its decoders' output
   goes here as it is. A device that cannot sample BC2, BC3 or BC7 draws a texture in them untextured, and logs
   it. */
typedef enum sl_texture_format {
    SL_TEXTURE_RGBA8 = 0,  /* R, G, B, A bytes */
    SL_TEXTURE_R8 = 1,     /* one byte, sampled in every channel, alpha included */
    SL_TEXTURE_RG8 = 2,    /* two bytes, sampled as r, r, r, g */
    SL_TEXTURE_RGB565 = 3, /* 16 bits, little-endian, red in the top 5 and blue in the bottom 5; alpha 1 */
    SL_TEXTURE_BC1 = 4,    /* rows of 4 x 4 blocks of 8 bytes each (BC1, also called DXT1) */
    SL_TEXTURE_BC2 = 5,    /* rows of 4 x 4 blocks of 16 bytes each (BC2, also called DXT3) */
    SL_TEXTURE_BC3 = 6,    /* rows of 4 x 4 blocks of 16 bytes each (BC3, also called DXT5) */
    SL_TEXTURE_BC7 = 7     /* rows of 4 x 4 blocks of 16 bytes each (BC7) */
} sl_texture_format;

/* sl_texture_desc.flags */
#define SL_TEXTURE_COPY_TARGET                                                                                         \
    0x1u /* copies write it (sl_frame_copy): RGBA8, one level; its data may be NULL, which                             \
            starts it at zero */

/* A 2D texture's size, format and texels. The data is read only during sl_texture_create: the GPU sink copies it
   to the device. It holds every level, the largest first, tightly packed: each level is half the one before in
   each side, rounded down to at least 1, and a BC level is whole blocks, so its rows and columns round up to a
   multiple of 4. */
typedef struct sl_texture_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_texture_desc); /* in C: SL_SIZE(sl_texture_desc) */
    uint32_t width, height; /* in texels, 1 to 16384 */
    sl_texture_format format;
    uint32_t mip_count; /* levels, at most down to 1 x 1; 0 or 1: one level */
    const void* data;   /* every level's texels */
    uint32_t flags;     /* SL_TEXTURE_* */
    const char* debug_name;
    /* The texture pack's entry that replaces it, as sl_texture_pack_find gave it; 0: none. Ignored for a copy target
       and for an entry of packs no longer in use. The texture is made from data at once and its replacement drawn
       in its place from a later frame (sonar.video.texture_packs, window.h), sampled with the replacement's own
       channels whatever the texture's format. */
    uint64_t pack;
} sl_texture_desc;

/* How a texture coordinate outside 0 to 1 maps into the texture. */
typedef enum sl_wrap { SL_WRAP_REPEAT = 0, SL_WRAP_CLAMP = 1, SL_WRAP_MIRROR = 2 } sl_wrap;

typedef enum sl_filter { SL_FILTER_LINEAR = 0, SL_FILTER_NEAREST = 1 } sl_filter;

/* How a draw samples a texture. A description, not an object: the GPU sink keeps one device sampler per distinct
   description. */
typedef struct sl_sampler_desc {
    sl_wrap wrap_u, wrap_v;
    sl_filter min_filter, mag_filter;
    sl_filter mip_filter;   /* between levels */
    float min_lod, max_lod; /* the levels sampled; 0 and 0: every level */
    float lod_bias;         /* added to the level the GPU picks */
} sl_sampler_desc;

/* Creates a mesh. The zero handle when the module is stopped, the desc is invalid (no attributes, an attribute
   past the stride, an index format without indices, or an index past the vertices) or max_meshes are alive.
   Game thread. */
SL_API sl_mesh sl_mesh_create(const sl_mesh_desc* desc);
/* Releases a mesh. Frames recorded after this call must not draw it. It is destroyed once no queued or presented
   frame can refer to it: later, never during the call. A stale or zero handle is ignored. Game thread. */
SL_API void sl_mesh_release(sl_mesh mesh);
/* Creates a material; the zero handle as for sl_mesh_create, and for a combiner whose stage count is outside 1 to
   SL_COMBINER_MAX_STAGES, whose stages, swap tables or generators hold a value outside its field's range, or whose
   comparisons have a bias or a scale, for a custom blend whose factor or op is unknown, and for a depth offset that
   is not finite. Game thread. */
SL_API sl_material sl_material_create(const sl_material_desc* desc);
/* Releases a material, as sl_mesh_release. Game thread. */
SL_API void sl_material_release(sl_material material);

/* Materials made at runtime: for a kit whose middleware builds its materials while it runs, from state it meets again
   and again. A cache makes one material per distinct description and releases one that nothing has found for 30 frames.
   Descriptions are the same when they draw the same as described: the debug name, the parts of the combiner past its
   counts, a custom equation without SL_BLEND_CUSTOM and a depth compare with SL_MATERIAL_NO_DEPTH_TEST are left out.
   Game thread, as materials are. */
typedef struct sl_material_cache sl_material_cache;

/* An empty cache, or NULL when out of memory. */
SL_API sl_material_cache* sl_material_cache_create(void);
/* Releases the materials it made: before the render module stops, whose materials they are. NULL is ignored. */
SL_API void sl_material_cache_destroy(sl_material_cache* cache);
/* The material for desc, made the first time the cache meets its description, with its debug name. The zero handle
   for a NULL desc or one sl_material_create refuses, which is not kept, so a later call tries again. */
SL_API sl_material sl_material_cache_get(sl_material_cache* cache, const sl_material_desc* desc);
/* Starts a new frame: materials nothing has found for 30 frames are released. Once per frame drawn. */
SL_API void sl_material_cache_advance(sl_material_cache* cache);

/* Creates a texture. The zero handle when the module is stopped, the desc is invalid (a side of 0 or above 16384,
   an unknown format or flag, more levels than the sides halve to, no data, or a copy target of another format or
   more than one level) or max_textures are alive. Game thread. */
SL_API sl_texture sl_texture_create(const sl_texture_desc* desc);
/* Releases a texture, as sl_mesh_release. Game thread. */
SL_API void sl_texture_release(sl_texture texture);

/* ---- Texture packs ----------------------------------------------------------------------------------------- */

/* The entry of the texture packs in use that replaces a texture: the first of count names, in order, a pack holds
   (Dolphin's names, which formats/gx's texture cache computes). 0 when no pack is in use, none holds any of the names,
   or names is NULL. Give it as sl_texture_desc.pack. Game thread. */
SL_API uint64_t sl_texture_pack_find(const char* const* names, uint32_t count);
/* Gives a texture made before the packs in use were the packs' entry that replaces it, as sl_texture_desc.pack
   gives one at a make: a texture cache looks up the textures it finds again after sl_texture_get_pack_generation
   changed. The texture keeps its handle, so frames and their hashes do not change, and its replacement is drawn in
   its place from a later frame. Ignored for a copy target, for a texture that has an entry of the packs in use
   already, and while no pack is in use; 0 or an entry of packs no longer in use gives none, and counts the texture
   as looked up (sl_render_stats). Game thread. */
SL_API void sl_texture_set_pack(sl_texture texture, uint64_t pack);
/* 0 while no texture pack is in use, otherwise a number that changes whenever the packs in use change. A texture
   cache reads it at a miss, computing names only when it is not 0, and when it changes looks up again the textures
   it made before (sl_texture_set_pack). One atomic read. Any thread. */
SL_API uint32_t sl_texture_get_pack_generation(void);

/* ---- Scene classes ------------------------------------------------------------------------------------------ */

/* Gives a texture its names for the scene's classes: count names as sl_texture_pack_find takes them, Dolphin's, which
   formats/gx's texture cache computes. The first is the one the overlay's Classes page and a goldens run's classes
   show, and the first that a rule file rules gives the texture its rule, which its draws then have from the next frame
   submitted. Ignored while classes are not wanted (sl_texture_get_names_generation is 0), for a released texture, and
   for a NULL names. Game thread. */
SL_API void sl_texture_set_names(sl_texture texture, const char* const* names, uint32_t count);
/* 0 while the scene's classes are not wanted, otherwise a number that changes when they start being wanted and when
   their rule files finish loading. A texture cache reads it at a miss, computing names only when it is not 0, and
   when it changes names again the textures it made before (sl_texture_set_names). One atomic read. Any thread. */
SL_API uint32_t sl_texture_get_names_generation(void);

SL_EXTERN_C_END

#endif
