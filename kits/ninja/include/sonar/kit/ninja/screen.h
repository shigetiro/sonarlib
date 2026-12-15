// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   The screen's draws of a Ninja or Ginja game on core: the 2D a game draws straight to GX, its sprites, fades,
   windows, text and lines, recorded as core's views and frame meshes, for any port whose game carries Ninja or Ginja.
   A port's seam, which substitutes the game's screen draws, keeps the game's arithmetic and hands the kit what GX was
   handed: the vertices, the primitive and the GX state the game set, which the seam records from the game's own state
   calls in an sl_ninja_screen_state. The kit makes no GX call; the game's code calls no kit.

   The camera is the game's. Each vertex is transformed on the CPU by the state's position matrix, as GX transforms
   it, and drawn through GX's projection as the game set it, so 2D keeps its depth against 3D and among its own layers
   as on the console. Only the six values GX reads of the projection's type are read; its row 3 is GX's, and the kit
   adds it to row 2, for core's depth from 0 near to w far (rendering.md, Views and targets). The viewport and the
   scissor move by the scissor box offset, which GX keeps even.

   The materials are GX's state as core's: one stage, GXSetTevOp's mode of the texture and the vertex color when the
   state has a texture, the texture times it (GX_MODULATE) unless the state says another, and the vertex color alone
   (GX_PASSCLR) when not, the color channel unlit from the vertex; GX's blend mode, logic ops as the Ginja draw draws
   them; GX's depth test, compare and write, and its early depth; GX's alpha test, off where it keeps every fragment;
   and GX's cull, front faces clockwise. The kit owns a material cache for them. The draws are unfogged. A blend reads
   the target's alpha as core keeps it.

   Draws are batched. Runs are recorded when they close: a draw whose view, material, texture, sampler and kind of
   primitive, triangles or lines, are the open run's joins it, and a draw whose view alone is the last recorded view's
   records into that view. Every draw keeps its place in the order. The view is the main target, an identity view
   matrix (the scene's for a draw over the scene that gives it, below), the game's projection, viewport and scissor and
   no clear; its frame mesh of position, color and texture coordinate is drawn white, as triangles or lines, marked
   SL_DRAW_SMOOTH_2D (frame.h) unless its draws are marked unordered.

   A run's frame mesh id is its signature, of its view's id, its material, its texture, its kind of primitive and its
   vertices' count and texture coordinates, with its order among the frame's runs of that signature. So a run pairs
   with the last frame's that drew the same, wherever the game moved it or however it faded it, and the presenter
   blends its positions and colors while smooth motion is on (sonar.video.smooth_motion). A run that changes what it
   draws pairs by its place instead (frame.h, SL_DRAW_SMOOTH_2D): a window that opens, its corners cropped anew each
   tick or a slice gained, blends its positions, colors and texture coordinates from the last frame's at its place, and
   text that types out a glyph more keeps its other glyphs, the new one shown as recorded; coordinates moved to another
   part of the texture, a glyph turned another, pair with none and show as recorded. A run in a view of id 0 has the id
   0. A run of draws marked unordered, of a list the game rebuilds each tick in an order of its own, such as its
   particles' sprites, whose quad k need not be the last frame's quad k, takes an id of its frame alone and is not
   marked SL_DRAW_SMOOTH_2D, so it pairs with no run of the last frame, by id or by place, inside an owner or not, and
   shows as recorded.

   A view's id is its kind's: SL_VIEW_2D or not, SL_VIEW_EDGES or not, its anchor, whether its projection is
   orthographic and whether its view matrix is the scene's (not its UI scale or offset), under the kit's owner, with its
   order among the frame's views of that kind. So a view pairs with the last frame's of its kind, as the game adds or
   drops others. Past 16 kinds in a frame a view has the id 0, and core pairs it by its place, counted in views_over.

   The fill rule is the JSystem kit's (jsys/j2d.h): a draw of four vertices of quads, a fan or a strip, in a view that
   spans the frame's width (sl_view_spans_width), whose corners, through the position matrix, the projection and the
   viewport, make an axis-aligned rectangle that, clipped to the viewport, covers every pixel center of the frame, is a
   fade or a clear. Its view and draw are anchored SL_ANCHOR_STRETCH and the view is not SL_VIEW_2D, so it covers a
   wider display, whatever the state's marks.

   Every other draw is placed by the state's marks, which say what the console's 4:3 frame cannot. A seam sets them
   where it knows what the game draws:
   - SL_NINJA_SCREEN_AUTOMATIC, the game's 2D: a view SL_VIEW_2D, anchored by anchor, SL_ANCHOR_CENTER at 0, and
     drawn at the UI scale about its anchor, or at the state's ui_scale and moved by its ui_offset_x and ui_offset_y
     (sl_view_desc::ui_scale), its draws anchored at 0 and SL_DRAW_CLASS_HUD. With SL_ANCHOR_STRETCH the
     view is stretched and not SL_VIEW_2D, its draws anchored SL_ANCHOR_STRETCH: a bar the console's width wide spans
     a wider display, as a fill does.
   - SL_NINJA_SCREEN_OVER_SCENE, drawn over the 3D at the places the scene's projection gives, such as a lens flare:
     a view stretched and SL_VIEW_OVER_SCENE, not SL_VIEW_2D, so its projection widens as the scene's does and the
     scene's effects (frame.h) are drawn before it, its draws anchored by anchor: at 0 where the widened projection
     puts them, left or right against that edge. A draw the game placed in the scene's eye space, with the scene's
     view matrix given in scene_view, is recorded in that view's world under that camera, so at a present between two
     ticks it moves with the scene's blended camera, as the world does, and stays where the world shows it.
   - SL_NINJA_SCREEN_EDGES, the game's 2D whose content reaches the frame's left or right edge, a rule or a bar with
     no artwork: as SL_NINJA_SCREEN_AUTOMATIC, its view SL_VIEW_EDGES as well (frame.h), so on a wider display what
     reaches the frame's edge reaches the display's, and the rest is placed as the automatic kind's. With
     SL_ANCHOR_STRETCH the view is stretched, as the automatic kind's, without the flag.
   - SL_NINJA_SCREEN_IN_SCENE, the game's 2D that it places at a point of the scene it projected, the state's point,
     such as a speech balloon at its speaker's head or a name over an object: a view stretched and SL_VIEW_2D, its
     draws SL_ANCHOR_CENTER and SL_DRAW_CLASS_HUD, so it lands where the widened scene shows the point, in the added
     columns too, and keeps its shape. It is drawn at the state's ui_scale, or for 0 at the display's rule for the
     frame's middle (sl_anchor_ui_scale of SL_ANCHOR_CENTER at sl_target_layout::ui_scale, read once a frame; 100 where
     there is no layout, on the null sink), about the point, held within the display: the kit scales each vertex's
     place on the screen toward the point in the eye's space, where a vertex position moves at every present as the
     point does. At 100 the vertices are the game's. The state's anchor and offsets are not read.
   - SL_NINJA_SCREEN_BACKDROP, the game's 2D that fills the frame behind the rest, a picture, a pattern or an effect: a
     view stretched and SL_VIEW_2D, its draws SL_ANCHOR_CENTER and SL_DRAW_CLASS_HUD, so it keeps its shape at the
     frame's height in the display's middle, not at the UI scale, and what the game draws past the frame's sides shows
     in the added columns. The fill rule does not take it, nor the kinds after it, which fill the added columns from
     what the game draws, through its projection, orthographic or perspective, at each vertex's own depth, by the
     display's columns read once a frame (as for a draw at a point of the scene; none on the null sink), and add each
     draw's triangles after its own:
     SL_NINJA_SCREEN_BACKDROP_REPEATED draws each triangle again at each whole frame's width over, for a pattern that
     repeats at the frame's width; SL_NINJA_SCREEN_BACKDROP_MIRRORED mirrors it about each of the frame's sides, and
     the mirror about the next, for a picture that does not repeat; SL_NINJA_SCREEN_BACKDROP_HELD sweeps each edge
     on the draw's leftmost or rightmost column, within a column of it, where the draw reaches that side of the
     frame, out to the display's side, its coordinates half a column inside the edge, for a plate whose edge's colour
     fills the sides; SL_NINJA_SCREEN_BACKDROP_FEATHERED mirrors each primitive about the frame's sides, subdivided
     across the fade width so its alpha falls smoothly by a cosine curve from 1 at the frame's side to 0 outward, for
     blended or additive layers; SL_NINJA_SCREEN_BACKDROP_BLENDED mirrors each primitive the same way with its colour
     channels falling smoothly by that cosine curve to 0 outward while keeping its alpha, for opaque artwork whose
     wings vignette into darkness without stretching or repeating centre detail. Lines are repeated, mirrored,
     feathered and blended, never swept. The state's anchor, ui_scale and offsets are not read.
   - text: the draw is a font's glyphs, and carries SL_DRAW_TEXT, which a sink may draw text by (frame.h).
   - unordered: the draw is one of a list the game rebuilds each tick in an order of its own (above), drawn in a run
     that pairs with none.
   Draws of other marks are of other runs. Fills and draws over the scene are SL_DRAW_CLASS_UNKNOWN, for core to
   class. Marks of 0 are the game's 2D centered, as before the marks were.

   A line is one pixel of the main target wide, as core's lines are, whatever GXSetLineWidth set.

   The game's 3D that it writes with GXBegin each frame, its trails, particle strips, lines and fans in the camera's
   space, draws by sl_ninja_screen_draw_world into the scene's view the port recorded, one frame mesh a draw under an id
   the port gives, so the presenter blends it with the last frame's. Its vertices are recorded in that view's world:
   the view matrix's inverse times the state's position matrix times each, as handed where the two matrices are one.
   Its lines of a width (GXSetLineWidth) are quads that wide, widened as below. Where the game sets more of GX's TEV
   than the state's one stage, its further stages, texture generators and indirect stages (sl_ninja_screen_tev), the
   world's draw takes them as the Ginja draw takes the stages the game adds: a refraction that samples a copy of the
   frame through a projected matrix, its coordinates offset by an indirect lookup, draws as on the console.

   Whoever records into the frame by other means calls sl_ninja_screen_flush first, so that the frame keeps the order
   of the screen's draws and the others'. Every frame ends with sl_ninja_screen_end_frame, before it is submitted.
   It has been tested on the null sink, and has drawn Phantasy Star Online's boot to its title in that game's port,
   checked by eye, not against the console's frames.
   A NULL screen is ignored. Game thread, as the render module's frames are. */
