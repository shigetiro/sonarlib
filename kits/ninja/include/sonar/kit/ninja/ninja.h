// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Sega's Ninja library and Ginja, its GameCube port, on core: their resources, GVR and GVM textures and object trees,
   read from the console's bytes, for any port whose game carries Ninja or Ginja. The kit makes no GX call and links
   no GX front end; what Ninja and Ginja set on GX is read as data.

   Reading. A resource is chunks, each a 4-character tag and a little-endian size, then the body (sl_ninja_chunk_at).
   A model's body holds pointers as offsets from the body's start, 0 for none, which the console's loader relocates by
   the body's address; every other word is big-endian. The kit reads object trees through an sl_ninja_source: a
   callback that serves the bytes at a 32-bit address, from a body or from the console's memory.

   Textures. A GVR is a GBIX chunk with its global index and a GVRT chunk with a format word, a size and GX's tiled
   texels; a GVM is a directory and its textures' GVRT chunks; a GVPL is a palette. The kit gives a GVR's levels as
   formats/gx's, for its texture cache, and the sampler Ginja's binding leaves, GXInitTexObj's defaults.

   The pose. sl_ninja_node_transform makes one node's matrix from its parent's as Ninja's and Ginja's static walks
   make it, with the console's paired-single arithmetic in its order of operations; it has not been compared with
   matrices taken from the console.

   The chunk compile. sl_ninja_compile_chunk reads a tree's chunk models as Ninja's draw runs them, its vertex cache
   included, and makes one core model of what they draw, its vertices in the space of the nodes that wrote them, so
   that a pose is the nodes' matrices and nothing more; what the console's arithmetic sums in ways core's skinning does
   not is left to the CPU, and counted. It has been tested on lists built to the console's layout, not yet on a game's
   models.

   Every function is pure and thread-safe, and never allocates, unless it says otherwise. */
#ifndef SONAR_KIT_NINJA_NINJA_H
#define SONAR_KIT_NINJA_NINJA_H

#include <sonar/config.h>
#include <sonar/fmt/gx/texture.h>
#include <sonar/fmt/gx/texture_cache.h>
#include <sonar/math.h>
#include <sonar/render.h>
#include <sonar/result.h>

#include <stddef.h>
#include <stdint.h>

SL_EXTERN_C_BEGIN

/* ---- Reading ---------------------------------------------------------------------------------------------------- */

/** One chunk of a resource: a 4-character tag, a little-endian u32 size, then the body. */
typedef struct sl_ninja_chunk {
    /** The tag's characters as stored, such as "NJCM": not NUL-terminated. */
    char tag[4];
    const void* body; /**< the body, after the tag and the size */
    uint32_t size;    /**< the body's bytes, as the chunk gives them */
    size_t next;      /**< the offset, in the data, of the chunk after this one */
} sl_ninja_chunk;

/** Reads the chunk at offset in data's size bytes into out and returns 1; 0, with out zeroed, when its header or
    body passes the data's end, or for NULL data or out (then writing nothing). */
SL_API int sl_ninja_chunk_at(const void* data, size_t size, size_t offset, sl_ninja_chunk* out);
/** Finds the first chunk whose tag is tag's first 4 characters, walking from the data's start chunk by chunk, into
    out, and returns 1; 0, with out zeroed, when the walk ends or meets a chunk that passes the data's end first, or
    for a NULL tag. NJCM and GJCM, NJTL and GJTL are told apart: Ninja's loader takes either of each pair. */
SL_API int sl_ninja_find_chunk(const void* data, size_t size, const char* tag, sl_ninja_chunk* out);

/** sl_ninja_source flag: words are in the host's order, not the console's big-endian. */
#define SL_NINJA_SOURCE_HOST_ORDER 0x1u

