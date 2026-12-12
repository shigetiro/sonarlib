// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Sega's Ninja library and Ginja, its GameCube port, on core: their resources, GVR and GVM textures and object trees,
   read from the console's bytes, for any port whose game carries Ninja or Ginja. The kit makes no GX call and links
   no GX front end; what Ninja and Ginja set on GX is read as data.

   Reading. A resource is chunks, each a 4-character tag and a little-endian size, then the body (sl_ninja_chunk_at).
   A model's body holds pointers as offsets from the body's start, 0 for none, which the console's loader relocates by
   the body's address; every other word is big-endian. The kit reads object trees through an sl_ninja_source: a
   callback that serves the bytes at a 32-bit address, from a body or from the console's memory.

   Import. For a port's importer, which lays a resource out again for the host: a chunk list's size, its words put in
   the host's order by each chunk's layout, and a POF0 table, the relocations after a chunk, read into slots and
   written back. A chunk's tag is 4 characters in order and its size little-endian; the body's words are big-endian.

   Textures. A GVR is a GBIX chunk with its global index and a GVRT chunk with a format word, a size and GX's tiled
   texels; a GVM is a directory and its textures' GVRT chunks; a GVPL is a palette. The kit gives a GVR's levels as
   formats/gx's, for its texture cache, and the sampler Ginja's binding leaves, GXInitTexObj's defaults.

   The pose. sl_ninja_node_transform makes one node's matrix from its parent's as Ninja's and Ginja's static walks
   make it, with the console's paired-single arithmetic in its order of operations; it has not been compared with
   matrices taken from the console.

   The chunk compile. sl_ninja_compile_chunk reads a tree's chunk models as Ninja's draw runs them, its vertex cache
   included, and makes one core model of what they draw, its vertices in the space of the nodes that wrote them, so
   that a pose is the nodes' matrices and nothing more; what the console's arithmetic sums in ways core's skinning does
   not is left to the CPU, and counted. It has been tested on lists built to the console's layout, and has compiled
   one game's: the chunk trees of 34 of Phantasy Star Online's files, in its port's test, none failing. No compile has
   been compared with the console's frames. sl_ninja_compile_chunk_host compiles a tree a port's host build keeps in
   its own memory, as host structures with pointers of the host's size, as the same tree from the console's bytes.

   The chunk draw. sl_ninja_draw_chunk records a compiled model in a core frame as Ginja's chunk draw draws it: the
   nodes' matrices as joints, and each section's lighting, combiner, blend, depth and alpha test as the strips' flags,
   the chunks before them and the draw's render flags set them, built as core materials, not GX calls. A draw keeps
   the materials it makes (sl_ninja_draw), so it allocates; it has been tested on models built to the console's
   layout, not on a game's.

   The Ginja compile and draw. sl_ninja_compile_ginja reads a tree's Ginja models, each the console's own display
   lists with the vertex arrays and parameters Ginja sets before them, and makes one core model of what they draw:
   each list decoded once by formats/gx's decoder under the vertex state its parameters set, its triangles welded in
   the space of its node. sl_ninja_draw_ginja records a compiled model in a core frame as Ginja's draw runs it: each
   record's lighting channels, TEV stages, texture generators, textures, blend, depth and alpha test as its parameters
   and the desc set them, built as core materials. Both have been tested on models built to the console's layout.
   The compile has also compiled the Ginja models of 101 of Phantasy Star Online's scene files, in its port's test;
   the draw has not run on a game's models, and neither has been compared with the console's frames.

   Every function is pure and thread-safe, and never allocates, unless it says otherwise. */
#ifndef SONAR_KIT_NINJA_NINJA_H
#define SONAR_KIT_NINJA_NINJA_H

#include <sonar/config.h>
#include <sonar/fmt/gx/material.h>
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

/* ---- Import ----------------------------------------------------------------------------------------------------- */

/** A chunk list's kind, for sl_ninja_chunk_list_size and sl_ninja_chunk_list_to_host. */
typedef enum sl_ninja_list {
    /** A vertex list, as an NJS_CNK_MODEL's first pointer names it: chunks of 32-bit words, each a header,
        (length << 16) | (flags << 8) | type, then length words, an info word, (count << 16) | the first cache slot,
        and count records; the list ends at a header whose low byte is 0xFF. */
    SL_NINJA_LIST_VERTEX = 0,
    /** A polygon list, as an NJS_CNK_MODEL's second pointer names it: chunks of 16-bit words, each a header,
        (flags << 8) | type, then what its type gives; the list ends at a header of 0x00FF. */
    SL_NINJA_LIST_POLYGON = 1
} sl_ninja_list;

/** Gives the bytes of the chunk list at list, at most size of them in the console's order, up to and including its
    end chunk, in *out, stepping from chunk to chunk as the console's draw does (dispatch_chunk_vertex_list and
    dispatch_chunk_polygon_list in PSO). A vertex chunk is 4 * (1 + its length) bytes. A polygon chunk is 2 bytes for
    a bits chunk (types 0 to 5) or the end; 4 for a tiny chunk (8 and 9); and for a material (16 to 31), volume (56
    to 58) or strip chunk (64 to 75), the header and a 16-bit size, then size more 16-bit words. A polygon list goes
    on past a cache chunk (4) to its end.

    SL_OK. SL_ERROR_INVALID_ARGUMENT for a NULL list with a size, a NULL out or a kind the kit does not know; for a
    list that reaches size before its end chunk; for a vertex chunk whose length does not hold its info word and its
    count of records; or for a material or volume chunk of a negative size. SL_ERROR_UNSUPPORTED for a chunk of a type
    Ninja does not define, whose layout the kit cannot know: a vertex chunk of a type other than 32 to 50, or a
    polygon chunk of a type not named above. On failure *out is the offset of the chunk at fault, 0 for a bad
    argument; a NULL out is not written. */
SL_API sl_result sl_ninja_chunk_list_size(const void* list, size_t size, sl_ninja_list kind, size_t* out);

/** Puts the chunk list at list, at most size bytes in the console's order, in the host's order in place, each chunk by
    its own layout, so that the kit reads it with SL_NINJA_SOURCE_HOST_ORDER and a port's code reads it in native
    words, and both read the values the console reads:

    - a vertex chunk's header, info and record words as 32-bit words, except the last word of each record of types
      37 to 40 and 44 to 47 (NF, S5, S4 and IN, without and with normals), which holds two 16-bit fields and is put
      in order as two 16-bit words: type 44's s16 weight and u16 slot, as PSO's draw reads them;
    - a polygon chunk as 16-bit words.

    Of the vertex types, PSO's draw reads only 35, 41, 42 and 44; the others follow Ninja's chunk format, and nothing
    in the kit or in PSO reads them. The list's bytes after its end chunk are not touched. A list in the host's order
    cannot be told from one in the console's, so each list must be converted once.

    *out gets the list's size, as sl_ninja_chunk_list_size gives it, when out is not NULL. The list is checked whole
    before any word is changed, so a list refused is left as it was. The errors, and *out on failure, are
    sl_ninja_chunk_list_size's. */
SL_API sl_result sl_ninja_chunk_list_to_host(void* list, size_t size, sl_ninja_list kind, size_t* out);

/** Reads the POF0 chunk at data, at most size bytes, into relocation slots, as Ninja's loaders read the table after a
    resource's chunk (read_ninja_chunk and load_nj_chunk_model_resource in PSO): the tag "POF0", a little-endian size,
    then that many bytes of entries. An entry's first byte's top two bits give its length, 1, 2 or 4 bytes, and the
    rest of its bits, big-endian, a step of 6, 14 or 30 bits in words; a byte whose top bits are 0 is padding, skipped.
    Each step moves a slot from the last one, or from the data's start for the first, and the loader adds the data's
    address to the u32 at each slot that is not 0.

    The slots are byte offsets from the start of the chunk's data, the chunk before the POF0, ascending and each a
    multiple of 4. The first capacity of them go to slots, and *count gets how many the table holds; slots may be
    NULL to count them. The table is not checked against the data it relocates: a caller checks that the last slot's
    4 bytes lie in it.

    SL_OK. SL_ERROR_INVALID_ARGUMENT for NULL data or count; data shorter than the tag and size, or of another tag; a
    table that passes size; an entry cut short at the table's end, at which the loaders' count of bytes left wraps;
    a step of 0 after the first, which relocates one word twice; a slot past 0xFFFFFFFC; or more slots than capacity
    with a non-NULL slots, when *count still gets how many there are. On any other failure *count is 0, and slots
    may hold the slots read before it. */
SL_API sl_result sl_ninja_pof0_read(const void* data, size_t size, uint32_t* slots, uint32_t capacity, uint32_t* count);

/** Writes the POF0 chunk for count relocation slots into out, at most capacity bytes, and puts its size in *size: the
    tag, the table's size, and for each slot its step from the last one in words in the shortest entry that holds it,
    then zeros to a multiple of 4, as Ninja's tools wrote every POF0 table on PSO's disc. sl_ninja_pof0_read gives the
    same slots back. out may be NULL to size the chunk.

    SL_OK. SL_ERROR_INVALID_ARGUMENT for a NULL size; NULL slots with a count; a slot that is not a multiple of 4, or
    not above the slot before it; or a capacity below the chunk's size with a non-NULL out, when *size still gets
    the size. On any other failure *size is 0; out is written only on success. */
SL_API sl_result sl_ninja_pof0_write(const uint32_t* slots, uint32_t count, void* out, size_t capacity, size_t* size);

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
/** sl_ninja_compile_chunk and sl_ninja_compile_ginja flag: every node's model is compiled, an SL_NINJA_EVAL_HIDE
    node's too, whose lists neither walk runs without it, so that a draw can leave out the nodes the game does not draw.
    A hidden node's lists run in the walk's order as if it were not hidden: the vertex cache and the material state
    after them hold what they set, where the console's draw, which skips the node, holds what came before
    (sl_ninja_model_counts.hidden_reads). The walks are otherwise the same: a static walk still leaves out the children
    of an SL_NINJA_EVAL_BREAK node. The model's nodes all have SL_NINJA_MODEL_NODE_DRAWN when their models were read;
    the draws draw every node's sections but those of the nodes their desc's drawn_nodes leaves out. With
    SL_NINJA_COMPILE_MODEL, whose node is not hidden, only the key differs. Without the flag a compile is as it was
    before the flag. */