#ifndef SONAR_KIT_NINJA_SCREEN_H
#define SONAR_KIT_NINJA_SCREEN_H

#include <sonar/config.h>
#include <sonar/kit/ninja/ninja.h>
#include <sonar/math.h>
#include <sonar/render.h>
#include <sonar/result.h>

#include <stdint.h>

SL_EXTERN_C_BEGIN

/** The kit's screen object: its material cache, its open run and the last view it recorded. Made by
    sl_ninja_screen_create and freed by sl_ninja_screen_destroy; opaque. */
typedef struct sl_ninja_screen sl_ninja_screen;

/** GXBegin's primitives that the screen draws, as the kit takes them. */
typedef enum sl_ninja_screen_primitive {
    SL_NINJA_SCREEN_QUADS = 0,          /**< GX_QUADS: each four vertices the triangles 0-1-2 and 0-2-3 */
    SL_NINJA_SCREEN_TRIANGLES = 1,      /**< GX_TRIANGLES: each three vertices a triangle */
    SL_NINJA_SCREEN_TRIANGLE_STRIP = 2, /**< GX_TRIANGLESTRIP: triangle i of i, i + 1, i + 2, every odd one turned */
    SL_NINJA_SCREEN_TRIANGLE_FAN = 3,   /**< GX_TRIANGLEFAN: triangle i of 0, i + 1, i + 2 */
    SL_NINJA_SCREEN_LINES = 4,          /**< GX_LINES: each two vertices a line */
    SL_NINJA_SCREEN_LINE_STRIP = 5 /**< GX_LINESTRIP: each vertex after the first ends a line from the one before */
} sl_ninja_screen_primitive;

