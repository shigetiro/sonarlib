// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Meshes, materials and textures: made and released on the game thread, and drawn by the frames recorded while
   they live. Texture packs and texture names. Part of render.h. */
#ifndef SONAR_RENDER_RESOURCES_H
#define SONAR_RENDER_RESOURCES_H

#include <sonar/config.h>
#include <sonar/result.h>
#include <sonar/render/combiner.h>

SL_EXTERN_C_BEGIN

/** A mesh: vertices, their layout and indices, made by sl_mesh_create and freed by sl_mesh_release. A zero id is no
    mesh; a released one is stale. A frame's own mesh (sl_frame_mesh) is valid in that frame only. */
typedef struct sl_mesh {
    uint32_t id; /**< the mesh's number; 0: none */
} sl_mesh;

/** A texture, made by sl_texture_create and freed by sl_texture_release. A zero id is no texture; a released one is
    stale. */
typedef struct sl_texture {
    uint32_t id; /**< the texture's number; 0: none */
} sl_texture;

/** A material, made by sl_material_create or a material cache (sl_material_cache_get) and freed by
    sl_material_release or the cache. A zero id is no material; a released one is stale. */
typedef struct sl_material {
    uint32_t id; /**< the material's number; 0: none */
} sl_material;

/* ---- Resources --------------------------------------------------------------------------------------------- */

/** What one vertex attribute means. COLOR and TEXCOORD are color 0 and texture coordinates 0; a combiner also reads
    color 1 and coordinates 1 to 7, and its coordinate generators the normal, binormal and tangent. */
typedef enum sl_vertex_semantic {
    SL_VERTEX_POSITION = 0,   /**< the position */
    SL_VERTEX_NORMAL = 1,     /**< the normal, which lighting and coordinate generators read */
    SL_VERTEX_COLOR = 2,      /**< color 0 */
    SL_VERTEX_TEXCOORD = 3,   /**< texture coordinates 0 */
    SL_VERTEX_JOINTS = 4,     /**< UINT8X4: four indices into the draw's transforms; x alone without weights */
    SL_VERTEX_WEIGHTS = 5,    /**< FLOAT1 to FLOAT4 or UNORM8X4: the joints' weights; needs joints */
    SL_VERTEX_COLOR1 = 6,     /**< color 1 */
    SL_VERTEX_TEXCOORD1 = 7,  /**< texture coordinates 1 */
    SL_VERTEX_TEXCOORD2 = 8,  /**< texture coordinates 2 */
    SL_VERTEX_TEXCOORD3 = 9,  /**< texture coordinates 3 */
    SL_VERTEX_TEXCOORD4 = 10, /**< texture coordinates 4 */
    SL_VERTEX_TEXCOORD5 = 11, /**< texture coordinates 5 */
    SL_VERTEX_TEXCOORD6 = 12, /**< texture coordinates 6 */
    SL_VERTEX_TEXCOORD7 = 13, /**< texture coordinates 7 */
    SL_VERTEX_BINORMAL = 14,  /**< the binormal, which coordinate generators read */
    SL_VERTEX_TANGENT = 15    /**< the tangent, which coordinate generators read */
} sl_vertex_semantic;

/** How one vertex attribute is stored, in the host's byte order. */
typedef enum sl_vertex_format {
    SL_VERTEX_FLOAT1 = 0,    /**< one 32-bit float */
    SL_VERTEX_FLOAT2 = 1,    /**< two 32-bit floats */
    SL_VERTEX_FLOAT3 = 2,    /**< three 32-bit floats */
    SL_VERTEX_FLOAT4 = 3,    /**< four 32-bit floats */
    SL_VERTEX_UNORM8X4 = 4,  /**< four bytes, each read as 0 to 1 */
    SL_VERTEX_UINT8X4 = 5,   /**< four bytes, each read as a whole number, as joints are */
    SL_VERTEX_SNORM16X2 = 6, /**< two signed 16-bit integers, each read as -1 to 1 */
    SL_VERTEX_SNORM16X4 = 7  /**< four signed 16-bit integers, each read as -1 to 1 */
} sl_vertex_format;

/** Most attributes one mesh describes. */
#define SL_MESH_MAX_ATTRIBUTES 16