#define SL_NINJA_COMPILE_ALL_NODES 0x4u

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
    /** Vertices in sections the CPU sums each draw in place of the GPU: of a strip that reads a slot whose writes
        took their matrix scrambled (scrambled_vertices), or that names more joints than a section holds. */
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
    /** Reads of address 0 the console's static walk makes, as it has no check: a 0 model of a node not hidden
        (SL_NINJA_EVAL_HIDE), and a 0 child of a node not broken off (SL_NINJA_EVAL_BREAK). The motion walks skip
        both, as the kit does in every walk. */
    uint32_t null_reads;
    /** Ginja's compile (sl_ninja_compile_ginja), 0 for a chunk compile: the draw records of the tree's models, each a
        display list and the parameters set before it. */
    uint32_t records;
    /** Parameters and vertex arrays the console's handlers would misread, past the ends of their tables or with a
        handler of NULL: skipped. A record whose channel, generator or stage count GX cannot take is left undrawn. */
    uint32_t bad_parameters;
    /** Records whose display list reads vertex state no model of the tree set before it: the descriptor, a format
        field of an attribute it reads, an indexed attribute's array, or a vertex format other than 0. They draw
        nothing, where the console reads what an earlier draw left. */
    uint32_t unset_vertex_state;
    /** Material state a record's draw reads that no record of the tree set before it, where the console reads what
        an earlier draw left: a TEV stage the kit draws as passing its color on, a texture generator GXInit's (texture
        coordinate n through the identity), and the lighting channels, without which the record draws nothing. */
    uint32_t unset_material_state;
    /** Draw commands left out: lines and points, those without positions, and those with matrix indices, which read
        matrices Ginja's draw does not load. */
    uint32_t dropped_draws;
    /** Draw commands whose second color or texture coordinates 1 to 7 are left out: Ginja's descriptor sets neither. */
    uint32_t dropped_attributes;
    /** Display lists that write GX state themselves: what they write to the vertex state is kept for the lists after
        them in the same draw, as if every record before them were drawn, where the console does not run the list of
        a record its blend and depth mode skips. */
    uint32_t list_writes;
    /** With SL_NINJA_COMPILE_ALL_NODES, the chunk compile's strips that read a cache entry a hidden node's vertex list
        wrote or added to, the strip's own node aside: drawn without that node, the console's draw reads what the slot
        held before it, which the model does not keep. 0 without the flag, and for Ginja's compile. */
    uint32_t hidden_reads;
    /** Vertices of the chunk compile's GPU sections drawn as a sum of terms (sl_mesh_term), not as one joint's
        transform of one point: of a slot that several nodes wrote, or whose writes' weights add up to other than 1,
        or whose one node's writes, of weights of both signs, make no one point, or that a colour list wrote and a
        strip reads with a normal. Each node's writes are terms of its joint, and what the weights leave of 1, and the
        colour list's normal, terms of the view joint. 0 for Ginja's compile. */
    uint32_t term_vertices;
} sl_ninja_model_counts;

/** Compiles the chunk models of the tree whose root NJS_OBJECT is at address, read through source, into a model at
    *out. Ninja's draw keeps one vertex cache for the whole tree: each node's vertex list writes entries under the
    node's matrix, a weighted entry adding to what earlier nodes wrote, and each polygon list draws strips of entries
    that any node before it wrote. The compile follows the console's draw (draw_chunk_vertices_cached,
    dispatch_chunk_vertex_list, dispatch_chunk_polygon_list) in its order: the lists run as each node is visited,
    before its children; a HIDE node's lists do not run, but under SL_NINJA_COMPILE_ALL_NODES. A 0 child or model is
    none, where the console's static walk reads address 0, as it has no check (sl_ninja_model_counts.null_reads). A
    strip's entry becomes a vertex that is the console's sum of its writes in every pose: the one node's point that
    wrote it, by that node's joint, or a sum of terms (sl_ninja_model_counts.term_vertices), each node's writes by its
    joint and what their weights leave of 1 by the view's, any number of nodes, which core draws on the GPU. A strip
    whose writes took their matrix scrambled, or that names more joints than a section holds, is summed by the CPU
    each draw. The model is pure data until it is released, and owns up to two core meshes, the rigid sections' and
    the terms', and a model when core's render module is running and it has a section to draw.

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

/** Points *out at the indices into a draw's texture list that the model's strips, or its Ginja records' texture
    parameters, bind, each once and ascending, NULL for none, and returns their count; 0, writing NULL, for a NULL
    model. A draw of the model reads the list's entries at these indices, and at its desc's start texture where a
    strip or record binds none, and no others, so a caller may fill those alone. The indices stay until the model is
    released. NULL out only returns the count. */
SL_API uint32_t sl_ninja_model_textures(const sl_ninja_model* model, const uint32_t** out);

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

/* ---- Morphs ----------------------------------------------------------------------------------------------------- */

/** A compiled chunk model's shapes as morph targets: the base model and keys of the same tree, each key a target a
    draw weighs (sl_ninja_chunk_desc.morph_weights), as a game that writes a weighted sum of models' vertex records
    into a model's own draws it. */
typedef struct sl_ninja_morph sl_ninja_morph;

/** sl_ninja_morph_desc.flags: a normal that a key of nonzero weight turns is made unit length again where it is not
    0, as a blend that normalizes the records it sums leaves it (SL_MESH_MORPH_NORMALIZE): a write's in a CPU section,
    a part's in the core meshes. Any other normal is drawn as compiled. */
#define SL_NINJA_MORPH_NORMALIZE 0x1u

/** What a morph is made of. */
typedef struct sl_ninja_morph_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_ninja_morph_desc); /**< in C: SL_SIZE(sl_ninja_morph_desc) */
    /** A chunk compile's model, which the morph draws in place of: it outlives the morph. */
    const sl_ninja_model* base;
    /** The keys, chunk compiles of trees of the base's nodes: key n is target n, read only by the create. Their nodes
        pair with the base's in the walk's order, node i with node i, as a blend pairs tables of the trees' nodes; a
        node past the other tree's last pairs with none. */
    const sl_ninja_model* const* keys;
    uint32_t key_count; /**< 1 to SL_MESH_MAX_MORPH_TARGETS */
    uint32_t flags;     /**< SL_NINJA_MORPH_* */
    /** The nodes whose writes the keys move, a bit a node in the base's node order (sl_ninja_model_nodes), node n's
        bit n % 32 of word n / 32; NULL for every node. Any other node's writes draw as the base's, as a blend that
        writes some nodes alone leaves the rest. */
    const uint32_t* moved_nodes;
} sl_ninja_morph_desc;

/** What a morph moves, and where it draws otherwise than a draw of a key's compile would. */
typedef struct sl_ninja_morph_counts {
    uint32_t struct_size SL_SIZE_INIT(sl_ninja_morph_counts); /**< in C: SL_SIZE(sl_ninja_morph_counts) */
    uint32_t keys;                                            /**< the targets */
    uint32_t vertices;                                        /**< vertices of the base's core meshes a key moves */
    uint32_t cpu_vertices; /**< vertices of the base's CPU sections, which each draw sums from the moved writes */
    /** Key nodes whose writes do not match the base's node's, in number, record type, slot, weighting or matrix
        layout, summed over the keys, a node that writes and pairs with none among them: their writes do not move the
        base's. */
    uint32_t unmatched_nodes;
    /** Vertices of the base's core meshes with a part a key's moves cannot follow: a node's writes whose weights add
        up to 0, which the compile leaves out, though a key moves one; or several writes of one node in one part whose
        normals a key turns under SL_NINJA_MORPH_NORMALIZE, made unit length as their sum rather than each. Each is
        moved by its parts' moves, near what the key's own writes draw. */
    uint32_t spread_vertices;
    /** Weighted writes whose weight in a key differs from the base's, summed over the keys: each is drawn at the
        base's weight. */
    uint32_t weight_changes;
} sl_ninja_morph_counts;

/** Makes a morph of desc's base and keys into *out: for each key, the move of each of the base's writes, of the
    nodes desc.moved_nodes names, that the key's node writes alike (the same number of writes, each of the same record
    type, slot, weighting and layout), the key's position and normal less the base's; and from them, the move of each
    part of each vertex of the base's core meshes (sl_ninja_compile_chunk), a node's writes summed as one part by their
    weighted mean move: core meshes and a model of the base's sections with a morph target per key. A draw of
    the morph at weights w (sl_ninja_chunk_desc.morph) draws the base with each write at its position plus the sum of
    w[n] times key n's move, and so its normal; weights that add up to 1 draw the weighted sum of the keys' writes. The
    CPU sections sum the moved writes each draw. The morph reads nothing of the keys after the create.

    SL_OK; SL_ERROR_INVALID_ARGUMENT for a NULL desc or out, a desc of a size the kit does not know, a NULL or Ginja
    base or key, a key_count of 0 or above SL_MESH_MAX_MORPH_TARGETS, or flags other than SL_NINJA_MORPH_*;
    SL_ERROR_NOT_INITIALIZED when the render module is stopped or the base has no core model; SL_ERROR_OUT_OF_MEMORY.
    *out is NULL on failure. Allocates. Game thread: it creates core resources. */
SL_API sl_result sl_ninja_morph_create(const sl_ninja_morph_desc* desc, sl_ninja_morph** out);
/** Releases a morph and its core resources. NULL is ignored. Game thread. */
SL_API void sl_ninja_morph_destroy(sl_ninja_morph* morph);
/** Writes the morph's counts into out. SL_OK; SL_ERROR_INVALID_ARGUMENT for a NULL morph or out, or an out of a size
    the kit does not know. */
SL_API sl_result sl_ninja_morph_get_counts(const sl_ninja_morph* morph, sl_ninja_morph_counts* out);

/* ---- Shape motions ---------------------------------------------------------------------------------------------- */

/** A shape motion (Ninja's NJS_MOTION of vertex and normal keys) as a morph: what a game's shape draw
    (njDrawShapeMotion's chunk walk) writes into each node's vertex list each draw, a blend of the two keys around the
    frame, drawn by the GPU from targets made once. */
typedef struct sl_ninja_shape sl_ninja_shape;

/** One key of a channel: its frame, and its records' values, 3 floats a record, as an NJS_MKEY_P points to. */
typedef struct sl_ninja_shape_key {
    uint32_t frame;      /**< the key's frame, the keys of a channel in ascending order */
    const float* values; /**< a position channel: x, y and z of each record of the node's vertex list, in order; a
                              normal channel: of each record with a normal (all but colour-only records), in order */
} sl_ninja_shape_key;

/** One row of a shape motion: a node's keys, its vertex channel's and its normal channel's (the motion's type's
    vertex and normal bits, in that order among the row's channels). A channel of no keys leaves the node's positions,
    or normals, as compiled. */
typedef struct sl_ninja_shape_row {
    const sl_ninja_shape_key* positions; /**< the vertex channel's keys, frames ascending */
    uint32_t position_count;             /**< keys in positions; 0 for none */
    const sl_ninja_shape_key* normals;   /**< the normal channel's keys, frames ascending */
    uint32_t normal_count;               /**< keys in normals; 0 for none */
} sl_ninja_shape_row;

/** What a shape is made of. */
typedef struct sl_ninja_shape_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_ninja_shape_desc); /**< in C: SL_SIZE(sl_ninja_shape_desc) */
    /** A chunk compile of the tree for the motion walks (SL_NINJA_COMPILE_MOTION), which the shape draws in place
        of: it outlives the shape. */
    const sl_ninja_model* base;
    /** The motion's rows: row r is the base's r-th node, in the walk's order, without SL_NINJA_EVAL_SHAPE_SKIP, as the
        shape draw takes a row for each such node, drawn or not. Rows past those nodes are not read; nodes past the
        rows keep their records. Read only by the create. */
    const sl_ninja_shape_row* rows;
    uint32_t row_count; /**< rows in rows */
    uint32_t flags;     /**< SL_NINJA_MORPH_NORMALIZE, or 0 for normals drawn as the blend leaves them, as Ninja does */
} sl_ninja_shape_desc;

/** Makes a shape of desc's base and rows into *out: a morph of the base (sl_ninja_shape_morph) whose targets are the
    keys, each moving its row's node's writes from the base's records to the key's. Channels whose keys have the same
    frames share targets, one per key; the shape's weights at a frame (sl_ninja_shape_weights) are the two keys around
    it, so a draw of the morph at them draws each moved record at the blend Ninja's shape draw writes, the base's
    records weighing nothing. Writes of nodes with SL_NINJA_EVAL_SHAPE_SKIP and past the rows do not move. The shape
    reads nothing of the rows after the create.

    SL_OK; SL_ERROR_INVALID_ARGUMENT for a NULL desc or out, a desc of a size the kit does not know, a NULL or Ginja
    base, a base compiled for another walk than the motion walks, NULL rows with a row_count, NULL keys with a count or
    a key with NULL values, or flags other than SL_NINJA_MORPH_*; SL_ERROR_UNSUPPORTED for rows with no key, or with
    more targets than SL_MESH_MAX_MORPH_TARGETS, or a base with vertex chunks the compile skips
    (sl_ninja_model_counts.ignored_vertex_chunks), whose records the keys count too; SL_ERROR_NOT_INITIALIZED when the
    render module is stopped or the base has no core model; SL_ERROR_OUT_OF_MEMORY. *out is NULL on failure.
    Allocates. Game thread: it creates core resources. */