/** What a draw is, for its place on a display of another shape than the console's (sl_ninja_screen_state.kind). */
typedef enum sl_ninja_screen_kind {
    /** The fill rule, else the game's 2D, anchored by the state's anchor (the file's comment) */
    SL_NINJA_SCREEN_AUTOMATIC = 0,
    /** Over the 3D, at a place the scene's projection gives: a stretched view, its draws anchored by the anchor */
    SL_NINJA_SCREEN_OVER_SCENE = 1,
    /** The game's 2D, as SL_NINJA_SCREEN_AUTOMATIC, its view SL_VIEW_EDGES as well */
    SL_NINJA_SCREEN_EDGES = 2,
    /** The game's 2D at a point of the scene, sl_ninja_screen_state::point: where the widened scene shows it, at the
        UI scale about it */
    SL_NINJA_SCREEN_IN_SCENE = 3,
    /** The game's 2D that fills the frame behind the rest: in a stretched view, its shape kept at the frame's height,
        what is drawn past the frame's sides shown */
    SL_NINJA_SCREEN_BACKDROP = 4,
    /** As SL_NINJA_SCREEN_BACKDROP, each triangle drawn again at each frame's width over, where the display shows */
    SL_NINJA_SCREEN_BACKDROP_REPEATED = 5,
    /** As SL_NINJA_SCREEN_BACKDROP, each triangle mirrored about each of the frame's sides, where the display shows */
    SL_NINJA_SCREEN_BACKDROP_MIRRORED = 6,
    /** As SL_NINJA_SCREEN_BACKDROP, the draw's edges on the frame's sides swept to the display's */
    SL_NINJA_SCREEN_BACKDROP_HELD = 7,
    /** As SL_NINJA_SCREEN_BACKDROP_MIRRORED, subdivided across the wings with vertex alpha feathered smoothly to 0 */
    SL_NINJA_SCREEN_BACKDROP_FEATHERED = 8,
    /** As SL_NINJA_SCREEN_BACKDROP_MIRRORED, subdivided across the wings with vertex RGB blended smoothly to 0 */
    SL_NINJA_SCREEN_BACKDROP_BLENDED = 9
} sl_ninja_screen_kind;