/** Where the kit reads an object tree's bytes. */
typedef struct sl_ninja_source {
    uint32_t struct_size SL_SIZE_INIT(sl_ninja_source); /**< in C: SL_SIZE(sl_ninja_source) */
    /** The size bytes at address, or NULL where there are none. Called on the thread that calls the kit, during the
        call; the bytes must stay until that call returns. */
    const void* (*memory)(void* user, uint32_t address, size_t size);
    void* user; /**< memory's */
    /** Added to every pointer the kit reads that is not 0: a body's base address (sl_ninja_buffer::base) for a body
        whose pointers are offsets, as a file stores them; 0 for memory the console's loader relocated. */
    uint32_t pointer_base;
    uint32_t flags; /**< SL_NINJA_SOURCE_HOST_ORDER */
} sl_ninja_source;

/** Bytes served at an address, for sl_ninja_buffer_memory. */
typedef struct sl_ninja_buffer {
    const void* data; /**< the bytes */
    size_t size;      /**< at data */
    /** The address of data's first byte. It is not 0 for a body, since 0 is no address and a body's root object is
        at its start. */
    uint32_t base;
} sl_ninja_buffer;

/** An sl_ninja_source::memory over the sl_ninja_buffer at buffer: the size bytes at address when they all lie in
    the buffer, else NULL. NULL for address 0 or a NULL buffer. */
SL_API const void* sl_ninja_buffer_memory(void* buffer, uint32_t address, size_t size);

/* ---- Textures --------------------------------------------------------------------------------------------------- */

/** sl_ninja_texture_info flag: the format word's 0x100, a chain of mipmaps down to 1 x 1. Ginja refuses it on a
    texture that is not square. */
#define SL_NINJA_TEXTURE_MIPMAPS 0x1u
/** The format word's 0x200: the texels index a palette, bound with GXInitTexObjCI. */
#define SL_NINJA_TEXTURE_PALETTE 0x2u
/** The format word's 0x800, which PSO's draws read as a CMPR texture with alpha. */
#define SL_NINJA_TEXTURE_ALPHA 0x4u

/** What Ginja's draws and binding read of a texture. */
typedef struct sl_ninja_texture_info {
    uint32_t format; /**< sl_gx_texture_format: the format word's low byte */
    /** The width in texels. */
    uint32_t width, height; /**< the height */
    uint32_t flags;         /**< SL_NINJA_TEXTURE_* */
} sl_ninja_texture_info;

/** A GVR's texture: its GVRT chunk, and its GBIX chunk's global index. */
typedef struct sl_ninja_gvr {
    sl_ninja_texture_info info; /**< from the format word and the size */
    uint32_t format_word;       /**< as stored */
    uint32_t global_index;      /**< GBIX's, or 0xFFFFFFFF without one */
    const void* texels;         /**< the tiled texels, every level back to back */
    size_t texels_size;         /**< bytes at texels: to the data's end, or to the chunk's in a GVM */
} sl_ninja_gvr;

/** Parses a GVR file's first bytes into out, as Ginja's loader reads them: GBIX chunks, the last one's index kept,
    until a GVRT chunk, whose texels run to the data's end. SL_OK; SL_ERROR_INVALID_ARGUMENT, with out zeroed, for
    NULL data, for a chunk of another tag before the GVRT, which the loader refuses, for a GVRT that passes the data's
    end, or for a mipmapped texture that is not square, which Ginja refuses; NULL out is SL_ERROR_INVALID_ARGUMENT,
    writing nothing. */
SL_API sl_result sl_ninja_gvr_parse(const void* data, size_t size, sl_ninja_gvr* out);

/** GVM directory flags, as stored: entries hold a 28-byte name, */
#define SL_NINJA_GVM_NAMES 0x1u
#define SL_NINJA_GVM_FORMATS 0x2u      /**< a format, which the loader skips */
#define SL_NINJA_GVM_SIZES 0x4u        /**< a size, which the loader skips */
#define SL_NINJA_GVM_GLOBAL_INDEX 0x8u /**< a global index */
#define SL_NINJA_GVM_PALETTE_BANK                                                                                      \
    0x400u /**< with SL_NINJA_GVM_GLOBAL_INDEX: the index's top 6 bits are a palette bank */