SL_API sl_result sl_ninja_shape_create(const sl_ninja_shape_desc* desc, sl_ninja_shape** out);
/** Releases a shape and its morph. NULL is ignored. Game thread. */
SL_API void sl_ninja_shape_destroy(sl_ninja_shape* shape);
/** The shape's morph, to draw (sl_ninja_chunk_desc.morph) and count (sl_ninja_morph_get_counts); it lives as long as
    the shape. NULL for a NULL shape. */
SL_API const sl_ninja_morph* sl_ninja_shape_morph(const sl_ninja_shape* shape);
/** Writes the shape's weights at frame into weights, up to capacity of them, as Ninja's shape draw finds the keys:
    of each channel's keys, the last at or before the frame's whole part, found by Ninja's halving search, at 1 less the
    rate, and the next, or the first after the last, at the rate, which is the frame's way from the one key to the
    next, or past the last key the frames past it, as Ninja's does. A frame below 0 or not finite is taken as 0. Every
    other target weighs 0. Returns the shape's targets, the weights a draw takes; 0 for a NULL shape. */
SL_API uint32_t sl_ninja_shape_weights(const sl_ninja_shape* shape, float frame, float* weights, uint32_t capacity);

/* ---- The chunk draw --------------------------------------------------------------------------------------------- */

/** What draws compiled chunk and Ginja models into core's frames: a material cache, and what a draw reuses. One per
    thread that records frames. */
typedef struct sl_ninja_draw sl_ninja_draw;

/** Creates a draw; NULL when out of memory. Allocates. Game thread. */
SL_API sl_ninja_draw* sl_ninja_draw_create(void);
/** Releases a draw and the materials it made: before core's render module stops. NULL is ignored. Game thread. */
SL_API void sl_ninja_draw_destroy(sl_ninja_draw* draw);
/** Starts a new frame for a draw: call it once per frame drawn. A material no draw has used for 30 frames is
    released (sl_material_cache_advance). NULL is ignored. Game thread. */
SL_API void sl_ninja_draw_advance(sl_ninja_draw* draw);

/** sl_ninja_chunk_desc.pass: the strips of the opaque pass, those Ginja's blend and depth mode leaves unblended, as
    the draw's flag 1 picks them; textured strips it marks blended are left out. */
#define SL_NINJA_PASS_OPAQUE 0x1u
/** The blended pass, as flag 2 picks it: textured strips marked unblended are left out. With both bits, the opaque
    pass. A pass leaves out no strip of a 0x40 chunk, which the console's draws do not check. */
#define SL_NINJA_PASS_BLENDED 0x2u

/** sl_ninja_chunk_desc.flags, the render flags Ginja's chunk draw reads (model_render_flags in PSO), each the bit it
    reads: a blended texture's alpha keeps depth writes on, as a CMPR texture's does (set_chunk_blend_depth_mode). */
#define SL_NINJA_DRAW_ALPHA 0x1u
/** A material chunk with a diffuse colour sets material_color, not its own, as the channel's material colour; and
    material_color's alpha other than 1 makes a blended strip not opaque. */
#define SL_NINJA_DRAW_MATERIAL_COLOR 0x10u
/** Without SL_NINJA_DRAW_MATERIAL_COLOR: the chunk's colour plus material_color; and material_color's alpha other than
    0 makes a blended strip not opaque. */
#define SL_NINJA_DRAW_MATERIAL_ADD 0x20u
#define SL_NINJA_DRAW_NO_DEPTH_WRITE 0x400u /**< no strip writes depth */
/** Each strip's flags are its header's through and_mask and or_mask: its lighting, blending and path. */
#define SL_NINJA_DRAW_MASK 0x800u
/** Ginja's draw only: every blend parameter reads as blend_override (set_color_blend_mode's word), and an
    SL_NINJA_DRAW_ALPHA draw's secondary records set their depth and alpha test from the material color. */
#define SL_NINJA_DRAW_BLEND_OVERRIDE 0x8000u
/** The game adds TEV stages and texture generators to textured strips: the kit draws them without, and counts them;
    Ginja's draw adds those sl_ninja_ginja_desc gives. */
#define SL_NINJA_DRAW_EXTRA_STAGES 0x80000u
/** The environment matrix is the draw's own: s = 0.5 - x / 2 and t = 0.5 - y / 2 of the normal in eye space. Without
    it, sl_ninja_chunk_desc.environment. */
#define SL_NINJA_DRAW_ENVIRONMENT 0x100000u
/** A blended strip that keeps depth writes for its texture's alpha tests alpha against 0, not alpha_reference. */
#define SL_NINJA_DRAW_ALPHA_REFERENCE_ZERO 0x200000u
/** A CMPR texture keeps depth writes on only with SL_NINJA_TEXTURE_ALPHA. */
#define SL_NINJA_DRAW_CMPR_ALPHA_FLAG 0x400000u
/** Ginja's draw only: every record draws over what is drawn, without writing depth, its blend and alpha test left as
    the draw before it set them. */
#define SL_NINJA_DRAW_DEPTH_ALWAYS 0x800000u
/** Outside the shadow pass, every blended strip writes depth and tests alpha against alpha_reference. */
#define SL_NINJA_DRAW_BLEND_DEPTH 0x1000000u

/** sl_ninja_chunk_desc.ginja_flags: the shadow pass (Ginja's draw flag 2): no fog, a material chunk sets the material
    colour 0, 0, 0, 127, and SL_NINJA_DRAW_BLEND_DEPTH is off. */
#define SL_NINJA_GINJA_SHADOW 0x2u
/** sl_ninja_ginja_desc.ginja_flags, Ginja's draw only and the kit's own bit, not one of the game's: the model is drawn
    through Ginja's model queue, as draw_ginja_object and draw_ginja_model_with_motion draw a tree
    (queue_model_draw_matrix, draw_queued_models). Each node's normals take its matrix itself, a motion walk's too;
    with SL_NINJA_DRAW_ENVIRONMENT, texture matrix 4 is each node's own environment matrix, a motion walk's too; and
    the draw ends as its last record left GX, without end_ginja_model_draw's reset. A static walk's draw is the same
    with it or without it. */
#define SL_NINJA_GINJA_QUEUED 0x10000u

/** A texture of the list a model's texture chunks index, as the game bound it. */
typedef struct sl_ninja_draw_texture {
    sl_texture texture;         /**< 0: none, and a strip that names it is not drawn */
    sl_ninja_texture_info info; /**< its format and flags, which the blend and depth mode read */
} sl_ninja_draw_texture;

/** What the console's GX state holds where a draw begins and ends, in place of the chunks a tree has not read yet:
    Ginja keeps it from one draw to the next. */
typedef struct sl_ninja_draw_state {
    uint8_t material[4];     /**< the lighting channel's material colour, RGBA */
    uint16_t blend;          /**< the last blend bits, a chunk header's 0x3F00 */
    uint8_t alpha_reference; /**< the alpha test's reference, alpha > reference kept */
    uint8_t reserved;        /**< 0 */
    int32_t texture;         /**< the bound texture's index in the list, -1 for none */
    uint8_t wrap_s;          /**< its s wrap, sl_gx_wrap */
    uint8_t wrap_t;          /**< its t wrap, sl_gx_wrap */
    uint8_t reserved1[2];    /**< 0 */
} sl_ninja_draw_state;

/** sl_ninja_uv_offset.flags: the write also cleared the clamp of the texture chunks it met, as scroll_chunk_plist_uvs
    does: every strip whose texture one of them set repeats where it clamped, or mirrors where the chunk also has the
    flip bit. A chunk draw's alone: a Ginja draw ignores it, since a Ginja write of wraps is a
    sl_ninja_texture_write. */
#define SL_NINJA_UV_UNCLAMP 0x1u
/** sl_ninja_uv_offset.flags: this tick's change is a jump, not a scroll, and is shown unblended (SL_XFORM_SNAP). A
    sum that wraps around needs none where the texture repeats or mirrors: the move is a texture matrix's
    translation, which core blends the short way (sl_draw_desc.texture_xforms). */
#define SL_NINJA_UV_SNAP 0x2u

/** A move of a model's texture coordinates, given to a draw in place of the game's write to the model's data: the
    game's function that adds a step to stored coordinates (scroll_chunk_plist_uvs, scroll_ginja_mesh_uvs) becomes a
    sum the port keeps, and the draw moves the sections the write reaches through their texture transforms. The model
    is never read again and no byte of it changes.

    s and t are the steps' sum in the stored coordinates' own units, wrapped as the console's 16-bit coordinates wrap
    (a chunk's 1 / 256 or 1 / 4096 of a texture after its strip type, a Ginja array's 2^-fraction of its vertex
    format). The console wraps each vertex's own sum; the draw moves every vertex by the wrapped sum of the steps,
    which is the same picture under a repeating or mirrored wrap wherever 65536 units are an even count of textures,
    and has no frame in which a triangle spans the wrap.

    One entry stands for the writes of one model: node is any node whose model it is, and every node of the tree that
    draws the same model (the same address in the source) follows, as on the console, where they share its bytes.
    Entries of several nodes of one model sum like several of one node, so a port gives one a write.

    A chunk draw moves the strip chunks of types 0x41 and 0x42 without user words that follow a type 8 texture chunk
    of index texture in the model's polygon list, the strips the console's walk rewrites, whichever node draws them:
    a list cached by a cache chunk belongs to the model that cached it. Strips drawn with coordinates made from
    normals are not moved. A write to another chunk than those is not drawn: the console corrupts its words.

    A Ginja draw moves the sections that read their texture coordinates 0 from an array the model lists as
    coordinates 0 or 1 (attributes 5 and 6), when they are 16-bit pairs read by index, through each generator that
    reads coordinates 0 through a matrix; it reads no texture. An array two models list follows the writes of both.
    The console moves a count of 4-byte entries the model states: the draw moves the array as a whole. */
typedef struct sl_ninja_uv_offset {
    uint32_t node;   /**< a node whose model the game wrote, in the model's order */
    int32_t texture; /**< a chunk draw: the texture index the write names, 0 to 0x1FFF; a Ginja draw: ignored */
    int16_t s;       /**< the s steps' sum */
    int16_t t;       /**< the t steps' sum */
    uint32_t flags;  /**< SL_NINJA_UV_* */
} sl_ninja_uv_offset;