/** A vertex as the game hands it to GX: position, RGBA8 color and texture coordinate. */
typedef struct sl_ninja_screen_vertex {
    float position[3]; /**< x, y and z, before the position matrix */
    uint8_t color[4];  /**< red, green, blue, alpha */
    float uv[2];       /**< s and t */
} sl_ninja_screen_vertex;

/** The GX state a draw is drawn in, as the game's state calls set it: the seam's record. */
typedef struct sl_ninja_screen_state {
    uint32_t struct_size SL_SIZE_INIT(sl_ninja_screen_state); /**< in C: SL_SIZE(sl_ninja_screen_state) */
    sl_mat34 position; /**< GX's current position matrix, as GXLoadPosMtxImm loaded it */
    /** GXSetProjection's matrix. For a perspective one, m[0][0], m[0][2], m[1][1], m[1][2], m[2][2] and m[2][3] are
        read; for an orthographic one, m[0][0], m[0][3], m[1][1], m[1][3], m[2][2] and m[2][3]. */
    sl_mat44 projection;
    sl_viewport viewport;     /**< GXSetViewport's: x, y, width and height in the frame's pixels, near and far */
    sl_rect scissor;          /**< GXSetScissor's: left, top, width and height in the frame's pixels */
    int32_t scissor_offset_x; /**< GXSetScissorBoxOffset's x, in pixels */
    int32_t scissor_offset_y; /**< its y */
    /** The texture the stage reads, its texels as GXLoadTexObj loaded them, through formats/gx's texture cache;
        0: the stage reads none and draws the vertex color alone. */
    sl_texture texture;
    sl_sampler_desc sampler;    /**< how the stage samples it, from its GXTexObj (sl_gx_sampler) */
    uint8_t orthographic;       /**< GXSetProjection's type: 0 GX_PERSPECTIVE, 1 GX_ORTHOGRAPHIC */
    uint8_t blend_mode;         /**< GXSetBlendMode's mode, sl_gx_blend_mode */
    uint8_t blend_source;       /**< its source factor, sl_gx_blend_factor (Ninja's NJD_COLOR_BLENDING_* in order) */
    uint8_t blend_destination;  /**< its destination factor, sl_gx_blend_factor */
    uint8_t logic_op;           /**< its logic op, sl_gx_logic_op */
    uint8_t depth_test;         /**< GXSetZMode's: 1, depth tested */
    uint8_t depth_compare;      /**< its compare, sl_gx_compare */
    uint8_t depth_write;        /**< its update: 1, depth written */
    uint8_t early_depth;        /**< GXSetZCompLoc(GX_TRUE): 1, depth tested before texturing */
    uint8_t cull;               /**< GXSetCullMode's, sl_gx_cull; GX_CULL_ALL draws no triangles */
    uint8_t alpha_compare[2];   /**< GXSetAlphaCompare's compares, sl_gx_compare */
    uint8_t alpha_reference[2]; /**< their references */
    uint8_t alpha_op;           /**< how they combine, sl_gx_alpha_op */
    /** The seam's marks (the file's comment), which GX does not have; 0 in each is the game's 2D centered. */
    uint8_t anchor; /**< an sl_anchor: of the game's 2D view, or of the draws over the scene; 0: centered */
    uint8_t kind;   /**< an sl_ninja_screen_kind */
    uint8_t text;   /**< 1: the draw is a font's glyphs, drawn with SL_DRAW_TEXT */
    /** 1: the stage reads its colours through GXSetTevSwapMode's swap tables, as GXSetTevSwapModeTable filled them,
        given in ras_swap and texture_swap. 0 reads each channel as itself, as GXInit leaves GX_TEV_SWAP0, and the two
        are not read. */
    uint8_t swapped;
    /** The rasterized colour's swap: the channel each of red, green, blue and alpha reads, 0 red to 3 alpha. */
    uint8_t ras_swap[4];
    uint8_t texture_swap[4]; /**< the texture sample's swap, as ras_swap */
    /** GXSetTevOp's mode of the stage, an sl_ninja_tev_mode, read when the state has a texture: 0 GX_MODULATE, as for
        a caller that does not give it; GX_DECAL the texture over the vertex color by the texture's alpha, the vertex
        alpha kept, as a copy of the frame drawn back over it at an alpha; GX_PASSCLR the vertex color alone, which
        reads no texture. */
    uint32_t tev_mode;
    /** A seam's mark: 1, the draw is one of a list the game rebuilds each tick in an order of its own, such as its
        particles' sprites, so its run takes an id of its frame alone, pairs with no run of the last frame and shows as
        recorded (the file's comment); 0, as for a caller that does not give it, its run pairs by its signature. */
    uint8_t unordered;
    /** The game's 2D view's own UI scale, sl_view_desc::ui_scale: 0 the display's rule, else 50 to 150 percent; a
        mark like anchor, read for SL_NINJA_SCREEN_AUTOMATIC and SL_NINJA_SCREEN_EDGES not anchored SL_ANCHOR_STRETCH,
        and for SL_NINJA_SCREEN_IN_SCENE as the scale about its point. A seam sets it for what it sizes apart from the
        rest of the game's 2D, such as a menu. */
    uint32_t ui_scale;
    int32_t ui_offset_x; /**< that view's offset in logical pixels after its scale, sl_view_desc::ui_offset_x */
    int32_t ui_offset_y; /**< its y, sl_view_desc::ui_offset_y */
    /** A mark read for SL_NINJA_SCREEN_IN_SCENE: the point of the scene the draw belongs to, as the game projected it
        (GXProject), x and y in the frame's pixels of the state's viewport. A coordinate that is not finite is read as
        the viewport's middle. */
    float point[2];
    /** A mark read for SL_NINJA_SCREEN_OVER_SCENE: the scene's view matrix the game placed the draw by, when its
        position matrix maps the vertices into that camera's eye space, as for a particle's sprite the game projected
        from the world with the tick's camera. The kit records the vertices in that view's world, the matrix's inverse
        times the position matrix times each, and gives the view this camera, so at a present between two ticks core
        shows them through the scene's blended camera (frame.h, SL_VIEW_OVER_SCENE) and they stay in the world while
        the camera moves. The kit reads the matrix in the call. NULL, as for a caller that does not give it: the
        identity, the draw where the tick's camera put it; a matrix that cannot be inverted is refused. */
    const sl_mat34* scene_view;
    /** The split-screen tile sub-rectangle in logical frame pixels (sl_view_desc::tile), read for placed 2D views
        (SL_NINJA_SCREEN_AUTOMATIC and SL_NINJA_SCREEN_EDGES not anchored SL_ANCHOR_STRETCH). Zero width or height is
        the whole frame. */
    sl_rect tile;
} sl_ninja_screen_state;