/** One vertex attribute of a mesh: what it means, how it is stored and where in the vertex. */
typedef struct sl_vertex_attribute {
    sl_vertex_semantic semantic; /**< what it means */
    sl_vertex_format format;     /**< how it is stored */
    uint32_t offset;             /**< bytes into the vertex */
} sl_vertex_attribute;

/** How a mesh's indices are stored, in the host's byte order. */
typedef enum sl_index_format {
    SL_INDEX_NONE = 0, /**< unindexed: ranges count vertices */
    SL_INDEX_U16 = 1,  /**< 16-bit unsigned indices */
    SL_INDEX_U32 = 2   /**< 32-bit unsigned indices */
} sl_index_format;

/** What a mesh's vertices draw, taken in the order its indices or, unindexed, its vertices give them. PARTICLES is a
    particle set's (sl_frame_particles) alone: its vertices are sl_particle records, one quad each. */
typedef enum sl_primitive {
    SL_PRIMITIVE_TRIANGLES = 0,     /**< a triangle from each three vertices */
    SL_PRIMITIVE_LINES = 1,         /**< a line from each two vertices, one pixel of the main target wide */
    SL_PRIMITIVE_POINTS = 2,        /**< a point of one pixel of the main target from each vertex */
    SL_PRIMITIVE_PARTICLES = 3,     /**< a quad from each sl_particle record; sl_mesh_create refuses it */
    SL_PRIMITIVE_TRIANGLE_STRIP = 4 /**< a connected triangle strip (native hardware primitive on DC/GC/PSP/3DS) */
} sl_primitive;

/** One term of a mesh's vertex (sl_mesh_desc::terms): what one joint makes of it, times a weight. */
typedef struct sl_mesh_term {
    uint32_t joint;    /**< the draw's transform it is taken by, below 256, as SL_VERTEX_JOINTS' are */
    float weight;      /**< its share, of any sign and not normalized; 0 adds nothing */
    float position[3]; /**< the point the joint's transform takes */
    float normal[3];   /**< the vector the joint's normal matrix takes */
} sl_mesh_term;

/** A mesh's layout, sizes and data. The data pointers are read only during sl_mesh_create: the GPU sink copies the data
    to the device, and data left NULL is zero there. The GPU sink draws the position (FLOAT2 to FLOAT4 or SNORM16), the
    color (FLOAT3, FLOAT4 or UNORM8X4, else white) and the first texture coordinates (FLOAT2 or SNORM16X2, which needs a
    texture to show). A combiner also reads color 1 and texture coordinates 1 to 7, in the same formats; the GPU sink
    ignores the other attributes. Lines and points are one pixel of the main target wide, at any render scale. A
    triangle mesh may have joints (SL_VERTEX_JOINTS, UINT8X4 alone): each vertex is then drawn by the transform its
    joint names, x of the four, its position, normal, binormal and tangent taken to world space by it. With weights
    too (SL_VERTEX_WEIGHTS, FLOAT1 to FLOAT4 or UNORM8X4, a weight the format lacks 0), each vertex is the sum, joint
    x to w in order, of its weight times its position, normal, binormal and tangent taken by that joint's transform:
    weights as given, of any sign and not normalized, a joint of weight 0 adding nothing. Joints in another format, or
    on lines or points, and weights in another format or without joints, make the desc invalid. A triangle mesh
    without joints or weights may have terms instead (term_starts not NULL): each vertex is then the sum, its terms in
    order from 0, of each term's weight times its position taken by its joint's transform, and of its normal taken by
    that joint's normal matrix, in place of the mesh's position and normal; and its binormal and tangent are the sum
    of each term's weight times them taken by its joint's normal matrix. A vertex without terms is at the origin of
    world space, and a mesh with terms is never given made normals (SL_LIGHTING_MADE_NORMALS). Terms let each joint
    take its own position and normal, and a vertex sum any number of joints.

    A mesh may have morph targets: per target, a position delta for each vertex, or for each term of a mesh with terms,
    and, optionally, a normal delta. A draw of it (sl_draw_desc.morph_weights, sl_instance_desc.morph_weights) gives
    each target a weight, and each vertex, or term, is then drawn from its position plus the sum, target by target, of
    its weight times its delta, and so its normal, before its joints take it to world space. With
    SL_MESH_MORPH_NORMALIZE, a normal so summed whose length is not 0 is scaled to length 1 where a target of nonzero
    weight has a nonzero normal delta for its vertex or term; any other keeps its normal as given. Without terms, morph
    targets need a FLOAT3 position at an offset and a stride that are multiples of 4, triangles, lines or points, and,
    with normal deltas, a FLOAT3 normal at a multiple of 4: else the desc is invalid. A frame mesh (sl_frame_mesh) has
    none. A renderer without SL_RENDER_FEATURE_MORPH draws a mesh's vertices and terms as given, whatever the
    weights. */