/** A write of a chunk model's polygon list, given to a draw in place of the game's: the bytes the game's code stored
    in the list, such as a material's colour for a flash or a fade, kept by the port as a value. The model is never
    read again and no byte of it changes.

    offset is bytes[0]'s from the start of the polygon list of node's model, as the game addresses it, and bytes are
    what the list holds there now, in its own order, the console's; a byte mask leaves out keeps the compile's. One
    entry stands for writes of one model, as an sl_ninja_uv_offset does: every node that draws the same model follows,
    and a list a cache chunk cached belongs to the model that cached it. A later entry wins over an earlier one at the
    same byte.

    A draw follows what the console's draw (dispatch_chunk_polygon_list) reads of the list:
    - the diffuse colour of the material chunk each strip and the draw's end take theirs from, its four bytes, under
      SL_NINJA_DRAW_MATERIAL_COLOR and SL_NINJA_DRAW_MATERIAL_ADD as the compiled colour is;
    - the blend bits of the chunk that set each strip's blend, a material or blend chunk (its first byte's 0x3F);
    - each strip chunk's flags (its first byte), before the desc's masks, where the strips of its section keep the
      same flags: the lighting, the blend under the UA flag and the path, a path as a mask's (path_changes);
    - the clamp and flip bits of the texture chunk that set each strip's texture (its first byte).
    A material chunk's ambient and specular colours change nothing, as the console's draw reads neither. Any other
    byte, such as a chunk's type or size, a texture's index or a strip's indices, the flags of strips of one section
    that the writes make differ, a strip's flags that light it where the compile kept no normals (an unlit strip's),
    or a byte of a model no node draws, is not drawn and is counted (sl_ninja_chunk_result.unfollowed_writes).
    Sections end where strips take their state from other chunks, so that a write never splits one. */
typedef struct sl_ninja_list_write {
    uint32_t node;       /**< a node whose model the game wrote, in the model's order */
    uint32_t offset;     /**< bytes[0]'s offset from the start of the model's polygon list */
    uint8_t bytes[4];    /**< the bytes the list holds, in its order */
    uint8_t mask;        /**< bit n: bytes[n] was written; 1 to 0xF */
    uint8_t reserved[3]; /**< 0 */
} sl_ninja_list_write;

/** One draw of a compiled chunk model. */
typedef struct sl_ninja_chunk_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_ninja_chunk_desc); /**< in C: SL_SIZE(sl_ninja_chunk_desc) */
    /** One matrix per model node, in its order: the console's, eye space from the node's, as sl_ninja_pose makes
        them with the view as root. */
    const sl_mat34* matrices;
    uint32_t matrix_count; /**< the model's nodes */
    /** The core view's view matrix, world to eye space, for core's transforms in world space; NULL is the identity,
        for a view whose world is eye space. */
    const sl_mat34* view;
    /** GX's texture matrix 4 without SL_NINJA_DRAW_ENVIRONMENT, which environment strips take their normals in eye
        space through; NULL is the identity. */
    const sl_mat34* environment;
    const sl_ninja_draw_texture* textures; /**< the list texture chunks index */
    uint32_t texture_count;                /**< entries in textures */
    /** GX's lights 0 to light_count - 1, a zero handle for one not set; at most 8 (SL_COMBINER_MAX_LIGHTS). */
    const sl_light* lights;
    uint32_t light_count;    /**< entries in lights */
    uint32_t light_mask;     /**< the lights lit strips take: bit n for light n */
    uint8_t ambient[4];      /**< the lighting channel's ambient colour, RGBA */
    float material_color[4]; /**< red, green, blue and alpha: what SL_NINJA_DRAW_MATERIAL_* set or add, 1 being 256 */
    uint8_t alpha_reference; /**< the reference blended strips test with */
    uint8_t cull;            /**< sl_gx_cull, as GX numbers it; SL_GX_CULL_ALL draws nothing */
    uint8_t fog;             /**< sl_fog, outside the shadow pass */
    uint8_t fog_range;       /**< 1: the fog's range adjustment */
    /** The fog's values (sl_combiner_params), the rest ignored; NULL: zeros. */
    const sl_combiner_params* params;
    uint32_t pass;             /**< SL_NINJA_PASS_*; 0: every strip */
    uint32_t flags;            /**< SL_NINJA_DRAW_* */
    uint32_t ginja_flags;      /**< SL_NINJA_GINJA_SHADOW; SL_NINJA_GINJA_QUEUED is the Ginja draw's alone */
    uint16_t and_mask;         /**< with SL_NINJA_DRAW_MASK: what each strip's header keeps */
    uint16_t or_mask;          /**< then what it sets */
    sl_ninja_draw_state start; /**< the state the draw begins with */
    /** The draw's identity, which its instance takes and its transforms and frame meshes are made from (sl_id_make);
        0, as for sl_frame_instance. */
    uint64_t id;
    /** The nodes the game's walk drew, a bit a node in the model's order: node n is bit n % 32 of word n / 32. A
        section of a node whose bit is 0 is left out (sl_ninja_chunk_result.hidden_sections), and its strips set none
        of the strip flags the draw follows from one strip to the next, as the console's walk runs no list of a node
        it does not draw; the material, blend and texture each strip and the draw's end take are the compile's, which
        ran every node's lists under SL_NINJA_COMPILE_ALL_NODES. A node left out still takes a matrix, which the
        vertices other nodes read of it are drawn by. NULL: every node, as a desc of the size before this field. */
    const uint32_t* drawn_nodes;
    /** What the instance's draws are (sl_instance_desc.cls): SL_DRAW_CLASS_UNKNOWN keeps the compile's, which is
        UNKNOWN. */
    sl_draw_class cls;
    /** SL_DRAW_* added to each of the instance's draws (sl_instance_desc.flags), as sl_frame_draw takes a draw's. */
    uint32_t draw_flags;
    /** A morph of the model (sl_ninja_morph_create, its base the model) drawn at morph_weights: weight n key n's. NULL:
        the model as compiled, as a desc of the size before this field. A renderer without SL_RENDER_FEATURE_MORPH
        draws the core meshes' vertices unmoved; the CPU sections, which the draw sums itself, move on every renderer,
        as frame captures move the core meshes'. */
    const sl_ninja_morph* morph;
    /** The keys' weights, each finite; a key past the count weighs 0. NULL only with a count of 0. */
    const float* morph_weights;
    uint32_t morph_weight_count; /**< at most the morph's keys; 0 without a morph */
    /** The moves of the model's texture coordinates the game's writes would have made, several of one node and
        texture summed. NULL with a count of 0: none, as a desc of the size before this field. */
    const sl_ninja_uv_offset* uv_offsets;
    uint32_t uv_offset_count; /**< entries in uv_offsets */
    /** The looping motion the game posed the nodes by: the frame it posed them at and the loop's length in frames,
        which each node's transform takes as its phase (sl_xform_set_phase), the view joint's excepted, so a loop
        that restarts holds its pose between the ticks at its wrap instead of blending back across the whole loop.
        motion_frames 0: no motion, as a desc of the size before these fields. */
    float motion_frame;
    float motion_frames; /**< 0, or finite and above 0; motion_frame finite */
    /** GX's swaps for stage 0, as GXSetTevSwapMode picked them of GXSetTevSwapModeTable's tables: swapped 1 reads the
        rasterized colour through ras_swap and the texture's sample through texture_swap, each the channel red, green,
        blue and alpha read, 0 red to 3 alpha, as sl_ninja_screen_state's. A swapped draw is a material of its own.
        swapped 0, or a desc of the size before these fields: each channel as itself, the tables not read. */
    uint8_t swapped;
    uint8_t ras_swap[4];     /**< with swapped, each 0 to 3 */
    uint8_t texture_swap[4]; /**< with swapped, each 0 to 3 */
    /** The game's writes of the model's polygon lists, in the order made (sl_ninja_list_write). NULL with a count of
        0: none, as a desc of the size before these fields. */
    const sl_ninja_list_write* list_writes;
    uint32_t list_write_count; /**< entries in list_writes */
} sl_ninja_chunk_desc;

/** What a draw did. */
typedef struct sl_ninja_chunk_result {
    uint32_t struct_size SL_SIZE_INIT(sl_ninja_chunk_result); /**< in C: SL_SIZE(sl_ninja_chunk_result) */
    uint32_t sections;                                        /**< sections drawn */
    uint32_t passed_over;      /**< sections the pass, or a cull of SL_GX_CULL_ALL, left out */
    uint32_t missing_textures; /**< sections not drawn: their texture has no entry in the list, or a zero handle */
    uint32_t extra_stages;     /**< textured sections drawn without the game's stages (SL_NINJA_DRAW_EXTRA_STAGES) */
    /** Sections drawn otherwise than the console would: their first strip's masked flags give it another path than
        the compile's, as the environment flag does, or lighting on a section the compile kept no normals for. Each is
        drawn with the compile's path, and such a section with the compile's lighting. */
    uint32_t path_changes;
    uint32_t cpu_vertices;   /**< vertices summed by the CPU, in frame meshes */
    sl_ninja_draw_state end; /**< the state the draw leaves, as Ginja's end of draw: its alpha reference is 0 */
    /** Sections not drawn because desc.drawn_nodes leaves their node out; a result of the size before this field is
        written without it. */
    uint32_t hidden_sections;
    /** Bytes of desc.list_writes the draw did not follow (sl_ninja_list_write); a result of the size before this
        field is written without it. */
    uint32_t unfollowed_writes;
} sl_ninja_chunk_result;

/** Records one draw of model, a compiled chunk model, in view as one core instance, as Ginja's chunk draw draws it
    (setup_model_draw_state, dispatch_chunk_polygon_list, set_chunk_blend_depth_mode, end_chunk_draw): each node
    joint's matrix is the view's inverse times the node's, each rest joint's that times its rest matrix's inverse,
    the view joint's the view's inverse; each section's lighting, combiner, blend, depth and alpha test as the strips'
    flags, the chunks before them and the desc set them, through a material the draw keeps; the sections the pass
    leaves out skipped, and those of the nodes drawn_nodes leaves out; each section the CPU sums made a frame mesh in
    eye space from the matrices; and the instance's class and flags desc.cls and draw_flags. With desc.morph, the
    instance is of the morph's core model at desc.morph_weights, and the CPU sections sum the writes moved by them.
    The draw has been tested on models built to the console's layout, not on a game's.

    A model with no sections records nothing and returns SL_OK, with the state the draw leaves.

    SL_OK, with result written when it is not NULL; SL_ERROR_INVALID_ARGUMENT for a NULL draw, frame, model or desc, a
    desc or result of a size the kit does not know, matrix_count other than the model's nodes, NULL matrices, NULL
    lights with a light_count, more than 8 lights, textures NULL with a count, a pass, flags or ginja_flags bit the kit
    does not know, a cull past SL_GX_CULL_ALL, a fog that is not an sl_fog, a fog_range past 1, a view with no
    inverse, a morph of another base, morph weights without a morph, NULL with a count, past the morph's keys or not
    finite, uv_offsets NULL with a count, or one of a node the model does not have or a flag the kit does not know,
    list_writes NULL with a count, or one of a node the model does not have, a mask of 0 or past 0xF, or reserved
    bytes not 0; SL_ERROR_NOT_INITIALIZED when the render module is stopped or the model has no core model, as when it
    was compiled with the module stopped; SL_ERROR_BUSY when the frame has no room for the draw's transforms or frame
    meshes; SL_ERROR_OUT_OF_MEMORY; and what sl_frame_instance returns. Allocates. Game thread. */
SL_API sl_result sl_ninja_draw_chunk(sl_ninja_draw* draw, sl_frame* frame, sl_view view, const sl_ninja_model* model,
                                     const sl_ninja_chunk_desc* desc, sl_ninja_chunk_result* result);

/* ---- The Ginja compile and draw --------------------------------------------------------------------------------- */