/** The object's counts since create, from sl_ninja_screen_get_stats. */
typedef struct sl_ninja_screen_stats {
    uint32_t struct_size SL_SIZE_INIT(sl_ninja_screen_stats); /**< in C: SL_SIZE(sl_ninja_screen_stats) */
    uint64_t draws;                                           /**< draws taken into runs */
    /** draws that draw nothing, recorded as nothing: a strip or fan of fewer than three vertices or a line strip of
        fewer than two, which make no primitive on GX, a viewport or scissor of no area, triangles under GX_CULL_ALL, a
        depth test that passes nothing, a blend that changes nothing and writes no depth, or a world's tev that samples
        a map without a texture */
    uint64_t empty;
    uint64_t refused;    /**< runs core refused a material, view, mesh or draw for */
    uint64_t runs;       /**< runs recorded: frame meshes and their draws */
    uint64_t views;      /**< views recorded */
    uint64_t vertices;   /**< frame mesh vertices recorded, three a triangle and two a line */
    uint64_t views_over; /**< views recorded with the id 0, past the 16 kinds of a frame that have ids */
} sl_ninja_screen_stats;

/** How sl_ninja_screen_create makes the object. */
typedef struct sl_ninja_screen_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_ninja_screen_desc); /**< in C: SL_SIZE(sl_ninja_screen_desc) */
    /** The logical frame's width, in pixels: the main target's. Only the fill rule reads it and frame_height. */
    uint32_t frame_width;
    uint32_t frame_height; /**< the logical frame's height, in pixels */
} sl_ninja_screen_desc;