typedef struct sl_mesh_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_mesh_desc); /**< in C: SL_SIZE(sl_mesh_desc) */
    uint32_t vertex_count;                           /**< at least 1 */
    uint32_t vertex_stride;                          /**< bytes; at least the end of every attribute */
    const sl_vertex_attribute* attributes;           /**< attribute_count attributes */
    uint32_t attribute_count;                        /**< 1 to SL_MESH_MAX_ATTRIBUTES */
    uint32_t index_count;                            /**< 0 with SL_INDEX_NONE, else at least 1 */
    sl_index_format index_format;                    /**< how indices are stored, or none */
    sl_primitive primitive;                          /**< what the vertices draw: not SL_PRIMITIVE_PARTICLES */
    const void* vertices;                            /**< vertex_count * vertex_stride bytes, or NULL */
    const void* indices;    /**< index_count indices, or NULL; when given, each below vertex_count */
    const char* debug_name; /**< a name for debugging, copied: its first 31 bytes at most; NULL: none */
    /** NULL: no terms. Else vertex_count + 1 entries, from 0, none less than the one before it, the last term_count:
        vertex v's terms are term_starts[v] to term_starts[v + 1] - 1. Read during sl_mesh_create alone. */
    const uint32_t* term_starts;
    const sl_mesh_term* terms; /**< term_count terms, or NULL with none; read during sl_mesh_create alone */
    uint32_t term_count;       /**< 0 without term_starts */
    /** Each target's position deltas, target by target: morph_target_count * vertex_count deltas of 3 floats, or
        morph_target_count * term_count with terms, each finite, added to the vertex's or term's position by the
        target's weight; NULL only with no targets. Copied. A desc of the size before this field has no targets. */
    const float* morph_positions;
    /** The same for the normal, or NULL: the normal is not morphed. Copied. */
    const float* morph_normals;
    uint32_t morph_target_count; /**< 0 to SL_MESH_MAX_MORPH_TARGETS */
    uint32_t morph_flags;        /**< SL_MESH_MORPH_*; 0 with no targets */
} sl_mesh_desc;

/** Most morph targets one mesh has, and so most weights a draw gives. */
#define SL_MESH_MAX_MORPH_TARGETS 64

/** sl_mesh_desc.morph_flags: a normal that a target of nonzero weight moves, whose length is not 0, is scaled to
    length 1. */
#define SL_MESH_MORPH_NORMALIZE 0x1u

/** How a fragment's color c meets the target's d: OPAQUE replaces it, ALPHA gives c * c.a + d * (1 - c.a), ADD
    c * c.a + d, MULTIPLY c * d, and CUSTOM the material's blend_equation. */
typedef enum sl_blend {
    SL_BLEND_OPAQUE = 0,   /**< c, replacing d */
    SL_BLEND_ALPHA = 1,    /**< c * c.a + d * (1 - c.a) */
    SL_BLEND_ADD = 2,      /**< c * c.a + d */
    SL_BLEND_MULTIPLY = 3, /**< c * d */
    SL_BLEND_CUSTOM = 4    /**< the material's blend_equation */
} sl_blend;

/** What a blend equation scales the fragment's color (the source) or the target's (the destination) by: zero, one,
    either's color or alpha, or one less it. A color factor scales the alpha by its alpha. */
