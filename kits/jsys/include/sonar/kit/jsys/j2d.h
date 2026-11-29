// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   JSystem's J2D on the kit: the port, orthographic projection, quads and lines of J2DGrafContext and J2DOrthoGraph,
   recorded as core's views and frame meshes with two materials of the kit's own, for any JSystem game. A port's seam
   file, which substitutes J2DGrafContext.cpp and J2DOrthoGraph.cpp, keeps J2D's arithmetic and members and hands the
   kit what GX was handed; the game's code calls no kit.

   One object holds J2D's current port, one for all of J2D's contexts: the last any context set, as GX's state is.
   Each draw appends a view of its own to the frame, after what the frame holds: the main target, an identity view
   matrix, the port's projection, viewport and scissor, id 0 (so it matches by place), no clear. Its vertices are
   transformed on the CPU by J2D's position matrix into a frame mesh of position and color, id 0, drawn white in the
   material of its blend, SL_DRAW_CLASS_UNKNOWN. The view is the game's 2D, SL_VIEW_2D anchored SL_ANCHOR_CENTER,
   and the draw is anchored at 0.
   The fill rule: a quad in a view that spans the frame's width (sl_view_spans_width), whose corners, through the
   position matrix, the projection and the viewport, make an axis-aligned rectangle that, clipped to the viewport,
   covers every pixel center of the frame, is a fade or a clear. Its view and draw are anchored SL_ANCHOR_STRETCH and
   the view is not SL_VIEW_2D, so it covers a wider display.
   The materials draw the vertex color with no cull, no depth test or write and no lighting; a blend applies to the
   target's alpha as to its color. They write it as the game's target keeps it, the output create takes: for
   SL_COMBINER_OUTPUT_RGBA8 they are plain materials, and for RGBA6 and RGBA6_DITHER each has a combiner of one stage
   that passes the vertex color and alpha at that output. A port reads the output where the game sets its pixel format
   and dither. A line is one pixel of the main target wide, as core's lines are.
   The object also draws JUTResFont's glyphs (jsys/font.h) under the same port. Glyphs are held in an open run and
   recorded when it closes: a quad or lines closes it before its own view, so the frame keeps their order, and
   whoever records into the frame by other means calls sl_jsys_j2d_flush first. Every frame ends with
   sl_jsys_j2d_end_frame, before it is submitted.
   A NULL j2d is ignored. Game thread, as the render module's frames are. */
#ifndef SONAR_KIT_JSYS_J2D_H
#define SONAR_KIT_JSYS_J2D_H

#include <sonar/config.h>
#include <sonar/render.h>

#include <stdint.h>

SL_EXTERN_C_BEGIN

/** The kit's J2D object: J2D's current port, the kit's two materials and the font's page cache and open run. Made
    by sl_jsys_j2d_create and freed by sl_jsys_j2d_destroy; opaque. */
typedef struct sl_jsys_j2d sl_jsys_j2d;

/** J2D's two blends: none, type 0, and type 1 with source alpha and one less source alpha. */
typedef enum sl_jsys_j2d_blend {
    SL_JSYS_J2D_OPAQUE = 0, /**< the color replaces the target's, alpha too */
    SL_JSYS_J2D_BLEND = 1   /**< c * c.a + d * (1 - c.a), for alpha as for color */
} sl_jsys_j2d_blend;

/** A quad's corner or a line's vertex as J2D hands it to GX. */
typedef struct sl_jsys_j2d_vertex {
    float x /**< J2D's x, before the position matrix */, y /**< its y */, z; /**< its z */
    uint8_t color[4];                                                        /**< red, green, blue, alpha */
} sl_jsys_j2d_vertex;

/** The object's counts since create, from sl_jsys_j2d_get_stats. */
typedef struct sl_jsys_j2d_stats {
    uint32_t struct_size SL_SIZE_INIT(sl_jsys_j2d_stats); /**< in C: SL_SIZE(sl_jsys_j2d_stats) */
    uint64_t draws;                                       /**< quads and lines recorded */
    /** quads, lines and glyphs drawn into a port of no area, or before any projection: nothing recorded */
    uint64_t empty;
    /** core refused a quad's or lines' view, mesh or draw, a run's, or a glyph's page as a texture */
    uint64_t refused;
    uint64_t glyphs; /**< glyphs taken into runs */
    uint64_t runs;   /**< runs recorded */
} sl_jsys_j2d_stats;