/** Makes the kit's screen object for desc's frame, with its material cache. NULL for a NULL or unsized desc, when the
    render module is not running, or out of memory. Game thread. */
SL_API sl_ninja_screen* sl_ninja_screen_create(const sl_ninja_screen_desc* desc);
/** Releases the materials and frees the object, before the render module stops. An open run is dropped. NULL is
    ignored. Game thread. */
SL_API void sl_ninja_screen_destroy(sl_ninja_screen* screen);

/** Draws count vertices of primitive in the state, as GXBegin and the vertices after it drew them. SL_OK when taken
    into a run, and when it draws nothing (counted in empty). SL_ERROR_INVALID_ARGUMENT for a NULL screen, frame, state
    or vertices, an unsized state, a state field out of GX's range, an anchor core does not take (its column past
    SL_ANCHOR_STRETCH, bits other than its rows', or both rows), a kind past SL_NINJA_SCREEN_BACKDROP_BLENDED, a text
   mark past 1, a ui_scale neither 0 nor 50 to 150, an unknown primitive, more than 65535 vertices, or a count the
    primitive does not take: quads in fours, triangles in threes and lines in twos, none of them 0. A strip or fan of
    fewer than three vertices or a line strip of fewer than two draws nothing, as on GX. SL_ERROR_BUSY, counted in
    refused, when core refuses the open run this draw closes; the draw is taken all the same. SL_ERROR_OUT_OF_MEMORY,
    nothing taken, when the kit cannot hold the run's vertices. Game thread. */
SL_API sl_result sl_ninja_screen_draw(sl_ninja_screen* screen, sl_frame* frame, const sl_ninja_screen_state* state,
                                      sl_ninja_screen_primitive primitive, const sl_ninja_screen_vertex* vertices,
                                      uint32_t count);

/** Closes the open run, recording it into its frame, and forgets the last recorded view, so that the next draw records
    a view of its own after whatever the frame records meanwhile. SL_OK, also when no run is open; SL_ERROR_BUSY when
    core refused the run's material, view, mesh or draw (counted in refused); SL_ERROR_INVALID_ARGUMENT for a NULL
    screen. Game thread. */