typedef enum sl_blend_factor {
    SL_BLEND_FACTOR_ZERO = 0,          /**< 0 */
    SL_BLEND_FACTOR_ONE = 1,           /**< 1 */
    SL_BLEND_FACTOR_SRC_COLOR = 2,     /**< the fragment's color */
    SL_BLEND_FACTOR_INV_SRC_COLOR = 3, /**< 1 less the fragment's color */
    SL_BLEND_FACTOR_DST_COLOR = 4,     /**< the target's color */
    SL_BLEND_FACTOR_INV_DST_COLOR = 5, /**< 1 less the target's color */
    SL_BLEND_FACTOR_SRC_ALPHA = 6,     /**< the fragment's alpha */
    SL_BLEND_FACTOR_INV_SRC_ALPHA = 7, /**< 1 less the fragment's alpha */
    SL_BLEND_FACTOR_DST_ALPHA = 8,     /**< the target's alpha */
    SL_BLEND_FACTOR_INV_DST_ALPHA = 9  /**< 1 less the target's alpha */
} sl_blend_factor;

/** How a blend equation joins its scaled colors. ADD gives source * src + destination * dst, SUBTRACT
    destination * dst - source * src, as GX subtracts; each is clamped to 0 to 1. */
typedef enum sl_blend_op { SL_BLEND_OP_ADD = 0, /**< adds */ SL_BLEND_OP_SUBTRACT = 1 /**< subtracts */ } sl_blend_op;

/** SL_BLEND_CUSTOM's equation, one for red, green and blue and one for alpha. */
typedef struct sl_blend_equation {
    /** @name Red, green and blue */
    /** @{ */
    /** Red, green and blue's equation: color_src scales the source and color_dst the destination, each an
        sl_blend_factor, and color_op, an sl_blend_op, joins them. */
    uint8_t color_src, color_dst, color_op;
    /** @} */
    /** @name Alpha */
    /** @{ */
    /** Alpha's equation, as color's: alpha_src and alpha_dst are sl_blend_factor values, alpha_op an sl_blend_op. */
    uint8_t alpha_src, alpha_dst, alpha_op;
    /** @} */
} sl_blend_equation;

/** Which faces a material leaves undrawn. Front faces wind counter-clockwise in clip space with y up. */
typedef enum sl_cull {
    SL_CULL_BACK = 0,  /**< back faces */
    SL_CULL_FRONT = 1, /**< front faces */
    SL_CULL_NONE = 2   /**< none: both sides are drawn */
} sl_cull;

/** sl_material_desc.depth_compare: the depth test, which keeps a fragment whose depth is less than or equal to the
    target's for LEQUAL, and so on. SL_MATERIAL_NO_DEPTH_TEST keeps every fragment. Unlike sl_alpha_compare, which keeps
    GX's numbering, the usual test is 0, so a zeroed sl_material_desc tests depth as most draws do, and there is no
    ALWAYS: that is SL_MATERIAL_NO_DEPTH_TEST. */
typedef enum sl_depth_compare {
    SL_DEPTH_LEQUAL = 0,  /**< less than or equal */
    SL_DEPTH_LESS = 1,    /**< less */
    SL_DEPTH_EQUAL = 2,   /**< equal */
    SL_DEPTH_GEQUAL = 3,  /**< greater than or equal */
    SL_DEPTH_GREATER = 4, /**< greater */
    SL_DEPTH_NEQUAL = 5,  /**< not equal */
    SL_DEPTH_NEVER = 6    /**< never: every fragment fails */
} sl_depth_compare;

/** @name sl_material_desc.flags */
/** @{ */
#define SL_MATERIAL_NO_DEPTH_TEST 0x1u   /**< draws over what is drawn, but still writes depth unless NO_DEPTH_WRITE */
#define SL_MATERIAL_NO_DEPTH_WRITE 0x2u  /**< leaves the target's depth */
#define SL_MATERIAL_UNLIT 0x4u           /**< accepted and ignored: no sink reads it */
#define SL_MATERIAL_NO_COLOR_WRITE 0x8u  /**< leaves the target's red, green and blue */
#define SL_MATERIAL_NO_ALPHA_WRITE 0x10u /**< leaves its alpha; with NO_COLOR_WRITE, a draw writes depth alone */
/** Its combiner states the game's indirect lookups as its format gives them, none where the game has none: set by a
    kit whose format has GX's indirect stages. The library then tells water from its stages alone (an indirect read
    that warps scrolled coordinates or a copy of the frame), not from a texture the game scrolls; without it, a
    blended draw whose texture the game scrolls, standing still, is water too. It changes nothing drawn. */