/** Compiles the Ginja models of the tree whose root NJS_OBJECT is at address, read through source, into a model at
    *out; with SL_NINJA_COMPILE_MODEL, the one Ginja model at address. A Ginja model, 0x14 bytes, points at its vertex
    arrays, a list ended by attribute 0xFF, and at two lists of draw records, the primary and the secondary: each
    record a display list and the parameters Ginja applies before it (apply_ginja_material_params), from the vertex
    formats and descriptor to the lighting channels, blend word, material colour, textures, TEV orders and texture
    generators. The tree is walked as sl_ninja_compile_chunk walks it. Each of the console's draws that runs other
    records (both lists or the primary, the secondary alone, the shadow pass's primary) is followed once: its
    parameters kept from one model to the next, as Ginja's cache keeps them through a draw, and each record's display
    list decoded once under the vertex state they and the model's arrays set. Its triangles are welded in the space of
    the node, with positions, normals (binormals and tangents with them), color 0 and texture coordinates 0, the
    attributes Ginja's descriptor sets. The model, records and parameters are read in the source's byte order, the
    display lists and vertex arrays big-endian, as GX reads them. A format word sets its fields as the retail SDK's
    SETVAT does, a fraction wider than its field spilling into the fields above it. The model is pure data until it
    is released, and owns a core mesh for each set of attributes its lists draw with, and one core model, when core's
    render module is running and it has a section to draw. Its counts, those of the draw that runs both lists, say
    what it left out.

    SL_OK; SL_ERROR_INVALID_ARGUMENT for NULL out, a NULL source or one of a size the kit does not know, address 0, or
    flags other than SL_NINJA_COMPILE_*; SL_ERROR_NOT_FOUND when the root's bytes cannot be read;
    SL_ERROR_OUT_OF_MEMORY. *out is NULL on failure. Allocates. Game thread: it creates core resources. */
SL_API sl_result sl_ninja_compile_ginja(const sl_ninja_source* source, uint32_t address, uint32_t flags,
                                        sl_ninja_model** out);

/** sl_ninja_ginja_desc.lists, Ginja's list mask (set_ginja_draw_list_mask): the primary records, and the secondary
    records the blend and depth mode does not leave to the blended pass; under SL_NINJA_GINJA_SHADOW, the primary
    records alone. */
#define SL_NINJA_LISTS_PRIMARY 0x1u
/** The secondary records, but for those of a CMPR texture with SL_NINJA_TEXTURE_ALPHA that blend by its alpha, which
    the primary mask draws; under SL_NINJA_GINJA_SHADOW, none. With both bits, every record of both lists. */
#define SL_NINJA_LISTS_SECONDARY 0x2u

/** What the console's GX state and Ginja's cache hold where a Ginja draw begins and ends: what a record reads that
    no record before it in the draw set. */
typedef struct sl_ninja_ginja_state {
    uint8_t material[4];        /**< COLOR0A0's material colour register, RGBA */
    int32_t texture;            /**< the cache's texture: its index in the list, -1 for none */
    uint8_t texture_map;        /**< the texture map it is bound to, 0 to 3 */
    uint8_t wrap_s;             /**< its s wrap, sl_gx_wrap */
    uint8_t wrap_t;             /**< its t wrap, sl_gx_wrap */
    uint8_t textured;           /**< the cache's texture generator count, which picks the blend and depth mode */
    uint16_t blend;             /**< the cache's blend word: mode, factors and logic op, as set_color_blend_mode */
    uint8_t blend_mode;         /**< GX's blend mode, sl_gx_blend_mode */
    uint8_t blend_source;       /**< its source factor, sl_gx_blend_factor */
    uint8_t blend_destination;  /**< its destination factor, sl_gx_blend_factor */
    uint8_t logic_op;           /**< its logic op, sl_gx_logic_op */
    uint8_t depth_test;         /**< 1: depth tested */
    uint8_t depth_compare;      /**< the depth test's compare, sl_gx_compare */
    uint8_t depth_write;        /**< 1: depth written */
    uint8_t early_depth;        /**< 1: depth tested before texturing, GXSetZCompLoc(GX_TRUE) */
    uint8_t alpha_compare[2];   /**< the alpha test's compares, sl_gx_compare */
    uint8_t alpha_reference[2]; /**< their references */
    uint8_t alpha_op;           /**< how they combine, sl_gx_alpha_op */
    uint8_t reserved;           /**< 0 */
} sl_ninja_ginja_state;

/** Writes GXInit's state into out: blend NONE of SRCALPHA and INVSRCALPHA with CLEAR, depth tested LEQUAL, written
    and early, the alpha test ALWAYS and ALWAYS, a white material colour, no texture (map 0, both wraps REPEAT) and a
    blend word and generator count of 0, as Ginja's cache starts. NULL is ignored. */
SL_API void sl_ninja_ginja_state_default(sl_ninja_ginja_state* out);

/** GXSetTevOp's modes, as GX numbers them: what a TEV stage makes of its texture and the colour before it, the
    rasterized colour at stage 0 and the stage before's after it. */
typedef enum sl_ninja_tev_mode {
    SL_NINJA_TEV_MODULATE = 0, /**< the texture times the colour before, alpha too */
    SL_NINJA_TEV_DECAL = 1,    /**< the texture over the colour before by the texture's alpha; the alpha before */
    SL_NINJA_TEV_BLEND = 2,    /**< the colour before towards white by the texture's colour; alpha as MODULATE */
    SL_NINJA_TEV_REPLACE = 3,  /**< the texture, alpha too */
    SL_NINJA_TEV_PASSCLR = 4   /**< the colour before, alpha too */
} sl_ninja_tev_mode;

/** A TEV stage as the game set it with GXSetTevOrder and GXSetTevOp, outside a Ginja draw. */
typedef struct sl_ninja_ginja_stage {
    uint8_t stage;       /**< GX_TEVSTAGE0 to GX_TEVSTAGE15: 0 to 15 */
    uint8_t texcoord;    /**< GX_TEXCOORD0 to GX_TEXCOORD7: 0 to 7, or 0xFF, GX_TEXCOORD_NULL */
    uint8_t texture_map; /**< GX_TEXMAP0 to GX_TEXMAP7: 0 to 7, or 0xFF, GX_TEXMAP_NULL for none */
    /** The rasterized colour it reads, GXChannelID as GX numbers it: GX_COLOR0 0 to GX_ALPHA_BUMPN 8 (sl_gx_channel),
        or 0xFF, GX_COLOR_NULL, which reads 0. */
    uint8_t channel;
    uint8_t mode;        /**< sl_ninja_tev_mode */
    uint8_t reserved[3]; /**< 0 */
    /** The texture the game loaded at texture_map, sampled as given; a zero handle where it loaded none. */
    sl_texture_binding texture;
} sl_ninja_ginja_stage;

/** A texture coordinate generator as the game set it with GXSetTexCoordGen, outside a Ginja draw: its arguments as GX
    numbers them. */
typedef struct sl_ninja_ginja_texgen {
    uint8_t texcoord; /**< GX_TEXCOORD0 to GX_TEXCOORD7: 0 to 7 */
    uint8_t function; /**< GXTexGenType: GX_TG_MTX3x4 0, GX_TG_MTX2x4 1, GX_TG_BUMP0 to 7 2 to 9, GX_TG_SRTG 10 */
    /** GXTexGenSrc: GX_TG_POS 0, GX_TG_NRM 1, GX_TG_BINRM 2, GX_TG_TANGENT 3, GX_TG_TEX0 to 7 4 to 11,
        GX_TG_TEXCOORD0 to 6 12 to 18, GX_TG_COLOR0 19 and GX_TG_COLOR1 20. */
    uint8_t source;
    uint8_t matrix; /**< GX_TEXMTX0 to GX_TEXMTX9: 30 to 57 in steps of 3, or GX_IDENTITY, 60 */
} sl_ninja_ginja_texgen;

/** An indirect texture stage as the game set it with GXSetIndTexOrder and GXSetIndTexCoordScale: its arguments as GX
    numbers them, and the texture its map holds. */
typedef struct sl_ninja_indirect_stage {
    uint8_t texcoord;    /**< GX_TEXCOORD0 to GX_TEXCOORD7: 0 to 7 */
    uint8_t texture_map; /**< GX_TEXMAP0 to GX_TEXMAP7: 0 to 7 */
    /** GXIndTexScale of the s coordinates: GX_ITS_1 0 to GX_ITS_256 8, which divide them by 2 to it. */
    uint8_t scale_s;
    uint8_t scale_t;     /**< of the t coordinates, the same way */
    uint8_t reserved[4]; /**< 0 */
    /** The texture the game loaded at texture_map, sampled as given; a zero handle where it loaded none. */
    sl_texture_binding texture;
} sl_ninja_indirect_stage;

/** A TEV stage's use of an indirect stage, as the game set it with GXSetTevIndirect or the calls made of it
    (GXSetTevIndWarp, GXSetTevIndTile, GXSetTevIndRepeat, GXSetTevDirect and the rest): its arguments as GX numbers
    them, which core's numbers equal (sl_combiner_stage_indirect). GXSetTevDirect's, all zero, is a stage's use of
    none. */
typedef struct sl_ninja_tev_indirect {
    uint8_t stage;     /**< GX_TEVSTAGE0 to GX_TEVSTAGE15: 0 to 15 */
    uint8_t ind_stage; /**< GX_INDTEXSTAGE0 to GX_INDTEXSTAGE3: 0 to 3 */
    uint8_t format;    /**< GXIndTexFormat: GX_ITF_8 0 to GX_ITF_3 3 (sl_indirect_format) */
    uint8_t bias;      /**< GXIndTexBiasSel: GX_ITB_NONE 0 to GX_ITB_STU 7 (sl_indirect_bias) */
    /** GXIndTexMtxID: GX_ITM_OFF 0, GX_ITM_0 to GX_ITM_2 1 to 3, GX_ITM_S0 to GX_ITM_S2 5 to 7 and GX_ITM_T0 to
        GX_ITM_T2 9 to 11 (sl_indirect_matrix). */
    uint8_t matrix;
    uint8_t wrap_s;   /**< GXIndTexWrap of s: GX_ITW_OFF 0 to GX_ITW_0 6 (sl_indirect_wrap) */
    uint8_t wrap_t;   /**< of t, the same way */
    uint8_t add_prev; /**< 1: the previous stage's coordinates are added */
    /** 1: the level of detail from the coordinates before their offset; 0, from those after it, is drawn as 1, as core
        draws every stage. */
    uint8_t utc_lod;
    uint8_t bump_alpha;  /**< GXIndTexAlphaSel: GX_ITBA_OFF 0 to GX_ITBA_U 3 (sl_indirect_alpha) */
    uint8_t reserved[2]; /**< 0 */
} sl_ninja_tev_indirect;

/** sl_ninja_texture_write.flags: the write set the texture index of the record's texture parameters
    (set_ginja_model_texture_slot). */
#define SL_NINJA_TEXTURE_WRITE_INDEX 0x1u
/** sl_ninja_texture_write.flags: the write set both wraps of the record's texture parameters to repeat
    (scroll_ginja_mesh_uvs with its rewrite). */
#define SL_NINJA_TEXTURE_WRITE_REPEAT 0x2u

/** A write to the texture parameters of one draw record of a Ginja model, given to a draw in place of the game's
    write to the model's data: every section whose texture a texture parameter of that record bound, of that record
    or a later one, draws with the index or the wraps the write set. The compile kept, for each texture map of each
    record, the record whose parameter bound it, counting a parameter Ginja's cache passes over as equal to the one
    before it, since the map then holds that parameter's value too. Several writes of one record apply in the desc's
    order. node is any node whose model the game wrote: every node that draws the same model follows, as with
    sl_ninja_uv_offset. A record the model does not have, or one without a texture parameter, changes nothing. */