SL_API sl_result sl_ninja_screen_flush(sl_ninja_screen* screen);
/** Ends the frame: flushes, as sl_ninja_screen_flush does, and starts the next frame of the material cache, whose
    materials nothing has drawn with for 30 frames are released. Once per frame, before it is submitted. Game thread. */
SL_API void sl_ninja_screen_end_frame(sl_ninja_screen* screen);

/** The counts since create into *out. SL_ERROR_INVALID_ARGUMENT for a NULL or unsized out, which is untouched, and for
    a NULL screen, which gives zeros. Game thread. */
SL_API sl_result sl_ninja_screen_get_stats(const sl_ninja_screen* screen, sl_ninja_screen_stats* out);

/** GX's TEV for a draw of the game's 3D past the state's one stage (sl_ninja_screen_world.tev): its counts, the stages,
    texture generators and indirect stages the game set before the draw, as GX numbers them, and the texture matrices
    and indirect matrices they read. Read as the Ginja draw reads the stages a desc gives (sl_ninja_ginja_desc.stages):
    - Stage 0 given none is the state's: the state's texture times the vertex color, or the vertex color alone, of
      texture map 0 at coordinates 0. A later stage given none is GXInit's, PASSCLR of COLOR0A0.
    - Generator 0 given none is the state's, GX_TG_MTX2x4 of GX_TG_TEX0 through GX_IDENTITY; a later one given none
      is GXInit's, GX_TG_MTX2x4 of its own coordinates through GX_IDENTITY. The vertices have one set of coordinates,
      and the position, which a generator of GX_TG_POS reads as GX reads it, before the state's position matrix.
    - A texture map's texture is the first a given stage or indirect stage gives it, else, for map 0, the state's.
      A stage that samples a map, other than by PASSCLR, or an indirect stage, whose map has no texture draws
      nothing, counted in empty.
    - A stage's use of an indirect stage is GXSetTevDirect's unless stage_indirects gives it one. A stage past
      stage_count, a generator past texgen_count and an indirect stage past indirect_count are not read. */
typedef struct sl_ninja_screen_tev {
    uint32_t struct_size SL_SIZE_INIT(sl_ninja_screen_tev); /**< in C: SL_SIZE(sl_ninja_screen_tev) */
    uint8_t stage_count;                                    /**< GXSetNumTevStages: 1 to 16 */
    uint8_t texgen_count;                                   /**< GXSetNumTexGens: 0 to 8 */
    uint8_t indirect_count;                                 /**< GXSetNumIndStages: 0 to 4 */
    uint8_t reserved;                                       /**< 0 */
    /** The TEV stages the game set, each stage at most once. NULL only with no entries. */
    const sl_ninja_ginja_stage* stages;
    uint32_t stage_entries; /**< entries in stages, at most 16 */
    /** The texture generators the game set, each coordinate at most once. NULL only with no entries. */
    const sl_ninja_ginja_texgen* texgens;
    uint32_t texgen_entries; /**< entries in texgens, at most 8 */
    /** GX's texture matrices 0 to texture_matrix_count - 1, which generators name, as the game loaded them; those past
        the count are the identity. */
    const sl_mat34* texture_matrices;
    uint32_t texture_matrix_count; /**< at most 10 */
    /** The indirect stages, entry n GX_INDTEXSTAGEn: indirect_count entries. NULL only with a count of 0. */
    const sl_ninja_indirect_stage* indirects;
    /** The stages' uses of indirect stages, each stage at most once. NULL only with no entries. */
    const sl_ninja_tev_indirect* stage_indirects;
    uint32_t stage_indirect_count; /**< entries in stage_indirects, at most 16 */
    /** GXSetIndTexMtx's matrices 0 to 2, by the matrix its GX_ITM_n, GX_ITM_Sn and GX_ITM_Tn name, in its floats:
        each entry is taken to 1024ths as GXSetIndTexMtx takes it, truncated, in signed 11 bits. */
    float indirect_matrices[3][2][3];
    int8_t indirect_scale_exp[3]; /**< their scale exponents, each -17 to 14 */
    uint8_t reserved2;            /**< 0 */
    /** Each texture map's size in texels, width then height, as its GXTexObj gives it; 0 and 0: not given. GX scales
        each set of coordinates by the size of a map read at them, the last TEV stage's, else the last indirect
        stage's; where that map's size is given, the draw's coordinates are scaled by it, as on the console, and
        otherwise by the size of the texture each read samples. */
    uint16_t map_sizes[8][2];
} sl_ninja_screen_tev;