/** How sl_jsys_j2d_create makes the object. */
typedef struct sl_jsys_j2d_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_jsys_j2d_desc); /**< in C: SL_SIZE(sl_jsys_j2d_desc) */
    /** The logical frame's width, in pixels: the main target's. Only the fill rule reads it and frame_height. */
    uint32_t frame_width;
    uint32_t frame_height;     /**< the logical frame's height, in pixels */
    sl_combiner_output output; /**< the two materials' and the font's; 0 is SL_COMBINER_OUTPUT_RGBA8 */
} sl_jsys_j2d_desc;

/** Makes the kit's object for desc's frame, its two materials and the font's at desc's output, and the font's page
    cache. No port is set: draws record nothing until a projection is. NULL for a NULL or unsized desc, when the render
    module is not running, for an unknown output, when core refuses a material, or out of memory. Game thread. */
SL_API sl_jsys_j2d* sl_jsys_j2d_create(const sl_jsys_j2d_desc* desc);
/** Releases the materials and the font's pages, and frees the object, before the render module stops. An open run is
    dropped. NULL is ignored. Game thread. */
SL_API void sl_jsys_j2d_destroy(sl_jsys_j2d* j2d);

/** J2DGrafContext::setPort's: the viewport x, y, width x height in the frame's pixels, its depth 0 to 1, and the
    scissor, as GXSetScissor took it. A viewport or scissor of no area draws nothing, where core would read either as
    the whole target. A change closes the font's open run; the same values leave it open. Game thread. */
SL_API void sl_jsys_j2d_set_bounds(sl_jsys_j2d* j2d, float x, float y, float width, float height, uint32_t scissor_x,
                                   uint32_t scissor_y, uint32_t scissor_width, uint32_t scissor_height);
/** J2DOrthoGraph::setPort's projection, the box as C_MTXOrtho takes it: left, top, right and bottom, near and far.
    In core's clip space, depth 0 at the near plane and 1 at the far:
        [ 2/(r-l)  0        0         -(r+l)/(r-l) ]
        [ 0        2/(t-b)  0         -(t+b)/(t-b) ]
        [ 0        0        -1/(f-n)  -n/(f-n)     ]
        [ 0        0        0         1            ]
    A box of no width, height or depth draws nothing. A change closes the font's open run; the same values leave it
    open. Game thread. */
SL_API void sl_jsys_j2d_set_ortho(sl_jsys_j2d* j2d, float left, float top, float right, float bottom, float z_near,
                                  float z_far);

/** A quad of four corners in J2D's order, the triangles 0-1-2 and 0-2-3, under the current port. SL_OK when recorded,
    and when the port draws nothing (counted in empty). SL_ERROR_INVALID_ARGUMENT for a NULL j2d, frame, position or
    corners, or an unknown blend. SL_ERROR_BUSY, counted in refused, when core refuses the view, the mesh or the draw:
    nothing of the draw stays but its view. Game thread. */
SL_API sl_result sl_jsys_j2d_quad(sl_jsys_j2d* j2d, sl_frame* frame, const sl_mat34* position,
                                  const sl_jsys_j2d_vertex corners[4], sl_jsys_j2d_blend blend);
/** Lines under the current port: count vertices in pairs, or with strip a strip of count, each vertex after the first
    ending a line from the one before. Results as sl_jsys_j2d_quad's, SL_ERROR_INVALID_ARGUMENT for NULL vertices, a
    count of pairs that is odd or 0, a strip of fewer than 2, or more than 65536 vertices, and SL_ERROR_OUT_OF_MEMORY,
    nothing recorded, when the kit cannot hold the lines' vertices. Game thread. */
SL_API sl_result sl_jsys_j2d_lines(sl_jsys_j2d* j2d, sl_frame* frame, const sl_mat34* position,
                                   const sl_jsys_j2d_vertex* vertices, uint32_t count, int strip,
                                   sl_jsys_j2d_blend blend);

/** Closes the font's open run, recording it into its frame. SL_OK, also when no run is open; SL_ERROR_BUSY when core
    refused the run's view, mesh or draw (counted in refused); SL_ERROR_INVALID_ARGUMENT for a NULL j2d. Game
    thread. */
SL_API sl_result sl_jsys_j2d_flush(sl_jsys_j2d* j2d);
/** Ends the frame: closes the open run, as sl_jsys_j2d_flush does, and starts the next frame of the font's page
    cache, whose textures nothing has drawn for 30 frames are released. Once per frame, before it is submitted. Game
    thread. */
SL_API void sl_jsys_j2d_end_frame(sl_jsys_j2d* j2d);

/** The counts since create into *out. SL_ERROR_INVALID_ARGUMENT for a NULL or unsized out, which is untouched, and for
    a NULL j2d, which gives zeros. Game thread. */
SL_API sl_result sl_jsys_j2d_get_stats(const sl_jsys_j2d* j2d, sl_jsys_j2d_stats* out);

SL_EXTERN_C_END

#endif