typedef struct sl_ninja_texture_write {
    uint32_t node;    /**< a node whose model the game wrote, in the model's order */
    uint32_t record;  /**< the record: its list (0 primary, 1 secondary) << 16 | its index in the list */
    uint32_t flags;   /**< SL_NINJA_TEXTURE_WRITE_* */
    uint32_t texture; /**< with SL_NINJA_TEXTURE_WRITE_INDEX: the index the write set, 0 to 0x1FFF; else 0 */
} sl_ninja_texture_write;

/** One draw of a compiled Ginja model. */
typedef struct sl_ninja_ginja_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_ninja_ginja_desc); /**< in C: SL_SIZE(sl_ninja_ginja_desc) */
    /** One matrix per model node, in its order: the console's, eye space from the node's, as sl_ninja_pose makes
        them with the view as root. */
    const sl_mat34* matrices;
    uint32_t matrix_count; /**< the model's nodes */
    /** The core view's view matrix, world to eye space, for core's transforms in world space; NULL is the identity,
        for a view whose world is eye space. */
    const sl_mat34* view;
    /** GX's texture matrices 0 to texture_matrix_count - 1, which texture generators name, as the game loaded them;
        those past the count are the identity. With SL_NINJA_DRAW_ENVIRONMENT, matrix 4 of a static walk's, an
        SL_NINJA_COMPILE_MODEL model's or an SL_NINJA_GINJA_QUEUED draw is each node's own, as Ginja loads it. */
    const sl_mat34* texture_matrices;
    uint32_t texture_matrix_count;         /**< at most 10 */
    const sl_ninja_draw_texture* textures; /**< the list texture parameters index */
    uint32_t texture_count;                /**< entries in textures */
    /** GX's lights 0 to light_count - 1, a zero handle for one not set; at most 8 (SL_COMBINER_MAX_LIGHTS). */
    const sl_light* lights;
    uint32_t light_count;    /**< entries in lights */
    uint32_t light_mask;     /**< the lights lit channels take: bit n for light n */
    uint8_t ambient[2][4];   /**< the two lighting channels' ambient colours, RGBA */
    uint8_t material1[4];    /**< COLOR1A1's material colour register, which no parameter sets */
    float material_color[4]; /**< red, green, blue and alpha: what SL_NINJA_DRAW_MATERIAL_* set or add, 1 being 256 */
    uint8_t alpha_reference; /**< the reference records test alpha with where Ginja's mode reads it */
    uint8_t cull;            /**< sl_gx_cull, as GX numbers it; SL_GX_CULL_ALL draws nothing */
    uint8_t fog;             /**< sl_fog, outside the shadow pass */
    uint8_t fog_range;       /**< 1: the fog's range adjustment */
    /** The fog's values (sl_combiner_params), the rest ignored; NULL: zeros. */
    const sl_combiner_params* params;
    uint32_t lists; /**< SL_NINJA_LISTS_*; 0 draws nothing */
    /** SL_NINJA_DRAW_* that Ginja's draw reads: ALPHA, MATERIAL_COLOR, MATERIAL_ADD, NO_DEPTH_WRITE, BLEND_OVERRIDE,
        EXTRA_STAGES, ENVIRONMENT, DEPTH_ALWAYS and BLEND_DEPTH, as sl_ninja_draw_ginja reads them. */
    uint32_t flags;
    uint32_t ginja_flags;       /**< SL_NINJA_GINJA_SHADOW and SL_NINJA_GINJA_QUEUED */
    uint16_t blend_override;    /**< the blend word of SL_NINJA_DRAW_BLEND_OVERRIDE; the console boots with 0x250F */
    uint16_t reserved;          /**< 0 */
    sl_ninja_ginja_state start; /**< the state the draw begins with */
    /** The draw's identity, which its instance takes and its transforms are made from (sl_id_make); 0, as for
        sl_frame_instance. */
    uint64_t id;
    /** The nodes the game's walk drew, as sl_ninja_chunk_desc.drawn_nodes gives them: the records of a node whose bit
        is 0 draw nothing (sl_ninja_ginja_result.hidden_sections) and set nothing of GX's blend, depth and alpha
        state the draw follows. NULL: every node. */
    const uint32_t* drawn_nodes;
    sl_draw_class cls;   /**< as sl_ninja_chunk_desc.cls */
    uint32_t draw_flags; /**< as sl_ninja_chunk_desc.draw_flags */
    /** With SL_NINJA_DRAW_EXTRA_STAGES, the TEV stages and texture generators the game adds after each record's, as
        Ginja's post counts add them (set_ginja_post_tev_stage_count and set_ginja_post_texgen_count): every record
        that sets its counts draws extra_stage_count more stages and extra_texgen_count more generators, which read
        stages and texgens. 0 and 0, or a record they would take past 16 stages or 8 generators: the record draws
        without them (sl_ninja_ginja_result.extra_stages). At most 15. */
    uint8_t extra_stage_count;
    uint8_t extra_texgen_count; /**< at most 8 */
    uint16_t reserved2;         /**< 0 */
    /** GX's TEV stages as the game set them before the draw, each stage at most once: a record's stage that neither
        its parameters nor those before it in the draw set reads the one given here, and a stage given none reads
        GXInit's, PASSCLR of COLOR0A0. A stage's texture is the one its texture map holds: a texture parameter's of the
        draw where one bound that map, else a given stage's texture of that map, else desc.start's. NULL: none. */
    const sl_ninja_ginja_stage* stages;
    uint32_t stage_count; /**< entries in stages, at most 16 */
    /** GX's texture generators as the game set them before the draw, each coordinate at most once, read as stages
        are: one given none is GXInit's, GX_TG_MTX2x4 of its own coordinates through GX_IDENTITY. NULL: none. */
    const sl_ninja_ginja_texgen* texgens;
    uint32_t texgen_count; /**< entries in texgens, at most 8 */
    /** The moves of the model's texture coordinates the game's writes would have made, as
        sl_ninja_chunk_desc.uv_offsets; several of one node sum. NULL with a count of 0: none, as a desc of the size
        before this field. */
    const sl_ninja_uv_offset* uv_offsets;
    uint32_t uv_offset_count; /**< entries in uv_offsets */
    /** The game's writes to records' texture parameters. NULL with a count of 0: none. */
    const sl_ninja_texture_write* texture_writes;
    uint32_t texture_write_count; /**< entries in texture_writes */
    /** The looping motion the game posed the nodes by, as sl_ninja_chunk_desc.motion_frame gives it: each node's
        transform takes it as its phase. motion_frames 0: no motion, as a desc of the size before these fields. */
    float motion_frame;
    float motion_frames; /**< 0, or finite and above 0; motion_frame finite */
    /** Stage 0's swaps, as sl_ninja_chunk_desc.swapped gives them: the record's first stage reads through them.
        swapped 0, or a desc of the size before these fields: no swap. */
    uint8_t swapped;
    uint8_t ras_swap[4];     /**< with swapped, each 0 to 3 */
    uint8_t texture_swap[4]; /**< with swapped, each 0 to 3 */
    /** GX's indirect stages as the game set them before the draw, entry n GX_INDTEXSTAGEn, which no record's
        parameters change: indirect_count entries, read as sl_ninja_screen_tev.indirects are. A texture map an
        indirect stage reads holds what a record's stage reads there: a texture parameter's of the draw where one bound
        it, else a given stage's texture of that map, else the first indirect stage's of it, else desc.start's; one
        with no texture leaves the record undrawn (sl_ninja_ginja_result.missing_textures). NULL only with a count of
        0, which is GXSetNumIndStages(0), as a desc of the size before these fields. */
    const sl_ninja_indirect_stage* indirects;
    uint32_t indirect_count; /**< GXSetNumIndStages: 0 to 4 */
    /** The stages' uses of indirect stages, each stage at most once: a record's stage n, its own or one the extra
        counts add, takes the use given for stage n, and GXSetTevDirect's where none is given. A record whose stages
        take no use, or a draw with no indirect stage, draws as without these fields. NULL only with no entries. */
    const sl_ninja_tev_indirect* stage_indirects;
    uint32_t stage_indirect_count; /**< entries in stage_indirects, at most 16 */
    /** GXSetIndTexMtx's matrices 0 to 2, as sl_ninja_screen_tev.indirect_matrices: each entry taken to 1024ths as
        GXSetIndTexMtx takes it, truncated, in signed 11 bits. */
    float indirect_matrices[3][2][3];
    int8_t indirect_scale_exp[3]; /**< their scale exponents, each -17 to 14 */
    uint8_t reserved3;            /**< 0 */
    /** The size in texels of the texture each given stage's or indirect stage's map holds, width then height, as its
        GXTexObj gives it; 0 and 0: not given. A record that takes a use of an indirect stage has its coordinates
        scaled as GX scales them, by the size of the map the last stage reading them reads, else the last indirect
        stage's: a texture parameter's texture by its sl_ninja_texture_info, a given map's by its size here, and
        coordinates whose map's size is not given by the size of the texture each read samples, as every other
        record's are. */
    uint16_t map_sizes[8][2];
} sl_ninja_ginja_desc;

/** What a Ginja draw did. */
typedef struct sl_ninja_ginja_result {
    uint32_t struct_size SL_SIZE_INIT(sl_ninja_ginja_result); /**< in C: SL_SIZE(sl_ninja_ginja_result) */
    uint32_t sections;                                        /**< sections drawn */
    /** Sections the lists' blend and depth mode left out, as Ginja skips a record's display list, those whose depth
        test passes nothing (SL_GX_NEVER), and every section under a cull of SL_GX_CULL_ALL. A section that would
        change nothing, keeping the target's colour without writing depth, is left out and not counted. */
    uint32_t passed_over;
    /** Sections not drawn: a texture map their stages sample has no texture in the list, or a zero handle. */
    uint32_t missing_textures;
    /** Sections drawn under SL_NINJA_DRAW_EXTRA_STAGES without the stages and generators the game adds there: the
        desc gives no extra counts, or the record's would pass 16 stages or 8 generators with them. */
    uint32_t extra_stages;
    /** Sections drawn with a blend close to a logic op core has no exact write for, as Dolphin draws logic ops on
        hosts without them: AND, REVAND, INVAND, XOR, OR, NOR, EQUIV, REVOR, INVOR or NAND. CLEAR, COPY, INVCOPY, SET
        and INV are drawn exactly, and NOOP as no colour write. */
    uint32_t logic_blends;
    sl_ninja_ginja_state end; /**< the state the draw leaves */
    /** Sections not drawn because desc.drawn_nodes leaves their node out, as sl_ninja_chunk_result's. */
    uint32_t hidden_sections;
    /** Sections drawn under SL_NINJA_DRAW_EXTRA_STAGES with the desc's extra stages and generators added. */
    uint32_t extra_drawn;
} sl_ninja_ginja_result;