#define SL_MATERIAL_INDIRECT_STATED 0x20u
/** @} */

/** A material: blend, cull and depth state, and where the fragment's color comes from: the fixed function described at
    sl_draw_desc or, when combiner is not NULL, a classic material's combiner. */
typedef struct sl_material_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_material_desc); /**< in C: SL_SIZE(sl_material_desc) */
    sl_blend blend;                                      /**< how the fragment's color meets the target's */
    sl_cull cull;                                        /**< which faces are left undrawn */
    uint32_t flags;                                      /**< SL_MATERIAL_*; others are ignored */
    /** Fragments below this alpha are discarded; 0: none. On a multisampled target the edge it cuts is smoothed:
        without a combiner always; with one, as its alpha test's edge is, while cutouts are smoothed
        (sonar.video.smooth_cutouts, window.h). */
    float alpha_cutoff;
    const char* debug_name;           /**< a name for debugging, copied: its first 31 bytes at most; NULL: none */
    const sl_combiner_desc* combiner; /**< copied; NULL: the fixed function */
    sl_blend_equation blend_equation; /**< SL_BLEND_CUSTOM's; ignored for the other blends */
    sl_depth_compare depth_compare;   /**< ignored with SL_MATERIAL_NO_DEPTH_TEST */
    float depth_offset;               /**< added to clip z times w: depth moves by it; 0: none */
} sl_material_desc;

/** How a texture's texels are stored. Values 0 to 4 equal sl_gx_target's targets of the same names
    (sonar/fmt/gx/texture.h), so a GX decoder's output in those goes here as it is. sl_gx_target's index targets, 5 and
    6, have no format here: 5 to 7 here are BC2, BC3 and BC7, which no GX decoder writes. A device that cannot sample
    BC2, BC3 or BC7 draws a texture in them untextured, and logs it. */
typedef enum sl_texture_format {
    SL_TEXTURE_RGBA8 = 0,    /**< R, G, B, A bytes */
    SL_TEXTURE_R8 = 1,       /**< one byte, sampled in every channel, alpha included */
    SL_TEXTURE_RG8 = 2,      /**< two bytes, sampled as r, r, r, g */
    SL_TEXTURE_RGB565 = 3,   /**< 16 bits, little-endian, red in the top 5 and blue in the bottom 5; alpha 1 */
    SL_TEXTURE_BC1 = 4,      /**< rows of 4 x 4 blocks of 8 bytes each (BC1, also called DXT1) */
    SL_TEXTURE_BC2 = 5,      /**< rows of 4 x 4 blocks of 16 bytes each (BC2, also called DXT3) */
    SL_TEXTURE_BC3 = 6,      /**< rows of 4 x 4 blocks of 16 bytes each (BC3, also called DXT5) */
    SL_TEXTURE_BC7 = 7,      /**< rows of 4 x 4 blocks of 16 bytes each (BC7) */
    SL_TEXTURE_RGBA4444 = 8, /**< 16 bits, little-endian, R4 G4 B4 A4 from top to bottom (console native) */
    SL_TEXTURE_RGB5A1 = 9    /**< 16 bits, little-endian, R5 G5 B5 A1 from top to bottom (punch-through alpha) */
} sl_texture_format;

/** @name sl_texture_desc.flags */
/** @{ */
/** Copies write the texture (sl_frame_copy): RGBA8, one level; its data may be NULL, which starts it at zero. */
#define SL_TEXTURE_COPY_TARGET                                                                                         \
    0x1u /* copies write it (sl_frame_copy): RGBA8, one level; its data may be NULL, which                             \
            starts it at zero */
/** Updated in place by sl_texture_update: one level, uncompressed (RGBA8, R8, RG8 or RGB565); its data may be NULL,
    which starts it at zero. Skips mip generation, texture packs and scene-lighting/ray analysis so dynamic 2D atlases
    (such as font caches) upload without allocating new GPU images or stalling the game thread. */
#define SL_TEXTURE_DYNAMIC 0x2u
/** @} */