/** A GVM's header. */
typedef struct sl_ninja_gvm {
    uint32_t flags; /**< SL_NINJA_GVM_*, as stored */
    uint32_t count; /**< textures, and directory entries */
} sl_ninja_gvm;

/** One entry of a GVM's directory. */
typedef struct sl_ninja_gvm_entry {
    /** The image number: the entry's texture is the archive's number-th, counting its GVRT chunks from 0. A number
        that names no texture is kept; Ninja's loader meets one by reading past its texture list
        (dev/docs/original-bugs.md). */
    uint32_t number;
    uint32_t global_index; /**< with SL_NINJA_GVM_GLOBAL_INDEX, else 0xFFFFFFFF */
    char name[29];         /**< with SL_NINJA_GVM_NAMES, NUL-terminated, else empty */
} sl_ninja_gvm_entry;

/** Parses a GVM into out, its first capacity directory entries into entries and its first capacity textures, in the
    archive's order, into textures, as Ninja's loader reads it: the header, the directory, any chunks until the first
    GVRT, then a GVRT for each texture with nothing between them. Either array may be NULL. A texture's global index
    is 0xFFFFFFFF: an archive's come from its directory. SL_OK; SL_ERROR_INVALID_ARGUMENT, with out zeroed and the
    arrays untouched, for NULL data or out, a header that is not GVMH, a directory or texture that passes the data's
    end, a chunk between textures that is not GVRT, which the loader refuses, or a mipmapped texture that is not
    square, at which Ginja's load stops. */
SL_API sl_result sl_ninja_gvm_parse(const void* data, size_t size, sl_ninja_gvm* out, sl_ninja_gvm_entry* entries,
                                    sl_ninja_gvr* textures, uint32_t capacity);

/** A GVPL palette. */
typedef struct sl_ninja_gvpl {
    uint32_t format;     /**< sl_gx_tlut_format, as stored */
    uint32_t count;      /**< entries, as stored */
    const void* entries; /**< 16-bit big-endian entries */
    size_t size;         /**< bytes at entries: the chunk's size less its 8 bytes of format, padding and count */
} sl_ninja_gvpl;

/** Parses the GVPL chunk at data's start into out. SL_OK; SL_ERROR_INVALID_ARGUMENT, with out zeroed, for NULL data,
    another tag, or a chunk that passes the data's end; NULL out is SL_ERROR_INVALID_ARGUMENT, writing nothing. */
SL_API sl_result sl_ninja_gvpl_parse(const void* data, size_t size, sl_ninja_gvpl* out);

/** Writes a GVR's levels into out, at most capacity, for sl_gx_texture_cache_get: one level, or with
    SL_NINJA_TEXTURE_MIPMAPS every level to 1 x 1, at most SL_GX_MAX_LEVELS, each where the last ends. A CI format's
    levels carry palette's entries, at most what its size holds; without a palette they decode to transparent black.
    Returns the levels written: those that fit in the texels, in order; 0 for a NULL gvr or out, an unknown format, or
    a first level that does not fit. */
SL_API uint32_t sl_ninja_gvr_levels(const sl_ninja_gvr* gvr, const sl_ninja_gvpl* palette, sl_gx_texture* out,
                                    uint32_t capacity);

/** The levels sl_ninja_gvr_levels writes for a texture whose texels all fit: 1, or with SL_NINJA_TEXTURE_MIPMAPS
    one more than log2 of the larger side, at most SL_GX_MAX_LEVELS. 0 for a NULL info or a side of 0. */
SL_API uint32_t sl_ninja_texture_levels(const sl_ninja_texture_info* info);

/** The sampler Ginja's binding leaves a texture with, GXInitTexObj's defaults and the draw's wraps (sl_gx_wrap):
    linear magnification; linear minification, and without mipmaps no mip filter; with mipmaps, a linear mip filter, or
    the nearest for a CI format, over every level. NULL info gives the default sampler; NULL out writes nothing. */
