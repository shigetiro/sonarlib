// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   GX display lists: decoding GX command bytes into vertices and the register writes they carry. The importer decodes
   the lists in the game's models with it; kits decode the lists the game builds as it runs.

   The decoder keeps no state of its own. The caller passes the vertex state a list starts from (the command
   processor's registers), and the decoder updates it as the list writes them. Vertex arrays are reached through
   the caller's memory callback, by their GameCube address, so arrays may live in a model file, in emulated main
   memory, or anywhere else.

   Each draw command decodes to whole vertices: every attribute read, indexed or direct, converted to floats and
   RGBA8. Separately indexed attributes come out as unified vertices, which sl_gx_triangulate() then turns into
   triangle and line lists.

   Commands: NOP and the vertex cache invalidation are skipped; BP, CP and XF loads, and indexed XF loads, go to
   their callbacks; draws decode. CALL_DL is refused, as GX does not nest display lists. Positions and texture
   coordinates scale by their formats' fraction bits, whatever BYTEDEQUANT says; 8-bit normals have 6 fraction
   bits, 16-bit ones 14. NORMALINDEX3 takes effect for indexed NBT normals: three indices, one per vector, each
   reading its vector's place in its own element.

   No function keeps state or allocates; decodes of different lists may run on any threads at once. */
#ifndef SONAR_FMT_GX_DISPLAY_LIST_H
#define SONAR_FMT_GX_DISPLAY_LIST_H

#include <sonar/config.h>

SL_EXTERN_C_BEGIN

/** Draw commands' primitives: the opcode without its vertex format. */
typedef enum sl_gx_primitive {
    SL_GX_QUADS = 0x80,          /**< four vertices a quad */
    SL_GX_QUADS2 = 0x88,         /**< drawn as quads */
    SL_GX_TRIANGLES = 0x90,      /**< three vertices a triangle */
    SL_GX_TRIANGLE_STRIP = 0x98, /**< each vertex after the second a triangle with the two before it */
    SL_GX_TRIANGLE_FAN = 0xA0,   /**< each vertex after the second a triangle with the first and the one before it */
    SL_GX_LINES = 0xA8,          /**< two vertices a line */
    SL_GX_LINE_STRIP = 0xB0,     /**< each vertex after the first a line from the one before it */
    SL_GX_POINTS = 0xB8          /**< one vertex a point */
} sl_gx_primitive;

/** Vertex attributes, in the order a vertex stores them, numbered as GX numbers them. */
typedef enum sl_gx_attribute {
    SL_GX_VA_PNMTXIDX = 0,   /**< the position and normal matrix's index */
    SL_GX_VA_TEX0MTXIDX = 1, /**< texture matrix 0's index, through SL_GX_VA_TEX0MTXIDX + 7 */
    SL_GX_VA_POS = 9,        /**< the position */
    SL_GX_VA_NRM = 10,       /**< the normal, or the normal, binormal and tangent of NBT normals */
    SL_GX_VA_CLR0 = 11,      /**< color 0 */
    SL_GX_VA_CLR1 = 12,      /**< color 1 */
    SL_GX_VA_TEX0 = 13,      /**< texture coordinate 0, through SL_GX_VA_TEX0 + 7 */
    SL_GX_VA_COUNT = 21      /**< the number of attributes */
} sl_gx_attribute;

/** The command processor's vertex registers, as GX lays out their bits. */
typedef struct sl_gx_vertex_state {
    /** CP 0x50, the vertex descriptor's low word: a bit each for the matrix indices, PNMTXIDX in bit 0, set when a
        vertex has its own; then 2 bits each, NONE, DIRECT, INDEX8 or INDEX16, for the position, normal and colors. */
    uint32_t vcd_lo, vcd_hi; /**< CP 0x60, the descriptor's high word: 2 bits each for texture coordinates 0 to 7 */
    /** @name Vertex formats */
    /** @{ */
    /** CP 0x70, 0x80 and 0x90 + n: vertex format n's component formats, in its three words, A, B and C. */
    uint32_t vat_a[8], vat_b[8], vat_c[8];
    /** @} */
    /** CP 0x30: the matrix indices of vertices without their own, 6 bits each: the position and normal matrix's in
        bits 0 to 5, then texture matrices 0 to 3's. */
    uint32_t matrix_index_a, matrix_index_b; /**< CP 0x40: texture matrices 4 to 7's, 6 bits each */
    uint32_t array_base[16];   /**< CP 0xA0 + n: GameCube addresses; 0 to 11 are POS through TEX7, 12 to 15 the
                                    indexed XF loads A to D */
    uint32_t array_stride[16]; /**< CP 0xB0 + n */
} sl_gx_vertex_state;

/** One decoded vertex. Attributes the vertex lacks are 0, and its matrix indices those of the vertex state. */
typedef struct sl_gx_vertex {
    float position[3]; /**< z is 0 for XY positions */
    float normal[3];   /**< the normal, also for NBT normals */
    /** The binormal, for NBT normals. */
    float binormal[3], tangent[3]; /**< the tangent, for NBT normals */
    float texcoord[8][2];          /**< t is 0 for S coordinates */
    uint8_t color[2][4];           /**< RGBA8 */
    uint8_t position_matrix;       /**< the position and normal matrix's index */
    uint8_t texture_matrix[8];     /**< texture matrices 0 to 7's indices */
} sl_gx_vertex;

/** A decoded draw command, as the draw callback gets it. */
typedef struct sl_gx_draw {
    /** The primitive the command draws. */
    sl_gx_primitive primitive;
    uint32_t format;     /**< the vertex format, 0 to 7 */
    uint32_t attributes; /**< bit n set when the vertex descriptor has attribute n */
    uint32_t normals;    /**< 0, 1 (a normal) or 3 (normal, binormal and tangent) */
    /** The command's vertex count, 0 included. */
    uint32_t vertex_count;
    /** The decoded vertices, in the decode's scratch: valid during the draw callback. */
    const sl_gx_vertex* vertices;
    /** The command's bytes, the opcode included, for hashing: the vertices' encoding. */
    const void* bytes;
    size_t size; /**< the command's size in bytes */
} sl_gx_draw;

/** The result of sl_gx_dl_decode. sl_gx_dl_result_string describes each. */
typedef enum sl_gx_dl_result {
    /** Success. */
    SL_GX_DL_OK = 0,
    SL_GX_DL_STOPPED = 1,   /**< a callback returned nonzero */
    SL_GX_DL_TRUNCATED = 2, /**< a command runs past the list's end */
    /** An opcode GX does not define without the unknown callback, or CALL_DL without the call callback. */
    SL_GX_DL_BAD_OPCODE = 3,
    SL_GX_DL_BAD_FORMAT = 4,        /**< an attribute's format is one GX does not define */
    SL_GX_DL_BAD_ADDRESS = 5,       /**< the memory callback refused an array element */
    SL_GX_DL_TOO_MANY_VERTICES = 6, /**< a draw has more vertices than the scratch holds */
    SL_GX_DL_INVALID_ARGUMENT = 7   /**< includes callbacks of a size the format does not know */
} sl_gx_dl_result;

/** What a list does besides drawing, and where its arrays are. Callbacks may be NULL, except memory when a list
    reads an array. Any callback returning nonzero stops the decode with SL_GX_DL_STOPPED. */
typedef struct sl_gx_dl_callbacks {
    uint32_t struct_size SL_SIZE_INIT(sl_gx_dl_callbacks); /**< in C: SL_SIZE(sl_gx_dl_callbacks) */
    /** Passed to every callback as it is. */
    void* user;
    /** size bytes at GameCube address, or NULL when they are out of reach. */
    const void* (*memory)(void* user, uint32_t address, size_t size);
    /** A draw command, decoded; draw and its vertices are valid during the call. */
    int (*draw)(void* user, const sl_gx_draw* draw);
    /** A BP register write: the register in the top 8 bits, the value in the low 24. */
    int (*bp)(void* user, uint32_t value);
    /** A CP register write, after it updated the vertex state. */
    int (*cp)(void* user, uint32_t reg, uint32_t value);
    /** An XF load: count XF registers written from address, as big-endian 32-bit values in the list. Indexed XF
        loads go to xf_indexed. */
    int (*xf)(void* user, uint32_t address, const void* values, uint32_t count);
    /** An indexed XF load: count XF registers written from address, from element index of array 12 to 15 (XF loads
        A to D), read through memory, as big-endian 32-bit values. Without it, indexed XF loads are skipped; with it,
        an element memory does not give is SL_GX_DL_BAD_ADDRESS. */
    int (*xf_indexed)(void* user, uint32_t array, uint32_t index, uint32_t address, const void* values, uint32_t count);
    /** For decoding a FIFO stream rather than a display list. A CALL_DL command, its address and size rounded down
        to 32 bytes as the GPU rounds them; the callback may decode the called list into the same vertex state.
        Without it, CALL_DL is SL_GX_DL_BAD_OPCODE: display lists do not nest. */
    int (*call)(void* user, uint32_t address, uint32_t size);
    /** An opcode GX does not define, CALL_DL excepted, skipped as one byte as Dolphin skips it. Without it, such
        an opcode is SL_GX_DL_BAD_OPCODE. */
    int (*unknown)(void* user, uint32_t opcode);
} sl_gx_dl_callbacks;

/** Decodes size bytes of display list, updating state, with scratch for scratch_count vertices: a draw's
    vertices are valid during its callback. On failure, error_offset (when not NULL) gets the offset of the
    command that failed. callbacks may be NULL, as may each callback in it. SL_GX_DL_INVALID_ARGUMENT for a NULL
    state, a NULL list with a size, or a NULL scratch with a scratch_count (error offset 0); SL_GX_DL_STOPPED when a
    callback returns nonzero; SL_GX_DL_TRUNCATED; SL_GX_DL_BAD_OPCODE; SL_GX_DL_BAD_FORMAT; SL_GX_DL_BAD_ADDRESS
    also when an array is read without a memory callback, or an element's address passes 32 bits;
    SL_GX_DL_TOO_MANY_VERTICES. Any thread, with a state no other call uses meanwhile. */
SL_API sl_gx_dl_result sl_gx_dl_decode(const void* list, size_t size, sl_gx_vertex_state* state,
                                       const sl_gx_dl_callbacks* callbacks, sl_gx_vertex* scratch,
                                       uint32_t scratch_count, size_t* error_offset);

/** Indices a primitive of vertex_count vertices triangulates to: triangle lists for triangles, line lists for
    lines, and the vertices themselves for points. Vertices left over after the last whole quad, triangle or line
    are dropped; 0 for a primitive not listed or too few vertices for one. Any thread. */
SL_API uint32_t sl_gx_triangulate_count(sl_gx_primitive primitive, uint32_t vertex_count);

/** Writes the indices, first + n for vertex n, keeping GX's winding, and returns how many it wrote: 0 when out is
    NULL or holds fewer than sl_gx_triangulate_count(), or that count is 0. Any thread. */
SL_API uint32_t sl_gx_triangulate(sl_gx_primitive primitive, uint32_t vertex_count, uint32_t first, uint32_t* out,
                                  uint32_t out_count);

/** A short English description of a result, "unknown result" for a value not listed; a static string. Any
    thread. */
SL_API const char* sl_gx_dl_result_string(sl_gx_dl_result result);

SL_EXTERN_C_END

#endif