/** A 2D texture's size, format and texels. The data is read only during sl_texture_create: the GPU sink copies it
    to the device. It holds every level, the largest first, tightly packed: each level is half the one before in
    each side, rounded down to at least 1, and a BC level is whole blocks, so its rows and columns round up to a
    multiple of 4. */
typedef struct sl_texture_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_texture_desc); /**< in C: SL_SIZE(sl_texture_desc) */
    /** The width in texels, 1 to 16384. */
    uint32_t width, height;   /**< the height in texels, 1 to 16384 */
    sl_texture_format format; /**< how the texels are stored */
    uint32_t mip_count;       /**< levels, at most down to 1 x 1; 0 or 1: one level */
    const void* data;         /**< every level's texels; NULL only for a copy target */
    uint32_t flags;           /**< SL_TEXTURE_* */
    const char* debug_name;   /**< a name for debugging, copied: its first 31 bytes at most; NULL: none */
    /** The texture pack's entry that replaces it, as sl_texture_pack_find gave it; 0: none. Ignored for a copy target
        and for an entry of packs no longer in use. The texture is made from data at once and its replacement drawn
        in its place from a later frame (sonar.video.texture_packs, window.h), sampled with the replacement's own
        channels whatever the texture's format. */
    uint64_t pack;
} sl_texture_desc;

/** How a texture coordinate outside 0 to 1 maps into the texture. */
typedef enum sl_wrap {
    SL_WRAP_REPEAT = 0, /**< the texture repeats */
    SL_WRAP_CLAMP = 1,  /**< the edge texels stretch out */
    SL_WRAP_MIRROR = 2  /**< the texture repeats, every other copy mirrored */
} sl_wrap;

/** How a sample takes the texels nearest it or, as a mip_filter, the levels nearest its own. */
typedef enum sl_filter {
    SL_FILTER_LINEAR = 0, /**< a linear blend of them */
    SL_FILTER_NEAREST = 1 /**< the nearest alone */
} sl_filter;

/** How a draw samples a texture. A description, not an object: the GPU sink keeps one device sampler per distinct
    description. */
typedef struct sl_sampler_desc {
    /** How u outside 0 to 1 maps into the texture. */
    sl_wrap wrap_u, wrap_v; /**< how v outside 0 to 1 maps into the texture */
    /** The filter where the texture is drawn smaller than its texels. */
    sl_filter min_filter, mag_filter; /**< the filter where it is drawn larger */
    sl_filter mip_filter;             /**< between levels */
    /** The first level sampled, 0 the largest; 0 with max_lod 0: every level. */
    float min_lod, max_lod; /**< the last level sampled */
    float lod_bias;         /**< added to the level the GPU picks */
} sl_sampler_desc;

/** Creates a mesh. The zero handle when the module is stopped, desc is NULL, max_meshes are alive or awaiting
    destruction, memory runs out, or the desc is invalid: no vertices, a stride of 0, no attributes or more than
    SL_MESH_MAX_ATTRIBUTES, an unknown primitive or SL_PRIMITIVE_PARTICLES, an attribute of unknown meaning or format
    or past the stride, joints not UINT8X4 or not on triangles, weights not FLOAT1 to FLOAT4 or UNORM8X4 or without
    joints, terms with joints or weights or not on triangles, term starts that do not start at 0, go down or end
    past or short of term_count, NULL terms with a term count, a term's joint above 255, terms or a term count without
    term starts, SL_INDEX_NONE with indices or an index count, another index format with an index count of 0, an
    unknown index format, or an index past the vertices. Game thread. */
SL_API sl_mesh sl_mesh_create(const sl_mesh_desc* desc);
/** Releases a mesh. Frames recorded after this call must not draw it. It is destroyed once no queued or presented
    frame can refer to it: later, never during the call. A stale or zero handle is ignored. Game thread. */