/** Records one draw of model, a compiled Ginja model, in view as one core instance, as Ginja's draw draws it
    (draw_ginja_object, draw_ginja_motion or draw_ginja_model, after the model's compile flags, or
    draw_ginja_model_with_motion with SL_NINJA_GINJA_QUEUED; draw_ginja_model_lists, apply_ginja_material_params):
    each node joint's matrix is the view's inverse times the node's, and a motion walk's normals take the inverse
    transpose of the node's matrix, as Ginja loads them, but the matrix itself through the queue. Each record's
    sections draw with its lighting channels, TEV stages (PASSCLR or MODULATE of the rasterized color, with the
    stage's texture, or a stage desc.stages gives), texture generators, textures, blend, depth and alpha test, as its
    parameters, the records before it, desc.start, desc.stages, desc.texgens and the flags set them, through
    materials the draw keeps:

    - SL_NINJA_DRAW_BLEND_OVERRIDE: every blend parameter reads as blend_override;
    - SL_NINJA_DRAW_MATERIAL_COLOR and SL_NINJA_DRAW_MATERIAL_ADD: the material colour parameter, and the alpha of
      a blended record of SL_NINJA_DRAW_ALPHA with SL_NINJA_DRAW_BLEND_OVERRIDE;
    - SL_NINJA_DRAW_NO_DEPTH_WRITE: textured records draw without depth writes, tested LEQUAL;
    - SL_NINJA_DRAW_DEPTH_ALWAYS: every record draws over what is drawn, without writing depth, its blend and alpha
      test as the state before it left them;
    - SL_NINJA_DRAW_BLEND_DEPTH: outside the shadow pass, blended textured records write depth and test alpha
      against alpha_reference;
    - SL_NINJA_DRAW_ENVIRONMENT: texture matrix 4 of a static walk's, a single model's or a queued draw's node is
      the inverse transpose of its matrix, scaled by -0.5 and moved by 0.5 in s and t;
    - SL_NINJA_DRAW_EXTRA_STAGES: the game's own stages and generators after each record's, desc.extra_stage_count
      and extra_texgen_count of them, read from desc.stages and texgens; without counts the kit leaves them out and
      counts them.

    A record whose stages take a use of desc's indirect stages (desc.stage_indirects) offsets those stages'
    coordinates by its lookups, as core's combiner does (sl_combiner_stage), with the indirect matrices.

    Every record of the lists runs its parameters; a record whose display list Ginja skips draws nothing. A texture
    parameter binds its texture to its map, sampled as Ginja binds it (sl_ninja_sampler), and a map no parameter of
    the draw bound is desc.start's texture when its map is that one. Fog is off in the shadow pass, where both
    lighting channels are unlit, from the registers. With both list bits, a record the mode skips is drawn anyway, in
    the blend and depth the records before it left, as Ginja draws both lists. A motion walk's or a single model's
    draw without SL_NINJA_DRAW_ALPHA ends as end_ginja_model_draw resets GX: depth tested LESS, written and early, the
    alpha test GREATER than 0; a static walk's or a queued draw's ends as its last record left it, as the console's
    does. A node matrix with no inverse gives a motion walk zero normals, and an environment matrix that maps every
    normal to (0.5, 0.5). The records of the nodes drawn_nodes leaves out run nothing, and the instance takes desc.cls
    and draw_flags. The draw has been tested on models built to the console's layout, not on a game's.

    A model with no sections records nothing and returns SL_OK, with the state the draw leaves.

    SL_OK, with result written when it is not NULL; SL_ERROR_INVALID_ARGUMENT for a NULL draw, frame, model or desc, a
    model a chunk compile made, a desc or result of a size the kit does not know, matrix_count other than the model's
    nodes, NULL matrices, NULL texture_matrices with a count or more than 10, NULL lights with a light_count, more
    than 8 lights, textures NULL with a count, lists, flags or ginja_flags bits the kit does not know, a cull past
    SL_GX_CULL_ALL, a fog that is not an sl_fog, a fog_range past 1, a start state with a value past its GX field,
    a view with no inverse, an extra_stage_count past 15 or extra_texgen_count past 8, NULL stages or texgens with a
    count, more than 16 stages or 8 generators, a stage or generator given twice, or one with a value past its GX
    argument's (a generator GXSetTexCoordGen would misread: a coordinate past 7, a matrix that is not one of GX's ten
    or GX_IDENTITY, a source its function does not read, an emboss of a later coordinate), uv_offsets or
    texture_writes NULL with a count, or one of a node the model does not have, a flag the kit does not know, a list
    past the secondary, or a texture past 0x1FFF or given without SL_NINJA_TEXTURE_WRITE_INDEX, NULL indirects or
    stage_indirects with a count, more than 4 indirect stages or 16 uses, a use of a stage given twice, an indirect
    stage or use with a value past its GX argument's, or a scale exponent outside -17 to 14;
    SL_ERROR_NOT_INITIALIZED when the render module is stopped or the model has no core model,
    as when it was compiled with the module stopped; SL_ERROR_BUSY when the frame has no room for the draw's
    transforms; SL_ERROR_OUT_OF_MEMORY; and what sl_frame_instance returns. Allocates. Game thread. */
SL_API sl_result sl_ninja_draw_ginja(sl_ninja_draw* draw, sl_frame* frame, sl_view view, const sl_ninja_model* model,
                                     const sl_ninja_ginja_desc* desc, sl_ninja_ginja_result* result);

/* ---- The store --------------------------------------------------------------------------------------------- */

/** The version of what the compiles make and of the bytes sl_ninja_model_write writes: a kit whose compile of the same
    tree would make another model, or that writes other bytes, has another, and sl_ninja_model_read refuses bytes of
    any other. An importer keeps it with the bytes, in a package's key, and compiles again when it changes. A function,
    not a define, so that it is the running library's. Any thread. */
SL_API uint32_t sl_ninja_compile_version(void);

/** Writes a compiled model, chunk or Ginja, as bytes into out when capacity holds them, and returns their size,
    whether it wrote them or not; 0, writing nothing, for a NULL model, or one past the format's 4 GiB. NULL out only
    returns the size. The bytes are the model's data, every field little-endian and every float by its bits, in a
    fixed layout that holds no pointer and no padding from memory: the same model gives the same bytes on every host,
    32-bit or 64-bit, and in every write. They begin with a magic, "SLNM", and sl_ninja_compile_version. Its nodes'
    addresses are written as the compile read them; core's mesh and model, which only a load can make, are not
    written. Pure: thread-safe, and never allocates. */
SL_API size_t sl_ninja_model_write(const sl_ninja_model* model, void* out, size_t capacity);

/** Reads a model sl_ninja_model_write wrote from data's size bytes into a model at *out, with the key, nodes, counts
    and data of the model written, so that it draws as that model drew (sl_ninja_draw_chunk, sl_ninja_draw_ginja). The
    bytes are checked whole before anything is made, and nothing past size is read: their size must be the one their
    header gives, every count fit in it, and every index, range and value be one a compile makes. Like a compile's,
    the model owns its core mesh and model when core's render module is running and it has a section to draw; read
    with the module stopped, it is data, and the draws return SL_ERROR_NOT_INITIALIZED for it until it is read again.

    SL_OK; SL_ERROR_INVALID_ARGUMENT for NULL data or out; SL_ERROR_VERSION_MISMATCH for bytes with the magic of
    another version, as a kit that compiles otherwise wrote; SL_ERROR_IO for bytes that are not a whole model:
    truncated, of another size than their header's, or holding a count, index or value out of range;
    SL_ERROR_OUT_OF_MEMORY. *out is NULL on failure. Allocates. Game thread: it creates core resources. */
SL_API sl_result sl_ninja_model_read(const void* data, size_t size, sl_ninja_model** out);

/** Like sl_ninja_model_read, taking ownership of `data` (freed via `free_fn` right after parsing its body, before
    creating GPU/core meshes) so memory-constrained consoles avoid holding both raw bytes and uploaded meshes at peak.
    Always invokes `free_fn(data)` when non-NULL, even on failure. Game thread. */
SL_API sl_result sl_ninja_model_read_owned(void* data, size_t size, void (*free_fn)(void*), sl_ninja_model** out);

/** Streaming byte reader for `sl_ninja_model_read_stream`: reads up to `bytes` sequential bytes into `dst` and returns
    the byte count read (0 on EOF or error). */
typedef size_t (*sl_ninja_read_fn)(void* user, void* dst, size_t bytes);

/** Like sl_ninja_model_read, streaming `size` serialized bytes sequentially through `read_fn` using a small stack
    buffer so large models never require a whole-file heap allocation alongside decoded tables. Game thread. */
SL_API sl_result sl_ninja_model_read_stream(sl_ninja_read_fn read_fn, void* user, size_t size, sl_ninja_model** out);

/** Reads only a chunk model's CPU morph source tables (nodes, terms, values) without creating any core GPU meshes or
    retaining vertices/indices/sections, for proportion-blend sample keys that are never drawn directly. Always invokes
    `free_fn(data)` when non-NULL. Any thread. */
SL_API sl_result sl_ninja_model_read_source_only(void* data, size_t size, void (*free_fn)(void*), sl_ninja_model** out);

/** Releases the compiled chunk model's CPU source geometry and morph tables (terms, values, vertices, parts, indices)
    once its core meshes have been uploaded, reclaiming RAM on memory-constrained consoles for models that will never
    be morphed, re-serialized, or checked. Safe to call on Ginja models or NULL (no-op). Game thread. */
SL_API void sl_ninja_model_release_source(sl_ninja_model* model);

/* ---- The bindings ----------------------------------------------------------------------------------------------- */

/** The compiled models a port has bound to the addresses a game draws them from: a game loads its models into memory,
    relocates them and draws each tree by its root's address and each node by its model's, so a port that compiled
    them at import binds each tree's root, with the walk it was compiled for, to its compiled model, and each node's
    model address to the node's index in it, and unbinds them when the game frees their memory. Bindings are kept in
    the order of their roots' addresses, so an unbind of a range of memory costs a search for its first binding and
    then the bindings it holds, not a walk of the table; a find by root or by a model's address is a search too.
    Addresses are the game's own, as wide as the host's pointers, or the console's 32 bits: the table only compares
    them. It does not own the models it binds: the port releases a model when nothing binds it, as the unbinds' calls
    tell it.

    Not thread-safe: one thread at a time, as for every table of the kit. A port whose game loads, draws and frees on
    several threads calls the table under the lock that runs them one at a time, as a Dolphin SDK game's threads run
    under the dolphin_os kit's, interrupts' handlers included. The table creates no core resource, and every call is
    on what the port gives it. Allocates in sl_ninja_bindings_create and sl_ninja_bindings_bind. */
typedef struct sl_ninja_bindings sl_ninja_bindings;

/** One node of a bound tree: the address its model is at, and its index in the compiled model's nodes
    (sl_ninja_model_nodes). */
typedef struct sl_ninja_binding_node {
    uint64_t model;    /**< the address of the node's model; never 0 */
    uint32_t index;    /**< the node's index in the compiled model */
    uint32_t reserved; /**< 0 */
} sl_ninja_binding_node;

/** One binding, as the table keeps it: read-only, and kept until it is unbound or the table destroyed. */
typedef struct sl_ninja_binding {
    uint64_t root;                      /**< the address of the tree's root, or of the one model a MODEL compile made */
    const sl_ninja_model* model;        /**< the compiled model bound */
    const sl_ninja_binding_node* nodes; /**< the nodes given, in the order of their models' addresses, then indices */
    uint32_t node_count;                /**< entries in nodes */
    /** The walk the model was compiled for: 0 for the static walk, SL_NINJA_COMPILE_MOTION for the motion walks, or
        SL_NINJA_COMPILE_MODEL for one model alone. */
    uint32_t walk;
    void* user; /**< the port's, as the bind gave it */
} sl_ninja_binding;

/** What sl_ninja_bindings_bind binds: a root with the walk it was compiled for, to a compiled model, and each node of
    the model that has a model of its own, by that model's address. */