SL_API void sl_ninja_sampler(const sl_ninja_texture_info* info, uint32_t wrap_s, uint32_t wrap_t, sl_sampler_desc* out);

/* ---- The pose --------------------------------------------------------------------------------------------------- */

/** Object eval flags, as Ninja's NJS_OBJECT stores them: no translation, */
#define SL_NINJA_EVAL_UNIT_POS 0x1u
#define SL_NINJA_EVAL_UNIT_ANG 0x2u          /**< no rotation */
#define SL_NINJA_EVAL_UNIT_SCL 0x4u          /**< no scale */
#define SL_NINJA_EVAL_HIDE 0x8u              /**< the node's model is not drawn; its children are */
#define SL_NINJA_EVAL_BREAK 0x10u            /**< the static walk skips the node's children */
#define SL_NINJA_EVAL_ZXY_ANG 0x20u          /**< the rotation is Ry * Rx * Rz in place of Rz * Ry * Rx */
#define SL_NINJA_EVAL_SKIP 0x40u             /**< motions give the node no key row */
#define SL_NINJA_EVAL_SHAPE_SKIP 0x80u       /**< shape motions draw the node without shape keys */
#define SL_NINJA_EVAL_QUATERNION 0x400u      /**< the rotation is a quaternion: the angles' words as floats, and w */
#define SL_NINJA_EVAL_SAVE 0x800u            /**< the static walk saves the matrix before the node's transform */
#define SL_NINJA_EVAL_SAVED_ROTATION 0x1000u /**< the static walk takes the saved matrix's 3 x 3 as the rotation */

/** One node's transform, as an NJS_OBJECT holds it. */
typedef struct sl_ninja_node {
    uint32_t flags;      /**< SL_NINJA_EVAL_* */
    float position[3];   /**< the translation */
    int32_t angles[3];   /**< x, y and z, in 65536ths of a turn: only the low 16 bits are read */
    float scale[3];      /**< the scale */
    float quaternion[4]; /**< x, y, z and w, read with SL_NINJA_EVAL_QUATERNION */
} sl_ninja_node;

/** An NJS_OBJECT: its transform and the addresses it points to, each 0 for none, with the source's pointer base. */
typedef struct sl_ninja_object {
    sl_ninja_node node; /**< its transform */
    uint32_t model;     /**< the model, Ninja's chunk model or Ginja's */
    uint32_t child;     /**< the first child */
    uint32_t sibling;   /**< the next sibling */
} sl_ninja_object;

/** Reads the 0x38-byte NJS_OBJECT at address into out. SL_OK; SL_ERROR_INVALID_ARGUMENT, with out zeroed, for a NULL
    source or one of a size the kit does not know, or address 0; SL_ERROR_NOT_FOUND, with out zeroed, when the source
    has no bytes there. NULL out is SL_ERROR_INVALID_ARGUMENT, writing nothing. */
SL_API sl_result sl_ninja_read_object(const sl_ninja_source* source, uint32_t address, sl_ninja_object* out);

/** Makes node's matrix from its parent's into out, as the static walks do. With SL_NINJA_EVAL_SAVE, parent is first
    copied into saved. With all three unit flags set, out is parent as it stands: the walk pushes no matrix. Otherwise
    out is parent, then the translation post-multiplied unless SL_NINJA_EVAL_UNIT_POS; unless SL_NINJA_EVAL_UNIT_ANG,
    the 3 x 3 replaced by saved's with SL_NINJA_EVAL_SAVED_ROTATION, else the quaternion's rotation post-multiplied with
    SL_NINJA_EVAL_QUATERNION, else each angle's whose 16 bits are not 0, Rz * Ry * Rx or with SL_NINJA_EVAL_ZXY_ANG
    Ry * Rx * Rz; then the scale unless SL_NINJA_EVAL_UNIT_SCL. The arithmetic is the console's paired-single
    instructions in their order (sonar/legacy/math.h), the quaternion's PSMTXQuat's and PSMTXConcat's, and a matrix the
    console stores with psq_st, every one but the unpushed parent, has its denormals flushed to zero. A NULL saved
    saves nothing and reads as the identity, and a NULL parent is the identity; a NULL node copies parent into out, and
    a NULL out writes nothing. out may be parent or saved. The first call, of this or sl_ninja_sin_cos, builds a 512 KB
   table of sines and cosines, as Ginja's init does, once for the process. */