SL_API void sl_mesh_release(sl_mesh mesh);
/** Creates a material. The zero handle when the module is stopped, desc is NULL, max_materials are alive or
    awaiting destruction, or the desc is invalid: an unknown blend or cull, an unknown depth compare without
    SL_MATERIAL_NO_DEPTH_TEST, a custom blend whose factor or op is unknown, an alpha cutoff or depth offset that is
    not finite, or a combiner whose stage count is outside 1 to SL_COMBINER_MAX_STAGES, whose indirect lookups,
    generators or lighting channels pass their maximums, whose stages, swap tables, lookups, generators, lighting or
    other fields hold a value outside its field's range, whose comparisons have a bias or a scale, or whose emboss
    generator reads a generator not before it. Unknown SL_MATERIAL_* flags are not refused. Game thread. */
SL_API sl_material sl_material_create(const sl_material_desc* desc);
/** Releases a material, as sl_mesh_release does a mesh. Game thread. */
SL_API void sl_material_release(sl_material material);

/** Materials made at runtime: for a kit whose middleware builds its materials while it runs, from state it meets again
    and again. A cache makes one material per distinct description and releases one that nothing has found for 30
    frames. Descriptions are the same when they draw the same as described: the debug name, the parts of the combiner
    past its counts, its alpha test's compares, references and op with the test off, its depth format without a depth
    texture, its constant alpha's value without a constant alpha, a custom equation without SL_BLEND_CUSTOM, a depth
    compare with SL_MATERIAL_NO_DEPTH_TEST, SL_MATERIAL_UNLIT and flag bits that name no flag are left out. Game
    thread, as materials are. */
typedef struct sl_material_cache sl_material_cache;

/** Creates an empty material cache; NULL when out of memory. Game thread. */
SL_API sl_material_cache* sl_material_cache_create(void);
/** Releases the materials a cache made and frees it: before the render module stops, whose materials they are.
    NULL is ignored. Game thread. */
SL_API void sl_material_cache_destroy(sl_material_cache* cache);
/** The material for desc, made the first time the cache meets its description, with its debug name. The handle
    stays the cache's: release it only through the cache. The zero handle for a NULL cache or desc, a desc
    sl_material_create refuses, which is not kept, so a later call tries again, or when the cache cannot grow.
    Game thread. */
SL_API sl_material sl_material_cache_get(sl_material_cache* cache, const sl_material_desc* desc);
/** Starts a new frame for a cache: materials nothing has found for 30 frames are released. Call it once per frame
    drawn. NULL is ignored. Game thread. */
SL_API void sl_material_cache_advance(sl_material_cache* cache);

/** Creates a texture. The zero handle when the module is stopped, desc is NULL, the desc is invalid (a side of 0 or
    above 16384, an unknown format or flag, more levels than the sides halve to, no data, or a copy target of another
    format or more than one level) or max_textures are alive or awaiting destruction. Game thread. */
SL_API sl_texture sl_texture_create(const sl_texture_desc* desc);
/** Replaces the texels of a live SL_TEXTURE_DYNAMIC texture in place, reading data during the call only. Coalesces
    repeated updates staged before the next present. Game thread. */
SL_API sl_result sl_texture_update(sl_texture texture, const void* data);
/** Releases a texture, as sl_mesh_release does a mesh. Game thread. */
SL_API void sl_texture_release(sl_texture texture);

/* ---- Texture packs ----------------------------------------------------------------------------------------- */

/** The entry of the texture packs in use that replaces a texture: the first of count names, in order, a pack holds
    (Dolphin's names, which the GX texture cache, sonar/fmt/gx/texture_cache.h, computes); a NULL name is skipped. 0
    when the module is stopped, no pack is in use, none holds any of the names, or names is NULL. Give it as
    sl_texture_desc.pack. Game thread. */
SL_API uint64_t sl_texture_pack_find(const char* const* names, uint32_t count);
/** Gives a texture made before the packs in use were the packs' entry that replaces it, as sl_texture_desc.pack
    gives one at a make: a texture cache looks up the textures it finds again after sl_texture_get_pack_generation
    changed. The texture keeps its handle, so frames and their hashes do not change, and its replacement is drawn in
    its place from a later frame. Ignored for a copy target, for a released or stale texture, for a texture that has
    an entry of the packs in use already, and while no pack is in use or the module is stopped; 0 or an entry of packs
    no longer in use gives none, and counts the texture as looked up (sl_render_stats). Game thread. */