typedef struct sl_ninja_binding_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_ninja_binding_desc); /**< in C: SL_SIZE(sl_ninja_binding_desc) */
    /** 0 for the static walk, SL_NINJA_COMPILE_MOTION for the motion walks, or SL_NINJA_COMPILE_MODEL for one model
        alone, as the model was compiled: a root bound under each walk is two bindings. */
    uint32_t walk;
    uint64_t root;                      /**< the address of the tree's root NJS_OBJECT, or of the model alone; not 0 */
    const sl_ninja_model* model;        /**< the compiled model; not NULL */
    const sl_ninja_binding_node* nodes; /**< the nodes that have a model; NULL with no count */
    uint32_t node_count;                /**< entries in nodes */
    uint32_t reserved;                  /**< 0 */
    void* user;                         /**< the port's, given back by the finds and the unbinds' calls */
    /** The addresses of the tree's NJS_OBJECTs other than its root, where a game's walk may begin as well, as a draw
        of one node's subtree does (njDrawObject of a node's child): sl_ninja_bindings_find_inner finds the binding by
        any of them under its walk. NULL with no count; none is 0, and a binding under SL_NINJA_COMPILE_MODEL has none.
        A desc of the size before this field gives none. */
    const uint64_t* inner;
    uint32_t inner_count; /**< entries in inner */
    uint32_t reserved2;   /**< 0 */
} sl_ninja_binding_desc;

/** What a table holds, and what it has done. */
typedef struct sl_ninja_bindings_counts {
    uint32_t struct_size SL_SIZE_INIT(sl_ninja_bindings_counts); /**< in C: SL_SIZE(sl_ninja_bindings_counts) */
    uint32_t bindings;                                           /**< bindings held */
    uint32_t nodes;                                              /**< nodes over the bindings held */
    uint32_t model_addresses;                                    /**< distinct model addresses the nodes are at */
    uint64_t bound;                                              /**< bindings bound since the table was created */
    uint64_t unbound;                                            /**< bindings unbound since then */
} sl_ninja_bindings_counts;

/** Called for each binding an unbind removes, before it goes, with the context the unbind was given: the port
    releases what the binding's user holds. It must not call the table. */
typedef void (*sl_ninja_unbound_fn)(const sl_ninja_binding* binding, void* context);

/** Creates an empty table; NULL when out of memory. Allocates. */
SL_API sl_ninja_bindings* sl_ninja_bindings_create(void);
/** Destroys a table and its bindings, calling nothing: the port releases what it bound first. NULL is ignored. */
SL_API void sl_ninja_bindings_destroy(sl_ninja_bindings* bindings);

/** Binds desc's root under its walk to its model, and each of its nodes' model addresses to the node, so that
    sl_ninja_bindings_find finds it by its root, sl_ninja_bindings_find_inner by its inner nodes and
    sl_ninja_bindings_model_count counts its nodes by their models' addresses; its nodes are kept in the order of their
    models' addresses, then their indices. A model several nodes draw is given once for each of them. When out is not
    NULL, *out is the binding.

    SL_OK; SL_ERROR_INVALID_ARGUMENT for a NULL table or desc, a desc of a size the kit does not know, a walk other than
    0, SL_NINJA_COMPILE_MOTION or SL_NINJA_COMPILE_MODEL, a root of 0, a NULL model, NULL nodes with a count, a node at
    address 0 or with an index past the model's nodes, NULL inner nodes with a count, an inner node at address 0, inner
    nodes under SL_NINJA_COMPILE_MODEL, or a reserved field other than 0; SL_ERROR_BUSY when the root is bound under
    the walk already: unbind it first; SL_ERROR_OUT_OF_MEMORY. On failure nothing is bound and *out is NULL. An inner
    node given twice counts once. Allocates. */
SL_API sl_result sl_ninja_bindings_bind(sl_ninja_bindings* bindings, const sl_ninja_binding_desc* desc,
                                        const sl_ninja_binding** out);

/** The binding of root under walk (0, SL_NINJA_COMPILE_MOTION or SL_NINJA_COMPILE_MODEL); NULL when there is none, or
    for a NULL table. A search of the table by its roots' order. */
SL_API const sl_ninja_binding* sl_ninja_bindings_find(const sl_ninja_bindings* bindings, uint64_t root, uint32_t walk);

/** The binding whose tree holds node as one of its inner nodes (sl_ninja_binding_desc.inner) under walk (0 or
    SL_NINJA_COMPILE_MOTION): a game's walk that begins there draws a part of that tree, whose leaves are the binding's
    nodes by their models' addresses (sl_ninja_binding_find_node), and a draw of it leaves out the nodes the walk did
    not reach (drawn_nodes). A node several bound trees hold under walk is found in the first bound of them that is
    still bound. NULL when no bound tree holds node, or for a NULL table. A lookup of one map. */
SL_API const sl_ninja_binding* sl_ninja_bindings_find_inner(const sl_ninja_bindings* bindings, uint64_t node,
                                                            uint32_t walk);

/** The nodes of a binding whose model is at model: their count, with *first the index in binding->nodes of the first,
    the rest after it, in the order of their indices. 0, with *first 0, when no node's model is there, or for a NULL
    binding. NULL first only returns the count. A search of the binding's nodes. Pure. */
SL_API uint32_t sl_ninja_binding_find_node(const sl_ninja_binding* binding, uint64_t model, uint32_t* first);

/** The nodes of every binding whose model is at model: 0 when nothing binds a model there, as for a model a game
    draws that no load bound. 0 for a NULL table. */
SL_API uint32_t sl_ninja_bindings_model_count(const sl_ninja_bindings* bindings, uint64_t model);

/** Unbinds every binding whose root is in [start, start + size), as when the game frees that memory or loads other
    bytes into it, calling unbound, when it is not NULL, for each before it goes, in the order of their roots. Returns
    the count unbound; 0 for a NULL table or a size of 0. A range that passes the address space's end ends there. A
    search for the range's first binding, then the bindings in it. */
SL_API uint32_t sl_ninja_bindings_unbind(sl_ninja_bindings* bindings, uint64_t start, uint64_t size,
                                         sl_ninja_unbound_fn unbound, void* context);

/** Writes the table's counts into out. SL_OK; SL_ERROR_INVALID_ARGUMENT for a NULL table or out, or an out of a size
    the kit does not know. */
SL_API sl_result sl_ninja_bindings_get_counts(const sl_ninja_bindings* bindings, sl_ninja_bindings_counts* out);

/* ---- The skinning check ----------------------------------------------------------------------------------------- */

/** What sl_ninja_model_check_skin found: the vertices a chunk model's GPU sections draw, skinned as core draws them,
    against the console's sum, both in eye space. */
typedef struct sl_ninja_skin_check {
    uint32_t struct_size SL_SIZE_INIT(sl_ninja_skin_check); /**< in C: SL_SIZE(sl_ninja_skin_check) */
    uint32_t
        vertices;   /**< the GPU sections' vertices compared; a CPU section's sum is the console's, and not counted */
    uint32_t over;  /**< of those, the vertices whose position or normal is off by more than the tolerance */
    uint32_t worst; /**< the index among the model's section vertices of the vertex whose position is off most */
    float position; /**< the largest distance of a vertex's position from the console's */
    float normal;   /**< the largest distance of a vertex's normal from the console's, before either is normalized,
                         over the vertices of sections that draw normals */
    uint32_t most_nodes; /**< the most nodes whose writes one compared vertex's cache entry sums */
    uint32_t partial;    /**< compared vertices whose entry's writes' weights add up to other than 1 */
} sl_ninja_skin_check;

/** Checks a compiled chunk model's skinning in one pose: each vertex of its GPU sections as core's skinning draws it,
    from the joints a draw of the model sets for that pose (sl_ninja_draw_chunk), and the console's sum of the writes
    its cache entry holds (draw_chunk_vertices_cached), both in eye space. matrices holds matrix_count matrices, one per
    model node as a draw's desc gives them, eye space from the node's; view is the draw's world to eye, NULL for the
    identity. A Ginja model, or a model without GPU sections, compares nothing. The check is for tests and tools: it
    reads the model's data, which no draw does.

    SL_OK; SL_ERROR_INVALID_ARGUMENT for a NULL model, matrices or out, an out of a size the kit does not know, a
    matrix count other than the model's nodes', a view with no inverse, or a tolerance below 0 or not finite;
    SL_ERROR_OUT_OF_MEMORY. Allocates. Pure. */
SL_API sl_result sl_ninja_model_check_skin(const sl_ninja_model* model, const sl_mat34* matrices, uint32_t matrix_count,
                                           const sl_mat34* view, float tolerance, sl_ninja_skin_check* out);

/* ---- Trees in the host's memory ------------------------------------------------------------------------------- */

/** An NJS_OBJECT as a port's host build lays one out in its own memory: the console's fields in their order, words in
    the host's order, and pointers of the host's size, as a decomp's struct compiled for a 64-bit host makes it. A
    port that keeps such trees checks its struct against this one with static asserts. */
typedef struct sl_ninja_host_object {
    uint32_t flags;    /**< SL_NINJA_EVAL_* */
    const void* model; /**< its sl_ninja_host_chunk_model; NULL for none */
    float position[3]; /**< as sl_ninja_node's */
    int32_t angles[3]; /**< or the quaternion's x, y and z as floats, with SL_NINJA_EVAL_QUATERNION */
    float scale[3];    /**< as sl_ninja_node's */
    const struct sl_ninja_host_object* child;   /**< the first child; NULL for none */
    const struct sl_ninja_host_object* sibling; /**< the next sibling; NULL for none */
    float quaternion_w;                         /**< the quaternion's w, with SL_NINJA_EVAL_QUATERNION */
} sl_ninja_host_object;

/** An NJS_CNK_MODEL as a port's host build lays one out, as sl_ninja_host_object: its lists' words in the host's
    order, as sl_ninja_chunk_list_to_host leaves them. */
typedef struct sl_ninja_host_chunk_model {
    const void* vertices; /**< its vertex list; NULL for none */
    const void* polygons; /**< its polygon list; NULL for none */
    float center[3];      /**< its bounding sphere's center */
    float radius;         /**< and radius */
} sl_ninja_host_chunk_model;

/** A node of a model compiled from a tree in the host's memory, where the host keeps it. */
typedef struct sl_ninja_host_node {
    const sl_ninja_host_object* object; /**< its NJS_OBJECT; NULL for SL_NINJA_COMPILE_MODEL's node */
    const void* model;                  /**< its chunk model; NULL for none */
} sl_ninja_host_node;

/** Compiles a tree a port's host build keeps in its own memory as host structures, such as a model in a game's own
    data that no load brought from the console's bytes, as sl_ninja_compile_chunk compiles the same tree from the
    console's memory: root is the tree's root sl_ninja_host_object, or with SL_NINJA_COMPILE_MODEL one
    sl_ninja_host_chunk_model. The kit reads every object the root reaches by its children and siblings, each once,
    their models and their lists, up to each list's end, into the console's layout, and compiles that; the model's
    key is the same tree's from the console's bytes. nodes, when not NULL, gets for each of the model's nodes
    (sl_ninja_model_nodes), up to node_capacity of them, where the host keeps its object and its model, for a port that
    binds the model (sl_ninja_bindings_bind) by its host addresses; a tree with more nodes than node_capacity gives
    the first only.

    SL_OK; SL_ERROR_INVALID_ARGUMENT for NULL out or root, NULL nodes with a capacity, flags other than
    SL_NINJA_COMPILE_*, or a list that ends in a chunk cut short; SL_ERROR_UNSUPPORTED for a list with a chunk Ninja
    does not define, a list of more than 16 MB, more than 65536 objects, or more than 4 GB in all;
    SL_ERROR_OUT_OF_MEMORY. *out is NULL on failure. Allocates. Game thread: it creates core resources. */
SL_API sl_result sl_ninja_compile_chunk_host(const void* root, uint32_t flags, sl_ninja_model** out,
                                             sl_ninja_host_node* nodes, uint32_t node_capacity);

SL_EXTERN_C_END

#endif