SL_API void sl_ninja_node_transform(const sl_ninja_node* node, const sl_mat34* parent, sl_mat34* saved, sl_mat34* out);

/** The sine and cosine of angle's low 16 bits, as Ginja's table holds them: of 2 pi i / 65536 computed in float with
    pi as 3.14159203, then the host's sine and cosine in double, rounded to float. NULL sine or cosine is skipped. */
SL_API void sl_ninja_sin_cos(int32_t angle, float* sine, float* cosine);

/* ---- The chunk compile ------------------------------------------------------------------------------------------ */

/** sl_ninja_compile_chunk flag: the tree is walked as the motion walks walk it, every node visited and BREAK ignored,
    and posed as they pose it (sl_ninja_pose); without it, as the static walk (transform_chunk_object_tree). */
#define SL_NINJA_COMPILE_MOTION 0x1u
/** sl_ninja_compile_chunk flag: the address is one NJS_CNK_MODEL (its vertex list's pointer at 0, its polygon list's at
    4), not an NJS_OBJECT: the model is one node, with all three unit flags, drawn with the root's matrix. */
#define SL_NINJA_COMPILE_MODEL 0x2u

/** A chunk model compiled for core: what an object tree's chunk lists draw, as core meshes and one core model. */
typedef struct sl_ninja_model sl_ninja_model;

/** sl_ninja_model_node flag: the node's model was read and its lists ran. */
#define SL_NINJA_MODEL_NODE_DRAWN 0x1u

/** One node of a compiled model, in the walk's order, each after its parent. */
typedef struct sl_ninja_model_node {
    sl_ninja_node node; /**< its transform, as read */
    uint32_t address;   /**< the NJS_OBJECT's address; 0 for SL_NINJA_COMPILE_MODEL's node */
    uint32_t model;     /**< the chunk model's address, 0 for none */
    int32_t parent;     /**< the parent's index, -1 for a root */
    uint32_t flags;     /**< SL_NINJA_MODEL_NODE_* */
} sl_ninja_model_node;

/** What a compile met: its sizes, and each thing it read that the console's draw would have drawn otherwise, or not
    drawn at all. */
typedef struct sl_ninja_model_counts {
    uint32_t struct_size SL_SIZE_INIT(sl_ninja_model_counts); /**< in C: SL_SIZE(sl_ninja_model_counts) */
    uint32_t nodes;                                           /**< the model's nodes */
    uint32_t vertices;  /**< vertices in its sections, one per distinct cache entry, colour and coordinates read */
    uint32_t triangles; /**< triangles in its sections, those of two equal vertices left out */
    uint32_t sections;  /**< the core model's sections */
    /** Vertices in sections the CPU sums each draw in place of the GPU: of a slot written by more than four nodes, by
        nodes whose writes do not agree at rest, by a node whose rest matrix has no inverse, or scrambled, or of a
        strip that needs a normal its slot's colour list wrote in eye space, or that names more joints than a section
        holds. */
    uint32_t cpu_vertices;
    /** Slots read whose writes took the matrix in the other layout (the paired matrix read as a plain one, or the
        reverse): each distinct value counts once. */
    uint32_t scrambled_vertices;
    uint32_t unwritten_reads;       /**< strip reads, and weighted adds, of a slot no list of this tree wrote */
    uint32_t uncolored_reads;       /**< coloured strip reads of a slot no list of this tree gave a colour: white */
    uint32_t ignored_vertex_chunks; /**< vertex chunks of a type the console's dispatch skips */
    uint32_t ignored_strip_chunks;  /**< strip chunks of a type the console's dispatch does not draw */
    uint32_t volume_chunks;         /**< volume chunks, which the console reads as material chunks, as the kit does */
    uint32_t env_uv_strips;         /**< textured strips with the environment flag: read as the console reads them */
    uint32_t cp_overflows;          /**< cache chunks past the console's 126 entries: kept */
    uint32_t uncached_draws;        /**< draw chunks of an entry no cache chunk set: skipped */
    /** Objects, models, lists and strips that could not be read whole, or that loop: what they would have added is
        left out, and the console would have read past them or not ended. */
    uint32_t unreadable;
} sl_ninja_model_counts;