SL_API void sl_texture_set_pack(sl_texture texture, uint64_t pack);
/** 0 while no texture pack is in use, otherwise a number that changes whenever the packs in use change. A texture
    cache reads it at a miss, computing names only when it is not 0, and when it changes looks up again the textures
    it made before (sl_texture_set_pack). One atomic read. Any thread. */
SL_API uint32_t sl_texture_get_pack_generation(void);

/** Longest texture pack display name, including the terminating NUL. */
#define SL_TEXTURE_PACK_NAME_SIZE 128
/** Longest texture pack path, including the terminating NUL. */
#define SL_TEXTURE_PACK_PATH_SIZE 256

/** Information about one texture pack in the dynamic stack (sl_texture_pack_list). */
typedef struct sl_texture_pack_info {
    uint32_t struct_size SL_SIZE_INIT(sl_texture_pack_info); /**< in C: SL_SIZE(sl_texture_pack_info) */
    char name[SL_TEXTURE_PACK_NAME_SIZE];                    /**< pack folder or identifier, NUL-terminated */
    char path[SL_TEXTURE_PACK_PATH_SIZE];                    /**< virtual or host directory path */
    int32_t enabled;                                         /**< nonzero while enabled in the stack */
    int32_t external;                                        /**< nonzero when added from an external path */
    uint32_t priority;                                       /**< stack position (0 is highest priority) */
    uint32_t file_count;                                     /**< replacement textures indexed from this pack */
} sl_texture_pack_info;

/** Lists discovered and user-added texture packs in stacking priority order (0 = highest priority, overriding lower
    packs) into `out` (up to `capacity`) and returns the total count; `out` may be NULL to count them. Main thread. */
SL_API uint32_t sl_texture_pack_list(sl_texture_pack_info* out, uint32_t capacity);
/** Adds an external texture pack directory (host path or `user:...` virtual path) to the stack, persists it, turns
    `sonar.video.texture_packs` on if registered, and triggers a live reload. SL_ERROR_INVALID_ARGUMENT for NULL/empty
    path; SL_ERROR_NOT_FOUND when the directory does not exist; SL_ERROR_NOT_INITIALIZED while render is stopped.
    Main thread. */
SL_API sl_result sl_texture_pack_add(const char* path);
/** Removes an external texture pack named `name` from the stack and reloads. Packs discovered under `user:textures`
    cannot be removed (disable them instead). SL_ERROR_NOT_FOUND if no such external pack exists. Main thread. */
SL_API sl_result sl_texture_pack_remove(const char* name);
/** Enables (nonzero) or disables (zero) the texture pack named `name`, persists the state, and triggers a live
    re-index. SL_ERROR_NOT_FOUND if no pack has that name. Main thread. */
SL_API sl_result sl_texture_pack_set_enabled(const char* name, int enabled);
/** Moves the texture pack named `name` in stacking priority (`delta < 0` moves higher toward 0, `delta > 0` moves
    lower), persists the order, and triggers a live re-index. SL_ERROR_NOT_FOUND if no pack has that name.
    Main thread. */
SL_API sl_result sl_texture_pack_move(const char* name, int32_t delta);
/** Rescans `user:textures`, external pack paths, and active mod texture folders and re-indexes live when packs are
    on. Main thread. */
SL_API sl_result sl_texture_pack_reload(void);

/* ---- Scene classes ------------------------------------------------------------------------------------------ */

/** Gives a texture its names for the scene's classes: count names as sl_texture_pack_find takes them, Dolphin's, which
    the GX texture cache computes. The first is the one the overlay's Classes page and a goldens run's classes
    show, and the first that a rule file rules gives the texture its rule, which its draws then have from the next frame
    submitted. Ignored while classes are not wanted (sl_texture_get_names_generation is 0) or the module is stopped,
    for a released or stale texture, and for a NULL names. Game thread. */
SL_API void sl_texture_set_names(sl_texture texture, const char* const* names, uint32_t count);
/** 0 while the scene's classes are not wanted, otherwise a number that changes when they start being wanted and when
    their rule files finish loading. A texture cache reads it at a miss, computing names only when it is not 0, and
    when it changes names again the textures it made before (sl_texture_set_names). One atomic read. Any thread. */
SL_API uint32_t sl_texture_get_names_generation(void);

SL_EXTERN_C_END

#endif