/** A draw of the game's 3D for sl_ninja_screen_draw_world: the view matrix it is drawn under, the frame mesh's id, the
    width of its lines, its class, and the TEV the game set past the state's one stage. */
typedef struct sl_ninja_screen_world {
    uint32_t struct_size SL_SIZE_INIT(sl_ninja_screen_world); /**< in C: SL_SIZE(sl_ninja_screen_world) */
    /** The view's view matrix, world to eye, as the port recorded the view with; NULL: the identity. */
    const sl_mat34* view;
    /** The frame mesh's id (sl_frame_mesh): the same from frame to frame for the same strip, so the presenter blends
        it with the last frame's; 0 inside an owner gives the owner's next, and outside any none. */
    uint64_t id;
    /** GXSetLineWidth's width, in sixths of a pixel of the frame the state's viewport is in: lines of a width other
        than 0 are drawn as quads that wide; 0 draws core's lines, one pixel wide. Triangles do not read it. */
    uint32_t line_width;
    sl_draw_class cls; /**< the draw's class; SL_DRAW_CLASS_UNKNOWN for core to class */
    /** GX's TEV past the state's one stage; NULL: the state's stage alone, as a world of the size before this field. */
    const sl_ninja_screen_tev* tev;
} sl_ninja_screen_world;

/** Draws count vertices of primitive in the state as the game's 3D, into view, the scene's view the port recorded
    with world's view matrix: one frame mesh of world's id, its vertices in the view's world (the file's comment), and
    one draw of world's class into view, colored white. It first closes the open run and forgets the last recorded
    view, as sl_ninja_screen_flush does, so the frame keeps the order of the draws. The material is the state's, as
    sl_ninja_screen_draw makes it, with world's tev where it gives one (sl_ninja_screen_tev): then the draw binds each
    texture map its stages and indirect stages read, sets each generator's texture matrix as a transform of the frame
    under an id made of world's id, recorded SL_XFORM_LERP, a generator of GX_TG_POS's taken to the view's world, and
    passes the indirect matrices, and the coordinates' sizes where the tev gives them, as the combiner's values. The
    state's viewport, scissor, scissor box offset and marks are the view's, and place nothing; its projection and its
    viewport's size are read only for a wide line. A line of a width is drawn as GX widens it: each segment, through
    the projection and the viewport, is widened across its longer axis on the screen, up and down for a segment wider
    than it is tall and left and right for one taller, by half the width on each side at each end, as two triangles
    that are not culled. A segment that crosses the projection's near plane is cut there, and one wholly nearer is six
    vertices at one point, so the mesh's vertex count is the draw's whatever the camera.
    SL_OK when recorded, and when it draws nothing (counted in empty), as sl_ninja_screen_draw.
    SL_ERROR_INVALID_ARGUMENT as sl_ninja_screen_draw, and for a NULL or unsized world, a view of id 0, a view matrix
    without an inverse, a class past SL_DRAW_CLASS_HUD, or an unsized tev or one GX would misread: a count out of its
    range, entries past their most, NULL entries with a count, a stage, generator or stage's use given twice, or a
    field out of GX's range. SL_ERROR_BUSY, counted in refused, when core refuses the open run it closes, this draw
    recorded all the same, or this draw's material, mesh, texture transform or draw, which leaves it unrecorded.
    SL_ERROR_OUT_OF_MEMORY, nothing recorded but the closed run, when the kit cannot hold its vertices. Counted in
    draws, runs and vertices as a run of its own. Tested on the null sink. Game thread. */
SL_API sl_result sl_ninja_screen_draw_world(sl_ninja_screen* screen, sl_frame* frame, sl_view view,
                                            const sl_ninja_screen_world* world, const sl_ninja_screen_state* state,
                                            sl_ninja_screen_primitive primitive, const sl_ninja_screen_vertex* vertices,
                                            uint32_t count);

SL_EXTERN_C_END

#endif