/** Compiles the chunk models of the tree whose root NJS_OBJECT is at address, read through source, into a model at
    *out. Ninja's draw keeps one vertex cache for the whole tree: each node's vertex list writes entries under the
    node's matrix, a weighted entry adding to what earlier nodes wrote, and each polygon list draws strips of entries
    that any node before it wrote. The compile follows the console's draw (draw_chunk_vertices_cached,
    dispatch_chunk_vertex_list, dispatch_chunk_polygon_list) in its order: the lists run as each node is visited,
    before its children; a HIDE node's lists do not run. A 0 child or model is none, where the console's static walk
    reads address 0, as it has no check. A strip's entry becomes a vertex in the space of the one node that wrote it,
    or of up to four nodes' rest poses blended by their weights, as core's skinning draws it, or is summed by the CPU
    each draw where neither gives the console's sum. The model is pure data until it is released, and owns one core
    mesh and model when core's render module is running and it has a section to draw.

    SL_OK; SL_ERROR_INVALID_ARGUMENT for NULL out, a NULL source or one of a size the kit does not know, address 0, or
    flags other than SL_NINJA_COMPILE_*; SL_ERROR_NOT_FOUND when the root's bytes cannot be read;
   SL_ERROR_OUT_OF_MEMORY. *out is NULL on failure. Allocates. Game thread: it creates core resources. */
SL_API sl_result sl_ninja_compile_chunk(const sl_ninja_source* source, uint32_t address, uint32_t flags,
                                        sl_ninja_model** out);

/** Releases a model and its core resources. NULL is ignored. Game thread. */
SL_API void sl_ninja_model_release(sl_ninja_model* model);

/** A 64-bit key of what the model draws: the compile's flags, its nodes' flags and parents, and every value its lists
    read, as read, not their bytes or addresses. Equal keys draw alike in every pose; the nodes' transforms are not in
    it. 0 for NULL. */
SL_API uint64_t sl_ninja_model_key(const sl_ninja_model* model);

/** Points *out at the model's nodes, NULL for none, and returns their count; 0, writing NULL, for a NULL model. The
    nodes stay until the model is released. NULL out only returns the count. */
SL_API uint32_t sl_ninja_model_nodes(const sl_ninja_model* model, const sl_ninja_model_node** out);

/** Writes the model's counts into out. SL_OK; SL_ERROR_INVALID_ARGUMENT for a NULL model or out, or an out of a size
    the kit does not know. */
SL_API sl_result sl_ninja_model_get_counts(const sl_ninja_model* model, sl_ninja_model_counts* out);

/** Writes each node's matrix, root * its parent's * its own, into out, as the model's walk makes them: the static
    walk's with sl_ninja_node_transform, one saved matrix for the walk that starts as the identity; the motion walks'
    with only SL_NINJA_EVAL_ZXY_ANG and SL_NINJA_EVAL_QUATERNION of the flags kept, every node translated, rotated and
    scaled; SL_NINJA_COMPILE_MODEL's node is root. nodes gives one transform per model node, in the model's order, flags
    included; NULL takes the model's own, as read. A NULL root is the identity. Returns the node count, writing the
    first capacity of them; 0 for a NULL model. NULL out only returns the count. */
SL_API uint32_t sl_ninja_pose(const sl_ninja_model* model, const sl_ninja_node* nodes, const sl_mat34* root,
                              sl_mat34* out, uint32_t capacity);

SL_EXTERN_C_END

#endif
