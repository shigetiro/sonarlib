// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Recording a frame: views, transforms and their identity, lights, draws, models and their instances, frame meshes,
   particles, copies and snaps, and the submit that hands the frame to the presenter. Part of render.h.

   A recording call refused for an invalid argument counts as a problem in sl_render_stats, and one refused because
   the frame is full as an overflow, as each call says. */
#ifndef SONAR_RENDER_FRAME_H
#define SONAR_RENDER_FRAME_H

#include <sonar/config.h>
#include <sonar/math.h>
#include <sonar/result.h>
#include <sonar/render/resources.h>

SL_EXTERN_C_BEGIN

/** A view of the frame being recorded (sl_frame_view): valid in that frame only, and nothing frees it. A later frame
    refuses it as not of that frame, but for the frame 4095 frames later, which cannot tell it apart. A zero id is no
    view. */
typedef struct sl_view {
    uint32_t id; /**< opaque; 0: none */
} sl_view;

/** A transform of the frame being recorded (sl_xform_set, sl_xform_set_joint): valid in that frame only, as a view
    is, and nothing frees it. A zero id is no transform. */
typedef struct sl_xform {
    uint32_t id; /**< opaque; 0: none */
} sl_xform;

/** A light of the frame being recorded (sl_frame_light): valid in that frame only, as a view is, and nothing frees
    it. A zero id is no light. */
typedef struct sl_light {
    uint32_t id; /**< opaque; 0: none */
} sl_light;

/** The frame being recorded. */
typedef struct sl_frame sl_frame;

/* ---- Identity ---------------------------------------------------------------------------------------------- */

/** A transform's identity from an owner and an ordinal within it. The owner is a pointer or an integer: an
    object, a model, an actor. The ordinal, below 2^24, tells the owner's transforms apart: a joint, a part. Never
    0. The owner fills bits 24 to 62, the ordinal bits 0 to 23, and bit 63 is set. Pure: any thread.

    A pointer owner makes ids, and so frame hashes, differ from run to run; integer owners keep them stable. */
static inline uint64_t sl_id_make(uint64_t owner, uint32_t ordinal) {
    uint64_t x = owner + 0x9e3779b97f4a7c15ull; /* splitmix64 */
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    x ^= x >> 31;
    return (1ull << 63) | ((x >> 25) << 24) | (uint64_t)(ordinal & 0xffffffu);
}

/** sl_id_make for an owner that is a pointer or an integer, cast for it. Pure: any thread. */
#define SL_ID(owner, ordinal) sl_id_make((uint64_t)(uintptr_t)(owner), (uint32_t)(ordinal))

/* ---- Recording --------------------------------------------------------------------------------------------- */

/** A view's target (sl_view_desc.target): the main target, at the render scale. */
#define SL_TARGET_MAIN 0u
/** A view's target (sl_view_desc.target): the 2D layer, drawn over the main target in each window, at the window's
    resolution, before the overlay. Its viewports and scissors are the main target's logical pixels, placed as there
    and scaled to where the window shows them, so its text and icons stay sharp at any render scale. It has no depth:
    its draws neither test nor write it. Its views clear color alone, over what the window shows there, and nothing
    copies from it. */
#define SL_TARGET_LAYER 1u

/** Where a view draws, in the main target's logical pixels (sl_render_desc's width and height) from the frame's
    top-left corner, and the depths it maps to. */
typedef struct sl_viewport {
    /** @name Area */
    /** @{ */
    /** The left column, top row, width and height. A zero width or height is the whole frame. A negative or NaN
        width or height is reported at submit; the GPU sink draws no view whose viewport has a negative size or a
        value that is not finite. */
    float x, y, width, height;
    /** @} */
    /** The depth the near plane maps to, 0 to 1, clamped; 0 for both: 0 to 1. */
    float min_depth, max_depth; /**< the depth the far plane maps to, the same way */
} sl_viewport;

/** A rectangle in the main target's logical pixels, from the frame's top-left corner: a view's scissor or a copy's
    source. */
typedef struct sl_rect {
    /** The left column. */
    int32_t x, y; /**< the top row */
    /** The width; 0: the whole frame, for a scissor and a copy's source alike. */
    uint32_t width, height; /**< the height */
} sl_rect;

/** World to eye, then eye to clip. Clip space has x and y from -w to w, y up, and depth from 0 (near) to w (far):
    the GPU sink's depth test passes fragments nearer than or as near as what is drawn. */
typedef struct sl_camera {
    sl_mat34 view;       /**< world to eye */
    sl_mat44 projection; /**< eye to clip */
} sl_camera;

/** Where a view, or a draw in a stretched view, goes when the display is wider than the logical size
    (sonar.video.widescreen, window.h). The logical size stays the game's: viewports, scissors and copies keep their
    logical pixels, and the display adds columns on both sides.
    An anchor is a column, one of the first four, which may be joined with | to one row, SL_ANCHOR_TOP or
    SL_ANCHOR_BOTTOM; with neither the row is the middle. A value with another bit, or with both rows, is unknown: the
    null sink reports it, and the GPU sink does not draw such a view. The display adds no rows, so a row only names the
    row that the UI scale holds (sonar.video.ui_scale, window.h), for what the scale acts on: a view of the game's 2D
    (SL_VIEW_2D), and a draw anchored left or right in a stretched view. Elsewhere a row does nothing. */
typedef enum sl_anchor {
    /** A view: at its size, in the middle of the display. A draw in a stretched view: as the widened projection
        shows it, so 3D content sees further to the sides and 2D content keeps its shape in the middle. */
    SL_ANCHOR_CENTER = 0,
    /** Against the display's left edge, at any size and shape of the display: a view at its size, or a view of the
        game's 2D at the UI scale. A draw in a stretched view: against its widened viewport's left edge. */
    SL_ANCHOR_LEFT = 1,
    SL_ANCHOR_RIGHT = 2, /**< the same against the right edge */
    /** A view: widened across the display, its viewport and scissor stretched and its projection widened, so its
        vertical field of view and shapes stay as they were. A draw in a stretched view: stretched across it, as the
        game drew it. */
    SL_ANCHOR_STRETCH = 3,
    SL_ANCHOR_TOP = 0x10,   /**< a row: the UI scale holds the frame's top row */
    SL_ANCHOR_BOTTOM = 0x20 /**< a row: the UI scale holds the frame's bottom row */
} sl_anchor;

/** @name sl_view_desc.flags */
/** @{ */
/** Clears the view's color to clear_color before its draws. A view clears only inside its viewport and scissor. Each
    present starts from a black target at far depth, so the first view need not clear. */
#define SL_VIEW_CLEAR_COLOR 0x1u
#define SL_VIEW_CLEAR_DEPTH 0x2u /**< clears its depth to clear_depth, as SL_VIEW_CLEAR_COLOR clears color */
/** The view is of the game's 2D: its menus, text and HUD, laid out against the screen and not seen through a camera. A
    kit sets it on the views of its middleware's 2D. The GPU sink draws such a view's logical frame at the UI scale
    (sonar.video.ui_scale, window.h) about its anchor, above 100 only one anchored at a corner, one anchored left or
    right against the display's edge, or at the view's own UI scale and offset (sl_view_desc::ui_scale): its
    viewport and scissor are placed so, and its projection is as given, so all it draws scales together, and views of
    one anchor stay in register. Without the flag a view is the game's frame as it drew it, at its size, a left or right
    one against the display's edge. On a view anchored SL_ANCHOR_STRETCH the flag does nothing. For a view of either
    target. */
#define SL_VIEW_2D 0x4u
/** The view of the game's 2D (SL_VIEW_2D) has content that reaches the frame's left or right edge, a rule or a bar
    with no artwork, which a wider display carries to its own edges. Its viewport and scissor reach the display's
    sides. A vertex within one logical pixel of the frame's left or right edge is drawn at the display's edge; a vertex
    past an edge moves as far as the edge does, so it stays as far past it and is still clipped; every other vertex is
    placed as the view's anchor and the UI scale place it, as without the flag. The test is made on the vertex's place
    in the logical frame, after its projection. At the logical width (sonar.video.widescreen off), on a view anchored
    SL_ANCHOR_STRETCH, or on a view without SL_VIEW_2D, the flag does nothing; the null sink reports it on a view
    without SL_VIEW_2D. The GPU sink moves the vertices in a shader of its own, with specialized shaders
    (sonar.video.specialized_shaders): until a draw's is made, or without them, its vertices are placed as without
    the flag. */
#define SL_VIEW_EDGES 0x8u
/** The view renders the game's own shadow map: the casters drawn from its light, into a copy (sl_frame_copy) that
    the game's receivers then project onto the scene. A kit or port marks it once, at the seam that opens the view. It
    is never the scene: its draws cast, receive and give no light, it lends no camera to the lights, the effects or the
    shadows, and its draws are the class SL_DRAW_CLASS_BLOB_SHADOW. While sonarlib's own shadows are on
    (sonar.video.shadows) its draws are hidden, as a game's blob shadows are, so its clears and copies still run and
    the copy holds the clear, which the game's receivers, blending by its alpha, then leave unseen: the scene has one
    set of shadows, not both. With the shadows off it draws as the game drew it. For a view of the main target. */
#define SL_VIEW_SHADOW_MAP 0x10u
/** The view draws over the finished scene, not into it: what the game puts on the screen at the places its projection
    gives, a lens flare, a glare or a particle's sprite. A kit sets it on such views of its middleware's 2D. Such a
    view is never the scene view the present's effects read (bloom and ambient occlusion, render.h), and one after the
    first view of the scene and before the effect point is drawn at the point, after the effects, in its order among
    the others marked so: the occlusion does not darken it nor the bloom spread it, while the scene's views after it
    keep their places before the effects. One that a copy, a clear or a view marked neither this nor SL_VIEW_2D and not
    in perspective (a fade or a bar across the scene) follows before the point stays in its place, so what the copy
    holds and what the others cover do not change. Otherwise the view is the scene's: placed by its anchor, its draws
    classed, lit and paired as without the flag. One with the view matrix and the target of the scene view before
    it, the last view marked neither this, SL_VIEW_2D nor SL_VIEW_SHADOW_MAP and in perspective, so its draws in that
    view's world, shows at a present between two ticks through the camera that view shows
    (sonar.video.smooth_motion), paired, cut or new as that view is, and through its projection when the two
    projections are the same: a particle's sprite recorded so stays where the world shows it while the camera moves.
    With SL_VIEW_2D the flag does nothing; the null sink reports both. For a view of the main target. */
#define SL_VIEW_OVER_SCENE 0x20u
/** @} */

/** A view, for sl_frame_view: its target, camera, area and clears. */
#if defined(_MSC_VER) && !defined(__clang__)
#pragma warning(push)
#pragma warning(disable : 4324) /* structure was padded due to alignment specifier */
#endif
typedef struct sl_view_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_view_desc); /**< in C: SL_SIZE(sl_view_desc) */
    uint32_t target;                                 /**< SL_TARGET_* */
    sl_camera camera;                                /**< world to clip */
    sl_viewport viewport;                            /**< where it draws, and its depths */
    /** Where its draws and clears may write: a zero width is no scissor. With a nonzero width it is clamped to the
        frame, and a zero height leaves no pixel inside. */
    sl_rect scissor;
    /** Matches the view with the previous frame's to blend the camera; 0: its place among the frame's views, where
        the previous frame's view had no id and is alike: the same target, both orthographic or both not, and both
        SL_VIEW_2D or neither. Otherwise the view has no previous: its camera does not blend and has no history. */
    uint64_t id;
    uint32_t flags;      /**< SL_VIEW_* */
    sl_vec4 clear_color; /**< with SL_VIEW_CLEAR_COLOR, the color to clear to: RGBA, 0 to 1 */
    /** With SL_VIEW_CLEAR_DEPTH, the depth to clear to, 0 (near) to 1 (far), clamped; NaN clears to far. Unlike
        other fields, 0 is no default: it clears to the near plane, which no draw passes a less-than test against,
        so an ordinary clear sets 1. */
    float clear_depth;
    sl_anchor anchor; /**< on a display wider than the logical size, and at a UI scale; 0: centered, the middle row */
    /** The UI scale this view of the game's 2D is drawn at about its anchor, in percent from 50 to 150, in place of
        the display's rule: for a kit that sizes part of its game's 2D, a menu, apart from the rest, which follows
        sonar.video.ui_scale. 0: the display's rule, the setting at a corner and at most 100 elsewhere. Read only on a
        view with SL_VIEW_2D whose anchor is not SL_ANCHOR_STRETCH; the null sink reports any other value, and the GPU
        sink draws it as 0. Aligned to 8 bytes, so it starts past the padding that ended the struct before it grew. */
    SL_ALIGNAS(8) uint32_t ui_scale;
    /** Moves this view of the game's 2D on the display by whole logical pixels, x right and y down, after its anchor
        and UI scale place it: for a kit that lays its game's 2D out anew where the game's own places would overlap at
        the UI scale. Read as ui_scale is; 0 moves nothing. This is x, whole logical pixels right. */
    int32_t ui_offset_x;
    int32_t ui_offset_y; /**< the same move's y, whole logical pixels down */
    /** The sub-rectangle of the logical frame this view of the game's 2D is placed within, in logical pixels from the
        frame's top-left corner, for split-screen tiles: a zero width or height is the whole frame. On a wider display
        the tile's left and right edges map proportionally across the display's columns, matching where a stretched
        view over that tile lands; the view's anchor and UI scale hold the tile's corners, edges or middle, and its
        scissor is clamped to the tile's widened display bounds so scaled draws stay inside the tile. Read as ui_scale
        is. */
    sl_rect tile;
} sl_view_desc;
#if defined(_MSC_VER) && !defined(__clang__)
#pragma warning(pop)
#endif

/** Whether a view spans a logical size `width` pixels wide, as the sinks read a view's columns: 1 when its viewport is
    the whole target, as one of no width or no height is, or begins at or left of column 0 and ends at or right of
    column `width`, and its scissor is none, as one of no width is, or does the same. 0 otherwise, and for a NULL view
    and a width of 0. Its projection is not read. It is for a kit's rules: what its middleware draws from edge to edge
    of such a view, a fade's rectangle, covers the frame's width, and the kit stretches it across a wider display. It
    reads only its arguments. Any thread, with or without the render module. */
SL_API int sl_view_spans_width(const sl_view_desc* view, uint32_t width);

/** The anchor of a view by its shape, for a logical size `width` pixels wide: the rule a kit marks its views by when
    its middleware says no more of a view than its projection, viewport and scissor. SL_ANCHOR_STRETCH for a perspective
    view of the whole width: its projection's last row has a nonzero column before the last, so clip w follows the
    position, and it spans the width (sl_view_spans_width). It is a camera's view of a scene, which has more to show at
    the sides. SL_ANCHOR_CENTER for every other view: an orthographic one, laid out against the frame in its pixels, and
    a view of part of the width, which sits among what is drawn around it. Also for a NULL view and a width of 0. It is
    a default: a kit that knows what a view is for sets the anchor from that. It reads only its arguments. Any thread,
    with or without the render module. */
SL_API sl_anchor sl_view_default_anchor(const sl_view_desc* view, uint32_t width);

/** The anchor nearest a rectangle laid out in a logical frame frame_width by frame_height pixels, x and y its top left
    corner: the rule a kit marks a piece of its middleware's 2D by, a HUD window or a gauge, when the game places it by
    a position on the console's frame and says no more of where it belongs. The rectangle's center is read against the
    frame in thirds. In the left third it is SL_ANCHOR_LEFT, in the right third SL_ANCHOR_RIGHT, and between them, at
    either line too, SL_ANCHOR_CENTER. In the top third that is joined with SL_ANCHOR_TOP, in the bottom third with
    SL_ANCHOR_BOTTOM, and between them it is the middle row. So a status in a corner keeps to the display's corner, a
    bar along the bottom's middle stays in the middle, and a window in the middle of the frame stays centered. A
    negative width or height reads the rectangle from x and y the other way. SL_ANCHOR_CENTER for a frame of no width
    or height, and for a value that is not a finite number. It reads only its arguments. Any thread, with or without
    the render module. */
SL_API sl_anchor sl_anchor_of_rect(float x, float y, float width, float height, uint32_t frame_width,
                                   uint32_t frame_height);

/** The UI scale in percent at which the game's 2D anchored `anchor` is drawn at the UI scale ui_scale
    (sonar.video.ui_scale, window.h, held to its range of 50 to 150): the display's rule, which a view of the game's 2D
    of no UI scale of its own (sl_view_desc::ui_scale 0) and the HUD's windows (sl_panel_layout_run) follow. At a
    corner, an anchor of the left or right column and of the top or bottom row, it is ui_scale; elsewhere at most 100,
    the game's own size, so that what stands in the middle or along an edge never grows past the console's share of
    the height. 100 for an anchor core does not take. It is the size a kit draws by what it places itself, as the game's
    2D drawn at a point of the scene. It reads only its arguments. Any thread, with or without the render module. */
SL_API uint32_t sl_anchor_ui_scale(uint32_t anchor, uint32_t ui_scale);

/** Ties a view to a rectangle of the game's 2D laid out in a logical frame frame_width by frame_height pixels, x and y
    its top left corner: the rule a kit marks a view by that the game draws inside a HUD window or gauge through a
    camera of its own, a radar's map, an area map or a portrait. The view takes SL_VIEW_2D and the rectangle's anchor
    (sl_anchor_of_rect), so its viewport and scissor are placed on the display as the 2D drawn in that rectangle is:
    against the same edge or corner, at the same UI scale about it (sonar.video.ui_scale, window.h). Its camera,
    viewport and scissor are left as given, so what it draws scales with them and keeps its shape, and its other flags
    are kept. As any view of the game's 2D, its draws are the HUD's (SL_DRAW_CLASS_HUD), and the effects and the added
    lights take it for no view of the scene. SL_ERROR_INVALID_ARGUMENT for a NULL view, or one whose struct_size is
    not this library's, which it leaves as it was. It reads and writes only its arguments. Any thread, with or without
    the render module. */
SL_API sl_result sl_view_tie_to_rect(sl_view_desc* view, float x, float y, float width, float height,
                                     uint32_t frame_width, uint32_t frame_height);

/** A window of a game's 2D, a panel, for sl_panel_layout_run: where the game rests it on its logical frame, and what
    it is. An array element. */
typedef struct sl_panel {
    /** Where it rests, x and y its top left corner, in the frame's logical pixels: where an opening or closing window
        slides or grows toward. It is read within the frame. A window of no width or no height gives no place of its
        own, as one a callback draws where the callback places it. This is x. */
    float x;
    float y;        /**< its top edge, in the frame's logical pixels */
    float width;    /**< its width, in the frame's logical pixels */
    float height;   /**< its height, in the frame's logical pixels */
    uint32_t flags; /**< SL_PANEL_* */
} sl_panel;

/** @name sl_panel flags */
/** @{ */
/** A menu's window, opened on the player's call: drawn at the menus' scale and laid out clear of the HUD. A window
    without it is the HUD's, on screen through play, which follows sonar.video.ui_scale. */
#define SL_PANEL_MENU 0x1u
/** A HUD window open and drawn in its last frame: it holds its place, and a menu keeps clear of it, unless a menu's
    block covers its middle on the frame, as the game lets a menu hide what it opens over. A HUD window without it, one
    closing or open with nothing drawn, holds no place. */
#define SL_PANEL_SHOWN 0x2u
/** A window that joins no block and keeps the frame's middle: one the game places in the scene's frame, as a speech
    balloon at its speaker's projected head. */
#define SL_PANEL_ALONE 0x4u
/** @} */

/** Where sl_panel_layout_run places a window: the marks its draws, and the views tied to it, take. An array element. */
typedef struct sl_panel_place {
    /** The rectangle of the window's block on the frame, x and y its top left corner: the views the window's draws
        open are tied to it (sl_view_tie_to_rect). 0 by 0 for a window of no block. This is x. */
    float x;
    float y;           /**< the block's top edge, in the frame's logical pixels */
    float width;       /**< the block's width */
    float height;      /**< the block's height */
    uint32_t anchor;   /**< the block's sl_anchor: its first window's (sl_anchor_of_rect); SL_ANCHOR_CENTER for none */
    uint32_t ui_scale; /**< for sl_view_desc::ui_scale: 0, the display's rule, or the menus' scale */
    int32_t offset_x;  /**< for sl_view_desc::ui_offset_x: whole logical pixels right */
    int32_t offset_y;  /**< for sl_view_desc::ui_offset_y: whole logical pixels down */
} sl_panel_place;

/** The windows of one root of a game's 2D, the windows it draws as siblings, and the display they are laid out on,
    for sl_panel_layout_run. */
typedef struct sl_panel_layout_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_panel_layout_desc); /**< in C: SL_SIZE(sl_panel_layout_desc) */
    /** The logical frame the game lays its windows out in: sl_target_layout's width. */
    uint32_t frame_width;
    uint32_t frame_height; /**< the logical frame's height, sl_target_layout's height */
    /** The display's logical columns: the frame's width and the columns the display adds (sl_target_layout's width
        plus added_columns). Less than the frame's width is read as its width. */
    uint32_t columns;
    /** sonar.video.ui_scale in percent (sl_target_layout::ui_scale), held to its range of 50 to 150. */
    uint32_t ui_scale;
    /** The windows, in the order the game opened them, the order it draws them in. */
    const sl_panel* panels;
    uint32_t panel_count; /**< panels' count */
    /** Logical-pixel proximity within which two sibling panels merge into one layout block; 0 (and descriptors before
        this field) defaults to 10.0. Negative or non-finite values are invalid. */
    float group_gap;
    /** Minimum logical-pixel separation kept between non-overlapping menu blocks and held HUD panels; 0 (and
        descriptors before this field) defaults to 4.0. Negative or non-finite values are invalid. */
    float avoid_margin;
} sl_panel_layout_desc;

/** A game's windows laid out on a display: the rule a port's or kit's windows are drawn by on any display and at any
    UI scale, which sl_panel_layout_run states. It keeps the last few runs' results, so a frame whose windows and
    display are as before costs a comparison, the blocks of the runs since sl_panel_layout_begin, and the menus' scale.
    One thread at a time. It needs no render module. */
typedef struct sl_panel_layout sl_panel_layout;

/** Creates a layout, with no runs and the menus' scale 100; NULL when out of memory. Any thread. */
SL_API sl_panel_layout* sl_panel_layout_create(void);
/** Frees a layout. NULL is ignored. */
SL_API void sl_panel_layout_destroy(sl_panel_layout* layout);
/** Starts a frame's 2D: forgets the blocks of the runs before, which sl_panel_layout_place_rect reads. The kept results
    and the menus' scale stay. NULL is ignored. */
SL_API void sl_panel_layout_begin(sl_panel_layout* layout);

/** Lays out one root's windows on the display and writes each window's place to places[i], one per window.
    - Blocks. Windows whose rectangles touch, or stand within 10 logical pixels, are one block, which moves and scales
      as one: a menu and its sub-windows, a status and its gauges. At the UI scale 100 any windows join; at any other
      only windows of one kind, the HUD's or the menus' (SL_PANEL_MENU). A block takes the anchor of its first
      window in the array (sl_anchor_of_rect of its rectangle), so a window that opens beside a block joins it where it
      is, and a block in a corner keeps to the display's corner. A window of no size, or with SL_PANEL_ALONE, joins
      none. The first 64 windows join blocks; each one past them is a block of its own.
    - The HUD's blocks follow the display's rule (ui_scale 0: the setting at a corner, at most 100 elsewhere), never
      moved, so the HUD stays still when a menu opens.
    - The menus' blocks, at a UI scale other than 100, are drawn at the menus' scale, never under 100, the game's own
      size, and at most the UI scale and 150: the greatest at which every menu's block finds a place on the display
      clear of the HUD windows that hold a place (SL_PANEL_SHOWN) and of the menus' blocks before it, with 4
      logical pixels between. A block that overlaps where its anchor puts it is moved by the fewest whole logical
      pixels, right or left and down or up, that clear it: past an edge of a block laid before it, or back onto the
      display. At 100, where no block moved alone finds a place, the blocks are moved together, the fewest pixels in
      all, within a bounded search; a block that still finds none stays where its anchor puts it.
    - At the UI scale 100 every block follows the display's rule: the console's layout on any display.
    - A window of no size takes the menus' scale while a menu's block is open, and the display's rule otherwise; the
      port anchors it by what it draws. One with SL_PANEL_ALONE takes the display's rule and the frame's middle.
    The run's blocks are added to those since sl_panel_layout_begin, up to 64. A run whose windows and display are one
    of the last four kept is not laid out again. SL_ERROR_INVALID_ARGUMENT for a NULL layout or desc, a desc whose
    struct_size is not this library's, a frame of no size, or NULL panels or places with a count. */
SL_API sl_result sl_panel_layout_run(sl_panel_layout* layout, const sl_panel_layout_desc* desc, sl_panel_place* places);

/** The place of what a game's 2D draws outside its windows by a window's place on the frame, as a press's flash
    placed from a palette's place: the place of the first block of the runs since sl_panel_layout_begin whose rectangle
    holds the middle of the rectangle x, y, width by height, written to *out. 1 when one does; 0, with *out left as it
    was, when none does, or for a NULL layout or out. */
SL_API int sl_panel_layout_place_rect(const sl_panel_layout* layout, float x, float y, float width, float height,
                                      sl_panel_place* out);

/** The menus' scale in percent of the last run with a menu's block, which a menu's backdrop and the scene a menu
    moves follow: 100 at the UI scale 100, and before any such run. 100 for a NULL layout. */
SL_API uint32_t sl_panel_layout_menu_scale(const sl_panel_layout* layout);

/** 1 when the menus and the HUD are drawn at one scale at the UI scale ui_scale, the game's own 100, so a menu joins
    the HUD's windows it touches into one block as on the console; 0 at any other, where the menus are sized apart
    (sl_panel_layout_run). It reads only its argument. Any thread. */
SL_API int sl_panel_layout_one_scale(uint32_t ui_scale);

/** The ids of a frame's views by their kind: the ids a recorder gives its views so that each pairs with the last
    frame's view of the same kind, and a view the game adds or drops moves no view of another kind to its place.
    A view's kind is its tag, its target, whether its projection is orthographic (its last row's first three columns
    are 0), whether it is SL_VIEW_2D, whether it is SL_VIEW_EDGES, and its anchor. Its id is sl_id_make of the owner
    plus the kind's key and the count of views of that kind before it in the frame. Up to 16 kinds a frame have ids; a
    view of a kind past them has the id 0, which core pairs by its place. A recorder holds one, begins it each frame
    and asks it for each view's id before sl_frame_view; one thread at a time. It needs no render module. */
typedef struct sl_view_ids sl_view_ids;

/** Creates the counts of a frame's views, begun with the owner 0; NULL when out of memory. Any thread. */
SL_API sl_view_ids* sl_view_ids_create(void);
/** Frees the counts. NULL is ignored. */
SL_API void sl_view_ids_destroy(sl_view_ids* ids);
/** Starts a frame: no kinds and no counts, the ids under `owner`, a recorder's own constant, such as a few letters
    of its name in bytes. A kind's key is below 2^54 and added to the owner before sl_id_make, so the sums of two
    owners more than 2^54 apart never meet. NULL is ignored. */
SL_API void sl_view_ids_begin(sl_view_ids* ids, uint64_t owner);
/** The id of the next view of view's kind under its tag: the recorder's own class of the view, such as a clear, a
    scene or a split screen's tile. It counts the view, so the next of its kind has the next id: call it once per
    view, before sl_frame_view. A view the frame refuses stays counted: core refuses a view only when the frame is not
    being recorded or is full, and then every later one too. 0 for a NULL ids or view, a view whose struct_size is
    wrong, and a view of a kind past the frame's 16. */
SL_API uint64_t sl_view_ids_next(sl_view_ids* ids, const sl_view_desc* view, uint32_t tag);

/** @name sl_xform_set flags */
/** @{ */
#define SL_XFORM_LERP 0x1u /**< blend the matrix element by element instead of decomposed: for shear */
#define SL_XFORM_SNAP 0x2u /**< show this frame's matrix unblended, as sl_xform_snap */
/** @} */

/** A range of a mesh: indices, or vertices for an unindexed mesh. */
typedef struct sl_range {
    uint32_t first; /**< the first index, or vertex */
    uint32_t count; /**< 0: to the end */
} sl_range;

/** What a draw is, for the passes that read scenes. A kit states one where it knows; core finds every draw's class
    while something reads them, a rule file's or a 2D view's winning over the kit's, from the frame's state and its
    moves across ticks. */
typedef enum sl_draw_class {
    SL_DRAW_CLASS_UNKNOWN = 0,     /**< not stated */
    SL_DRAW_CLASS_WORLD = 1,       /**< the scene's solid parts: ground, walls and objects */
    SL_DRAW_CLASS_CHARACTER = 2,   /**< a skinned figure */
    SL_DRAW_CLASS_SKY = 3,         /**< a backdrop that follows the camera */
    SL_DRAW_CLASS_WATER = 4,       /**< a water surface */
    SL_DRAW_CLASS_EFFECT = 5,      /**< an effect: particles, trails, glows */
    SL_DRAW_CLASS_BLOB_SHADOW = 6, /**< a shadow drawn as a dark shape on the ground */
    SL_DRAW_CLASS_HUD = 7          /**< the game's 2D: menus, text and HUD */
} sl_draw_class;

/** @name sl_draw_desc.flags */
/** @{ */
/** The draw stays put: its first transform has not moved since core first saw it, or it has none and draws no frame
    mesh. Core finds this flag and the next four as it classes draws, while something reads classes: a kit's are
    ignored, and a rule file may add or remove each. No sink reads it. */
#define SL_DRAW_STATIC 0x1u
/** The draw's material lights a lighting channel (sl_combiner_lighting). Found by core, as SL_DRAW_STATIC is. A draw
    in such a material receives shadows only with it and SL_DRAW_RECEIVES_SHADOWS. */
#define SL_DRAW_LIT 0x2u
/** An opaque draw that writes depth: a character's, or the world's with SL_DRAW_LIT. A part of the world whose
    material lights no channel, a prelit one, has its shade in its colors already, so core does not find this flag
    for it; a rule file's +casts_shadows makes it cast. Found by core, as SL_DRAW_STATIC is. Only draws with it cast
    shadows (sonar.video.shadows, window.h), but for the added lights' ray shadows, which a prelit one casts too
    unless a rule file's -casts_shadows says not (SL_RAY_MASK_OCCLUDES, dev/render.h). */
#define SL_DRAW_CASTS_SHADOWS 0x4u
/** A world, character or water draw. Found by core, as SL_DRAW_STATIC is. Only draws with it receive shadows: in a
    material that lights a channel, with SL_DRAW_LIT, on the key light's share of its lighting; in one that lights
    none, a prelit one, on its color (sl_render_set_shadows, dev/render.h). */
#define SL_DRAW_RECEIVES_SHADOWS 0x8u
/** A draw that reflects: flat, level water, or a glossy surface of the world at any angle (an opaque world draw that
    writes depth, whose material is environment-mapped or whose paint is smooth), a floor or a wall alike. Found by
    core, as SL_DRAW_STATIC is; a rule file's +reflective or -reflective sets it. With reflections on
    (sonar.video.reflections, window.h), the GPU sink blends Fresnel's share of what such a draw reflects into it. */
#define SL_DRAW_REFLECTIVE 0x10u
/** The draw may be drawn in any order among the order-independent draws recorded next to it in its view, with no other
    draw of the view between them; draws without it keep their place. Sinks draw such a run's draws that differ only in
    their transforms and anchor together, the GPU sink as instances of one draw. For draws whose result does not depend
    on order, such as opaque ones that test and write depth. */
#define SL_DRAW_ORDER_INDEPENDENT 0x20u
/** The draw gives light: with added lights on (sonar.video.added_lights) it adds a light at the center of its mesh's
    box, or of each group of its triangles apart from the others (sl_frame_scene_light gives one by place). A kit may
    state it; core also sets it on the draws whose material adds its color and lights no channel that it
    classes as effects, frame meshes and particle sets among them, or as static parts of the world that the material
    fogs, and a rule file's +gives_light sets it. */
#define SL_DRAW_GIVES_LIGHT 0x40u
/** The draw is text: a font's glyphs, sampled from a page of them at the size the font was drawn for. A kit states it
    where its middleware draws a font. Core passes it to the sinks as given and classes nothing by it, and a rule file
    neither adds nor removes it. The GPU sink smooths such a draw's glyphs while sl_render_set_smooth_text asks
    (sonar/dev/render.h, sonar.video.smooth_text). */
#define SL_DRAW_TEXT 0x80u
/** The draw's frame mesh is 2D that the game builds anew each tick, a menu's, a HUD's or text's, and its id is the
    kit's, made from what the mesh is and its place among the frame's like meshes rather than given by the game. A kit
    states it. While sl_render_set_smooth_motion asks (sonar/dev/render.h, sonar.video.smooth_motion), the presenter
    matches such a frame mesh as any other (sl_frame_mesh), and blends its vertex colors and its texture coordinates 0
    as well as its positions. One with an id that matched none pairs by its place instead with a marked mesh of the
    previous frame that matched none, drawn alike: by one draw without transforms, in the same view, material, textures,
    flags, class and anchor, with the same primitive and vertex layout, in the order the frames recorded them. Of one
    vertex count, they pair where their positions' boxes lie near and each triangle or line shows its texture at a crop
    of the other's, as a window's corners while it opens; of two, each triangle or line that lies near one of the
    other's at such a crop pairs with it. Of the rest, one whose every vertex lies at a paired one's grows out of that
    seam from those vertices' previous places, as a slice a window opens between two; any other shows as recorded, as a
    glyph that text types out. Coordinates moved to another part of the texture, as a glyph turned another, pair with
    none. So a kit marks only meshes whose place and texture say what they are, and not a list the game rebuilds in an
    order of its own, such as particles' sprites. Off, such a mesh matches nothing and each frame's shows as recorded.
    Core classes nothing by it, and a rule file neither adds nor removes it. */
#define SL_DRAW_SMOOTH_2D 0x100u
/** Optional generic effect material hint (bits 9..10) for SL_DRAW_CLASS_EFFECT draws under
   SL_LIGHTING_IMPROVED_EFFECTS: 0 (auto) derives emission vs scattering from blend mode, load-time texture statistics,
   and pixel color; hosts may optionally force pure emissive, pure scattering, or mixed handling. Core classes nothing
   by these bits. */
#define SL_DRAW_EFFECT_EMISSIVE 0x200u
#define SL_DRAW_EFFECT_SCATTERING 0x400u
#define SL_DRAW_EFFECT_MIXED 0x600u
#define SL_DRAW_EFFECT_HINT_MASK 0x600u
/** @} */

/** Most textures one draw binds. */
#define SL_DRAW_MAX_TEXTURES 8

/** A texture a draw binds, and how it samples it. The zero handle leaves its slot empty: a combiner's stages read
    it as white, and a draw without a combiner whose slot 0 is empty is drawn untextured. */
typedef struct sl_texture_binding {
    sl_texture texture;      /**< 0: the slot is empty */
    sl_sampler_desc sampler; /**< how the draw samples it */
} sl_texture_binding;

/** A draw, for sl_frame_draw: a range of a mesh in a material, by transforms of this frame, with its textures and
    values.

    Without a combiner, the GPU sink draws a fragment in the vertex color times the draw's color times, when the
    draw binds a texture and the mesh has texture coordinates, the sample of texture 0 at the mesh's first
    coordinates. A combiner material's draws ignore color: their stages read the textures they name and the
    combiner's parameters. The material's alpha cutoff then applies to the fragment's alpha. */
typedef struct sl_draw_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_draw_desc); /**< in C: SL_SIZE(sl_draw_desc) */
    sl_mesh mesh;         /**< a mesh, or a frame mesh of this frame (sl_frame_mesh, sl_frame_particles) */
    sl_range range;       /**< the part drawn, which must lie inside the mesh */
    sl_material material; /**< required: a draw without a live one is skipped */
    /** The draw's transforms in this frame: one for a rigid mesh, one per joint for a mesh with joints, whose vertex
        is drawn by entry x of its joints, or with weights by the entries its weights blend, or with terms by the
        entries its terms name. A mesh with joints or terms needs more than its highest joint, counting only joints
        of nonzero weight where it has weights or terms: else the sink counts a problem and skips the draw. A model's
        section drawn from its own mesh needs more than the highest its range's vertices name
        (sl_model_section.joints). Copied. */
    const sl_xform* xforms;
    uint32_t xform_count; /**< entries in xforms */
    sl_vec4 color;        /**< a constant color for the material, used as given */
    sl_draw_class cls;    /**< what the kit knows the draw is; UNKNOWN: not stated */
    uint32_t flags;       /**< SL_DRAW_* */
    /** The textures the draw binds, from slot 0: at most SL_DRAW_MAX_TEXTURES. Copied. */
    const sl_texture_binding* textures;
    uint32_t texture_count; /**< entries in textures */
    /** The combiner's starting registers and konst colors, for a combiner material. Copied; NULL: all 0. */
    const sl_combiner_params* combiner_params;
    /** In a view anchored SL_ANCHOR_STRETCH; other views ignore it. 0: centered. A left or right one is HUD drawn in
        a view of the world: it keeps its shape against the widened viewport's edge, the display's where the viewport
        is the frame's whole width, at the UI scale about its row. */
    sl_anchor anchor;
    /** A combiner's generators' matrices (sl_combiner_texgen), as transforms of this frame, which blend by id as the
        others do: entry n is generator n's texture matrix and entry SL_COMBINER_MAX_TEXGENS + n its post matrix. A
        zero handle, or an entry past the count, is the identity. Record them with SL_XFORM_LERP, as a projection's rows
        do not decompose. A scroll that wraps around blends the short way: where a matrix gives its generator's last
        coordinates, the post matrix, or the texture matrix of a generator without one, and every texture sampled at
        them repeats in an axis, its translation in that axis (row 0's or row 1's last element, s or t) blends from
        the previous one moved by the whole repeats nearest the change, 1 a repeat for SL_WRAP_REPEAT and 2 for
        SL_WRAP_MIRROR, as a whole repeat leaves the picture as it was. That holds for a matrix generator not
        projected, whose texture matrix is not normalized nor of the color, its coordinates offset by no dynamic
        indirect matrix nor added to another stage's, and a matrix used as nothing else. Snap any other jump
        (SL_XFORM_SNAP). They snap with a cut of the draw's view, but do not count toward detecting one. Copied. */
    const sl_xform* texture_xforms;
    uint32_t texture_xform_count; /**< at most 2 * SL_COMBINER_MAX_TEXGENS */
    /** A combiner's lights (sl_combiner_lighting and its emboss generators), lights of this frame: entry n is light
        n. A zero handle, or an entry past the count, adds nothing to a channel or to an emboss generator. Copied. */
    const sl_light* lights;
    uint32_t light_count; /**< at most SL_COMBINER_MAX_LIGHTS */
    /** The mesh's morph targets' weights (sl_mesh_desc.morph_target_count), entry n target n's, each finite. A weight
        past the mesh's targets, and every weight of a mesh without targets, is ignored; a target past the count is
        weighed 0. The weights of this frame are drawn at each present between its tick and the next: they do not
        blend between frames. Copied; NULL only with a count of 0. A desc of the size before this field gives none. */
    const float* morph_weights;
    uint32_t morph_weight_count; /**< at most SL_MESH_MAX_MORPH_TARGETS */
} sl_draw_desc;

/** Begins the frame to record, and returns it. NULL when the module is stopped or a frame is already being recorded. It
    may wait for a worker still preparing an older frame whose slot it takes. Game thread. */
SL_API sl_frame* sl_frame_begin(void);

/** Adds a view and returns its handle. The zero handle when the module is stopped or desc is NULL; when the frame is
    not the one being recorded, NULL included, counted as a problem; and when the frame has max_views views, counted as
    an overflow. Game thread. */
SL_API sl_view sl_frame_view(sl_frame* frame, const sl_view_desc* desc);

/** Sets a world transform for this frame and returns its handle for draws. `id` is its identity: 0 inside an owner
    gives SL_ID(owner, n) with n counting that owner's transforms from 0, and 0 outside any owner gives none, so the
    transform never blends. An id may appear once per frame; a repeated id snaps every transform that has it. The
    zero handle when the module is stopped or world is NULL; when the frame is not the one being recorded, NULL
    included, counted as a problem; and when the frame has max_xforms transforms, counted as an overflow. Game
    thread. */
SL_API sl_xform sl_xform_set(sl_frame* frame, uint64_t id, const sl_mat34* world, uint32_t flags);

/** Sets a joint: a transform that blends relative to `root`, an earlier transform of this frame, instead of in world
    space. world is still the joint's world matrix. The presented joint is the presented root times the joint's blended
    model-relative transform, so a limb follows a fast whole-body turn instead of cutting across it, and turns and jumps
    are judged relative to the root. That needs the root to have an id, the same in both frames; otherwise, with
    SL_XFORM_LERP, or when the root's matrix cannot be inverted, the joint blends in world space. A root that is itself
    a joint gives its own root. A zero root sets a transform as sl_xform_set does. The zero handle when root is
    nonzero and not an earlier transform of this frame, counted as a problem, and as sl_xform_set. Game thread. */
SL_API sl_xform sl_xform_set_joint(sl_frame* frame, uint64_t id, const sl_mat34* world, sl_xform root, uint32_t flags);

/** Sets GX's normal matrix for a transform of this frame: lighting and emboss take a rigid draw's normal, binormal and
    tangent, a frame mesh's included, to view space by the view's rotation times its first transform's, as GX takes all
    three through the normal matrix, and a skinned vertex's to world space by its joint's in place of the joint's 3x3;
    generators still read a rigid draw's attributes in model space. Its translation is ignored. It blends element by
    element when the transform blends and both frames set one, and is otherwise the current frame's, or the transform's
    own matrix where the current frame sets none. Once per transform per frame. SL_ERROR_INVALID_ARGUMENT for a NULL
    frame or normal, a frame not being recorded, a transform not of this frame, an element that is not finite, or a
    second call for the same transform; SL_ERROR_NOT_INITIALIZED when the module is stopped. Each refusal but a NULL
    normal counts as a problem. Game thread. */
SL_API sl_result sl_xform_set_normal(sl_frame* frame, sl_xform xform, const sl_mat34* normal);

/** Sets where a transform of this frame is in a looping motion: the motion's frame, `phase`, in a loop of `period`
    frames, as the game posed it, taken modulo the period. A transform whose phase wrapped since the previous frame,
    its place in the loop moved back or forward by over half the period, with the same period in both, is judged at
    the wrap: when its step from the previous frame restarts against its step the pair before (any of its
    translation, its turn and its scale: against the way that step went and over 1.5 times as long, above float
    rounding), the loop went back to its start, so between the ticks it shows the current frame's pose (a joint's
    under its blended root) and its normal matrix, as the console showed the start at the tick, instead of blending
    back across the whole loop; at alpha 0 it shows the previous frame's. With smooth motion on
    (sonar.video.smooth_motion, sl_render_set_smooth_motion), a loop run forward shows the restart in parts instead:
    the previous pose goes on by the step before up to the loop's last key, a frame before the period's end, holds
    there, and the current pose less that step comes in to the current pose, the loop's start reached at the alpha
    the current phase gives at the step before's rate (time-and-frames.md); its normal matrix is the current frame's.
    A loop that closes, its last pose leading into its first, blends across its wrap as any transform does. Judged
    only when the previous pair was blended too and the transform blends, not with SL_XFORM_LERP. No snap is counted.
    Once per transform per frame. SL_ERROR_INVALID_ARGUMENT for a frame not being recorded, NULL included, a transform
    not of this frame, a phase that is not finite, a period that is not finite and above 0, or a second call for the
    same transform, each counted as a problem; SL_ERROR_NOT_INITIALIZED when the module is stopped. Game thread. */
SL_API sl_result sl_xform_set_phase(sl_frame* frame, sl_xform xform, float phase, float period);

/** A light for classic materials' lighting channels (sl_combiner_lighting): GX's GXLightObj. It sits at its
    transform's translation and points along its transform's z axis, the axis's length kept, so it blends, snaps and
    cuts as that transform does; draws in a cut view snap their lights' transforms. Its color and coefficients are
    the current frame's. */
typedef struct sl_light_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_light_desc); /**< in C: SL_SIZE(sl_light_desc) */
    sl_xform xform;                                   /**< a transform of this frame */
    uint8_t color[4];                                 /**< RGBA8 */
    float angle_attenuation[3];                       /**< a0, a1 and a2 */
    float distance_attenuation[3];                    /**< k0, k1 and k2 */
} sl_light_desc;

/** Adds a light to the frame, for its draws (sl_draw_desc.lights), and returns its handle. The zero handle when the
    module is stopped or desc is NULL; counted as a problem, when the frame is not the one being recorded, NULL
    included, for a zero transform or one not of this frame, or for a coefficient that is not finite; and, counted as an
    overflow, when the frame has max_lights lights. Game thread. */
SL_API sl_light sl_frame_light(sl_frame* frame, const sl_light_desc* desc);

/** sl_scene_light_desc.flags: a fixed light, a map's lamp, whose light the map's maker may have baked into the colors
    of the prelit surfaces around it: on those it adds by how lit they are (half where they are lit, none where they
    are baked black). Without it the light moves (an effect's, a spell's, an item's glow) and adds in full. */
#define SL_SCENE_LIGHT_FIXED 0x1u
/** sl_scene_light_desc.flags: the light of an actor, which lights that actor alone: the draws of the innermost owner
    open around the sl_frame_scene_light call (sl_owner_begin or sl_owner_begin_keyed), those recorded inside that
    owner anywhere in the frame, before the call or after it, in any of its begins and in the owners nested in it but
    those with such lights of their own, and no other: a charge or an aura lights the one who has it and not the floor
    around. The first 15 owners the frame's such lights name take theirs; the lights of any other owner are
    dropped. */
#define SL_SCENE_LIGHT_OWNER_ONLY 0x2u

/** A light of the scene that the game's own data says gives light, a light record of a kit's: a lamp the map places,
    a spell's or a blast's light, an item's glow. While the added lights are on (sonar.video.added_lights,
    SL_LIGHTING_ADDED) it lights the view's world around it, the walls, floors and characters within its radius, as a
    point light whose light falls off as (1 - (d/r)^4)^2 / (1 + 8 (d/r)^2); with them off it does nothing. Positions
    and the radius are in the units of the view's world. */
typedef struct sl_scene_light_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_scene_light_desc); /**< in C: SL_SIZE(sl_scene_light_desc) */
    sl_xform xform;   /**< a transform of this frame it moves with, its position in that transform's space; zero:
                           the position is in the view's world */
    sl_vec3 position; /**< where it is, in xform's space, or in the view's world when xform is zero */
    float radius;     /**< where its light ends, 0 or more; 0: the library's reach for its kind, 11 meters for a
                           fixed light and 5 for one that moves, by sl_render_desc.world_meter, as the glows reach */
    sl_vec3 color;    /**< its light, linear, its intensity in it: 1 is a full white light at its place; 0 or more */
    uint32_t flags;   /**< SL_SCENE_LIGHT_* */
} sl_scene_light_desc;

/** Adds a light of the scene to a view of the frame. SL_ERROR_NOT_INITIALIZED when the module is stopped;
    SL_ERROR_INVALID_ARGUMENT for a NULL desc, a frame that is not the one being recorded, NULL included, a view not of
    this frame, a transform not of this frame, a position, radius or color that is not finite, a radius below 0, or 0
    with no world_meter, a color part below 0, an unknown flag, or SL_SCENE_LIGHT_OWNER_ONLY outside every owner or in
    one nested past max_owner_depth, each refusal but a NULL desc counted as a problem; SL_ERROR_BUSY, counted as an
    overflow, past the frame's 256. The renderer keeps the 256 brightest at the camera of the lights the scene's glows
    give and these together, and merges lights that lie within half the smaller of their radii and light the same
    draws. Game thread. */
SL_API sl_result sl_frame_scene_light(sl_frame* frame, sl_view view, const sl_scene_light_desc* desc);

/** Adds a draw in a view of this frame. SL_ERROR_NOT_INITIALIZED when the module is stopped. SL_ERROR_INVALID_ARGUMENT
    for a NULL desc, a frame that is not the one being recorded, NULL included, a view not of this frame, xform_count
    without xforms, a zero transform or one not of this frame, texture_count without textures or above
    SL_DRAW_MAX_TEXTURES, texture_xform_count without texture_xforms or above 2 * SL_COMBINER_MAX_TEXGENS, a texture
    matrix not of this frame, light_count without lights or above SL_COMBINER_MAX_LIGHTS, a light not of this frame,
    or morph_weight_count without morph_weights, above SL_MESH_MAX_MORPH_TARGETS or with a weight not finite; each
    refusal but a NULL desc counts as a problem. SL_ERROR_BUSY, counted as an overflow, when the frame's draws are
    full, or its transform, texture or light references or morph weights cannot grow (sl_render_desc). Meshes,
    materials, textures and ranges are checked by the sink at submit. Game thread. */
SL_API sl_result sl_frame_draw(sl_frame* frame, sl_view view, const sl_draw_desc* desc);

/** A model: meshes and sections made once, which each frame records instances of. sl_model_create makes it and
    sl_model_release frees it. A zero id is no model; a released one is stale. */
typedef struct sl_model {
    uint32_t id; /**< 0: none */
} sl_model;

/** One draw of a model: a range of one of its meshes in a material, with its textures and values, by some of the
    instance's joints. */
typedef struct sl_model_section {
    uint32_t mesh;                      /**< index into the model's meshes */
    sl_range range;                     /**< the part drawn, as sl_draw_desc's, in that mesh */
    sl_material material;               /**< 0: every instance gives one */
    const sl_texture_binding* textures; /**< at most SL_DRAW_MAX_TEXTURES. Copied. */
    uint32_t texture_count;             /**< entries in textures */
    /** Draw transform n is the instance's joints[joints[n]]; NULL: the instance's joints. Its draw needs more
        transforms than the highest joint its range's vertices name, as sl_draw_desc.xforms counts them, which the
        model finds at its creation: sections of one mesh can each have a map of their own joints alone. */
    const uint32_t* joints;
    uint32_t joint_count;                      /**< entries in joints; with joints and 0, the draw has no transforms */
    sl_vec4 color;                             /**< as sl_draw_desc's */
    const sl_combiner_params* combiner_params; /**< Copied; NULL: none */
    sl_draw_class cls;                         /**< as sl_draw_desc's */
    uint32_t flags;                            /**< SL_DRAW_* */
} sl_model_section;

/** A model, for sl_model_create. */
typedef struct sl_model_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_model_desc); /**< in C: SL_SIZE(sl_model_desc) */
    const sl_mesh* meshes;                            /**< copied */
    uint32_t mesh_count;                              /**< entries in meshes; at least 1 */
    const sl_model_section* sections;                 /**< copied */
    uint32_t section_count;                           /**< entries in sections; at least 1 */
    uint32_t joint_count;                             /**< the transforms each instance gives; at least 1 */
    const char* debug_name; /**< a name for debugging, copied: its first 31 bytes at most; NULL: none */
} sl_model_desc;

/** Creates a model. It holds its meshes' and materials' handles, not the resources: the sink checks them at submit,
    as a draw's. The zero handle when the module is stopped, desc is NULL, mesh_count is 0 or meshes NULL,
    section_count is 0 or sections NULL, joint_count is 0, max_models are alive, or a section has a mesh index
    past mesh_count, a joint index not below joint_count, a joint_count without joints, more than
    SL_DRAW_MAX_TEXTURES texture bindings or a texture_count without them, or when memory runs out. Game thread. */
SL_API sl_model sl_model_create(const sl_model_desc* desc);
/** Releases a model, as sl_mesh_release: it is destroyed once no queued or presented frame can refer to it.
    Instances of it cannot be recorded afterward. A stale or zero handle is ignored, as is a call while the module is
    stopped. Game thread. */
SL_API void sl_model_release(sl_model model);

#define SL_INSTANCE_SECTION_SKIP 0x1u /**< sl_instance_section.flags: the section draws nothing */
/** sl_instance_section.flags: the section's draw is order-independent (SL_DRAW_ORDER_INDEPENDENT), for a section
    whose state the instance gives, as its material, decides it */
#define SL_INSTANCE_SECTION_ORDER_INDEPENDENT 0x2u

/** What one instance changes of one section: each field left 0 or NULL keeps the section's. */
typedef struct sl_instance_section {
    uint32_t flags;                            /**< SL_INSTANCE_SECTION_* */
    sl_material material;                      /**< 0: the section's */
    const sl_vec4* color;                      /**< NULL: the section's */
    const sl_combiner_params* combiner_params; /**< NULL: the section's */
    const sl_texture_binding* textures;        /**< with texture_count 0: the section's */
    uint32_t texture_count;                    /**< entries in textures */
    const sl_xform* texture_xforms;            /**< as sl_draw_desc's; the section has none */
    uint32_t texture_xform_count;              /**< entries in texture_xforms */
    const sl_light* lights;                    /**< as sl_draw_desc's; the section has none */
    uint32_t light_count;                      /**< entries in lights */
    sl_mesh mesh;   /**< a frame mesh in place of the section's mesh and range; 0: the section's */
    sl_range range; /**< with mesh, the part of it drawn, as sl_draw_desc's */
} sl_instance_section;

/** An instance of a model, for sl_frame_instance. */
typedef struct sl_instance_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_instance_desc); /**< in C: SL_SIZE(sl_instance_desc) */
    sl_model model;                                      /**< a live model */
    const sl_xform* joints;                              /**< transforms of this frame */
    uint32_t joint_count;                                /**< the model's */
    const sl_instance_section* sections;                 /**< NULL, or one per section */
    sl_anchor anchor;                                    /**< as sl_draw_desc.anchor, for each of its draws */
    uint64_t id;                                         /**< its identity, as sl_frame_instance says */
    /** Each of its draws' class in place of the section's (sl_model_section.cls); SL_DRAW_CLASS_UNKNOWN, as a desc of
        the size before this field, keeps the section's. */
    sl_draw_class cls;
    uint32_t flags; /**< SL_DRAW_* added to each of its draws' flags, to those of the section and instance section */
    /** Each of its draws' morph weights, as sl_draw_desc.morph_weights, for the morph targets of its sections' meshes.
        Copied once for all its draws; NULL only with a count of 0. A desc of the size before this field gives none. */
    const float* morph_weights;
    uint32_t morph_weight_count; /**< at most SL_MESH_MAX_MORPH_TARGETS */
} sl_instance_desc;

/** Adds an instance of a model in a view of this frame: one draw per section not skipped, in section order, each as
    sl_frame_draw records it. A draw takes the section's mesh, range, material, textures, color, combiner parameters,
    class and flags, where the instance's section does not give its own, the instance's class when it gives one and
    its flags added, the instance's anchor, and its transforms from the instance's joints through the section's joint
    map. `id` is its identity: 0 inside an owner gives SL_ID(owner, n), n counting that owner's instances from 0 apart
    from its transforms and frame meshes, and 0 outside any owner gives none, so its draws match as other draws do. With
   an id, each of its draws matches the previous frame's draw of the same instance id, model and section, whatever order
   the instances were recorded in, and blends when both draw the same range of the same mesh in the same material and
   its first transform blends. An id given to more than one instance in a frame matches nothing in it or in the next
   frame. sl_owner_forget and sl_owner_snap stop an owner's instances matching. SL_ERROR_NOT_INITIALIZED when the module
   is stopped. SL_ERROR_INVALID_ARGUMENT for a NULL desc, a frame that is not the one being recorded, NULL included, a
   view not of this frame, a zero, stale or released model, a joint_count other than the model's, NULL joints, a zero
   joint or one not of this frame, morph weights sl_frame_draw refuses, and an instance section's texture, texture
   matrix or light counts or handles sl_frame_draw refuses; each refusal but a NULL desc counts as a problem.
   SL_ERROR_BUSY, counted as an overflow and recording nothing of it, when its draws do not fit in the frame's draws,
   or its transform, texture or light references or morph weights cannot grow (sl_render_desc). Game thread. */
SL_API sl_result sl_frame_instance(sl_frame* frame, sl_view view, const sl_instance_desc* desc);

/** Adds a mesh the frame owns, for geometry the game writes every tick: particles, trails, weather, debug drawing. The
    desc is as sl_mesh_create's, except that the vertices, and the indices of an indexed mesh, are required; both are
    copied into the frame. Joints (SL_VERTEX_JOINTS), and so weights, and terms make the desc invalid. The handle draws
    it in this frame only, as sl_draw_desc.mesh. `id` is its identity, as a transform's: 0 inside an owner gives
    SL_ID(owner, n), n counting that owner's frame meshes from 0 apart from its transforms, and 0 outside any owner
    gives none. The presenter matches it with the previous frame's mesh of the same id, vertex count, stride and
    attributes, and blends its vertices' positions, and their colors and texture coordinates 0 too when a draw marks
    it SL_DRAW_SMOOTH_2D, which matches only while smooth motion is on, by id or else by place. sl_xform_snap,
    sl_owner_snap, sl_owner_forget, sl_frame_snap_all and a cut of a view that draws it snap it as they snap a
    transform. The zero handle when the module is stopped or the desc is NULL; when the frame is not the one being
    recorded, NULL included, or the desc is invalid, counted as a problem; and, counted as an overflow, when the frame
    has max_frame_meshes meshes or its data would pass max_frame_mesh_bytes. Game thread. */
SL_API sl_mesh sl_frame_mesh(sl_frame* frame, uint64_t id, const sl_mesh_desc* desc);

/** One particle of a particle set (sl_frame_particles): a quad facing the camera, centered on its position. */
typedef struct sl_particle {
    uint64_t id;      /**< its identity within the set, as the particle kit gives it; 0: none */
    sl_vec3 position; /**< in the model space of the draw's first transform */
    float rotation;   /**< radians, turning the quad's x axis toward its y axis */
    sl_vec2 size;     /**< width and height, in the view's units: the transform does not scale them */
    sl_vec4 color;    /**< the quad's vertex color; its texture coordinates run from 0 to 1, v down */
} sl_particle;

/** Adds a particle set the frame owns: a frame mesh whose vertices are the particles, copied into the frame, which
    draws one quad each. Its desc has primitive SL_PRIMITIVE_PARTICLES, a stride of sizeof(sl_particle), no indices and
    attributes for the position (FLOAT3) and the color (FLOAT4); a draw's range counts particles. `id` is the set's
    identity, as sl_frame_mesh's, and it snaps as a frame mesh does. The presenter matches it with the previous frame's
    particle set of the same id, whatever its count, then each particle with the one of the same id in it: a particle
    with id 0, an id given more than once in either set, or none there, appears without blending. The zero handle and
    the counts as sl_frame_mesh's, with a NULL `particles` or a count of 0 invalid. Game thread. */
SL_API sl_mesh sl_frame_particles(sl_frame* frame, uint64_t id, const sl_particle* particles, uint32_t count);

/** What a copy converts the target's pixels to: GX's copy formats, with the values its copy register gives them. Each
    writes RGBA8 texels holding what a texture of that format samples: R4 and R8 red in all four channels, R4 in its top
    4 bits; RA4 and RA8 red, red, red and alpha, RA4 in 4 bits; RGB565 red, green and blue in 5, 6 and 5 bits and alpha
    255; RGB5A3 red, green and blue in 5 bits and alpha 255 where alpha is 224 or more, otherwise alpha in 3 bits and
    red, green and blue in 4; RGBA8 as it is; A8, G8 and B8 that channel in all four; RG8 red, red, red, green; GB8
    green, green, green, blue; XFB red, green, blue and 255. A value kept to fewer bits repeats them below, as a texture
    of that format decodes, so all ones is 255. */
typedef enum sl_copy_format {
    SL_COPY_R4 = 0,     /**< red, in 4 bits */
    SL_COPY_R8_1 = 1,   /**< the same as SL_COPY_R8 */
    SL_COPY_RA4 = 2,    /**< red and alpha, in 4 bits each */
    SL_COPY_RA8 = 3,    /**< red and alpha */
    SL_COPY_RGB565 = 4, /**< red, green and blue in 5, 6 and 5 bits */
    SL_COPY_RGB5A3 = 5, /**< red, green and blue in 5 bits, or in 4 with alpha in 3 */
    SL_COPY_RGBA8 = 6,  /**< all four, as they are */
    SL_COPY_A8 = 7,     /**< alpha */
    SL_COPY_R8 = 8,     /**< red */
    SL_COPY_G8 = 9,     /**< green */
    SL_COPY_B8 = 10,    /**< blue */
    SL_COPY_RG8 = 11,   /**< red and green */
    SL_COPY_GB8 = 12,   /**< green and blue */
    SL_COPY_XFB = 15    /**< red, green and blue, alpha 255 */
} sl_copy_format;

/** @name sl_copy_desc.flags */
/** @{ */
/** Each texel is a 2 x 2 block of the source averaged, rounding down; a depth copy takes the block's bottom-right
    pixel. */
#define SL_COPY_FLAG_HALF 0x1u
/** Reads the 24-bit depth instead of the color: its top, middle and bottom bytes as red, green and blue, and alpha
    255. */
#define SL_COPY_FLAG_DEPTH 0x2u
#define SL_COPY_FLAG_INTENSITY 0x4u     /**< converts red, green and blue to GX's Y, U and V before the format */
#define SL_COPY_FLAG_NO_ALPHA 0x8u      /**< reads alpha as 255, as from a framebuffer format without alpha */
#define SL_COPY_FLAG_CLAMP_TOP 0x10u    /**< the filter's rows above the source read its top row instead */
#define SL_COPY_FLAG_CLAMP_BOTTOM 0x20u /**< and those below it, its bottom row */
#define SL_COPY_FLAG_FILTER 0x40u       /**< filters with sl_copy_desc.filter; otherwise 0, 64, 0 */
#define SL_COPY_FLAG_CLEAR_COLOR 0x80u  /**< clears the source's color after the copy, to clear_color */
#define SL_COPY_FLAG_CLEAR_DEPTH 0x100u /**< and its depth, to clear_depth */
/** @} */

/** A rectangle of a view's target copied into a texture, as GX copies its framebuffer. The copy reads each pixel's red,
    green, blue and alpha, or its depth; filters red, green and blue across the rows above and below in 64ths, rounding
    down, and keeps them to 9 bits and then to at most 255, as GX does; raises them to the power 1 / gamma; converts
    them to Y, U and V with SL_COPY_FLAG_INTENSITY; and keeps the channels and bits its format does. Rows and columns
    past the target's edge read its edge. The source's rows lie inside the main target's logical frame. Its columns may
    lie past the frame's sides, while at least one is inside: there they read the columns of a wider display beside the
    frame, where the copy's view places the frame, and past the display's edge its edge column. */
typedef struct sl_copy_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_copy_desc); /**< in C: SL_SIZE(sl_copy_desc) */
    sl_view view;                                    /**< runs after this view's draws, before the next view's */
    sl_rect source;     /**< in logical pixels of the view's target, as above; zero width: the frame */
    sl_texture texture; /**< an SL_TEXTURE_COPY_TARGET texture at least the copy's size, written from its top left:
                             the source's, or with SL_COPY_FLAG_HALF half of it, rounded down */
    /** What the copy converts the pixels to: sl_copy_format. */
    sl_copy_format format;
    uint32_t flags;    /**< SL_COPY_FLAG_* */
    uint8_t filter[3]; /**< the rows above, at and below each pixel, in 64ths, with SL_COPY_FLAG_FILTER: GX's 7
                            coefficients of 6 bits summed by row (0 and 1, 2 to 4, 5 and 6), so at most 126, 189 and
                            126 */
    float gamma;       /**< GX's 1, 1.7 or 2.2; 0: 1 */
    /** With SL_COPY_FLAG_CLEAR_COLOR, the color to clear the source to: RGBA, 0 to 1. */
    sl_vec4 clear_color;
    float clear_depth; /**< 0 (near) to 1 (far) */
} sl_copy_desc;

/** Adds a copy. A view's copies run in the order added, after all of its draws; a draw that samples the texture before
    its copy runs reads what it held before. SL_ERROR_NOT_INITIALIZED when the module is stopped.
    SL_ERROR_INVALID_ARGUMENT for a NULL desc, a frame that is not the one being recorded, NULL included, a view not of
    this frame or one of the 2D layer, an unknown format or flag, a filter row above its limit, or a gamma that is
    negative or not finite; each refusal but a NULL desc counts as a problem. SL_ERROR_BUSY, counted as an overflow,
    past max_copies. The texture and the source are checked by the sink at submit. Game thread. */
SL_API sl_result sl_frame_copy(sl_frame* frame, const sl_copy_desc* desc);

/** Opens an owner: transforms set with id 0 until the matching sl_owner_end get SL_ID(owner, 0), (owner, 1) and
    so on. Owners nest; each counts its own. Begin each owner once per frame, or its ids repeat. An owner nested past
    max_owner_depth gives no ids. Ignored when the module is stopped, and for a frame that is not the one being
    recorded, NULL included, counted as a problem. An unmatched begin or end, and a nesting past max_owner_depth, are
    reported at submit as problems. Game thread. */
SL_API void sl_owner_begin(sl_frame* frame, uint64_t owner);
/** Closes the innermost open owner (sl_owner_begin). Ignored when the module is stopped, and for a frame that is not
    the one being recorded, NULL included, counted as a problem; an end without a begin is reported at submit as a
    problem. Game thread. */
SL_API void sl_owner_end(sl_frame* frame);

/** The transform with this id shows this frame's matrix unblended: a teleport, a respawn. So does a frame mesh
    with it, this frame's vertices. Applies wherever the id is set in the frame, before or after this call.
    SL_ERROR_NOT_INITIALIZED when the module is stopped. SL_ERROR_INVALID_ARGUMENT, counted as a problem, for a frame
    that is not the one being recorded, NULL included, or an id of 0. SL_ERROR_BUSY, counted as an overflow, past
    max_snaps calls of it and sl_owner_snap together in a frame. Game thread. */
SL_API sl_result sl_xform_snap(sl_frame* frame, uint64_t id);
/** Every transform, frame mesh and instance of SL_ID(owner, n) in this frame shows this frame unblended, as
    sl_xform_snap shows one: an owner that jumped. Applies wherever they are set in the frame, before or after this
    call. Any owner, 0 included. SL_ERROR_NOT_INITIALIZED when the module is stopped. SL_ERROR_INVALID_ARGUMENT,
    counted as a problem, for a frame that is not the one being recorded, NULL included. SL_ERROR_BUSY, counted as an
    overflow, past max_snaps calls of it and sl_xform_snap together in a frame. Game thread. */
SL_API sl_result sl_owner_snap(sl_frame* frame, uint64_t owner);
/** The view's camera jumped: its camera, and every transform and frame mesh its draws use, show this frame
    unblended. SL_ERROR_NOT_INITIALIZED when the module is stopped. SL_ERROR_INVALID_ARGUMENT, counted as a problem,
    for a frame that is not the one being recorded, NULL included, or a view not of this frame. Game thread. */
SL_API sl_result sl_view_snap(sl_frame* frame, sl_view view);
/** Nothing in this frame blends, cameras included: a scene load. Ignored when the module is stopped, and for a frame
    that is not the one being recorded, NULL included, counted as a problem. Game thread. */
SL_API void sl_frame_snap_all(sl_frame* frame);
/** The owner is gone, and a new one may take its ids: in the next frame submitted, no transform, frame mesh or
    instance of SL_ID(owner, n) matches the frame before. Needs no frame. SL_ERROR_NOT_INITIALIZED when the module is
    stopped. SL_ERROR_BUSY, counted as an overflow, past max_snaps calls between submits. Game thread. */
SL_API sl_result sl_owner_forget(uint64_t owner);

/** Opens a keyed owner: an object of the game, around its draws, whose ids sl_owner_id gives. Unlike a plain owner
    (sl_owner_begin) it may be begun any number of times in a frame, as by a game that walks its objects once to draw
    them and again for their shadows, since its ids count by frame, not by begin. Transforms, frame meshes and
    instances set with id 0 inside it take the ids of the plain owner around it, as if it were not open, or none.
    sl_owner_end closes it. It nests with plain owners within max_owner_depth. Ignored when the module is stopped, and
    for a frame that is not the one being recorded, NULL included, counted as a problem; an unmatched begin or end, and
    a nesting past max_owner_depth, are reported at submit as problems. Game thread. */
SL_API void sl_owner_begin_keyed(sl_frame* frame, uint64_t owner);
/** An id for a draw, a transform or a frame mesh of the innermost open owner (sl_owner_begin_keyed or
    sl_owner_begin): one of the owner, the key and how many calls with the same owner and key came before it in the
    frame. The key is the port's own value for what the owner draws, such as a model or a strip, the same from frame to
    frame. So an owner's nth id of a key in a frame is the same as its nth of that key in the frame before, whatever
    else the frame drew first and in whatever order the game walked its owners, and two owners that draw the same key
    take different ids. Outside every owner, SL_ID(key, n) for the key's nth call in the frame. sl_owner_snap and
    sl_owner_forget do not reach these ids; sl_xform_snap does. 0, no identity: when the module is stopped; for a frame
    that is not the one being recorded, NULL included, counted as a problem; inside an owner nested past
    max_owner_depth; and, counted as an overflow, past max_xforms + max_draws + max_frame_meshes different owners and
    keys in a frame, or past 2^24 calls with one. Game thread. */
SL_API uint64_t sl_owner_id(sl_frame* frame, uint64_t key);
/** The owner has ended, and a later one may take its value, as an object made where another was freed: every id it
    gives after this call, by sl_owner_id and to the id-0 items inside it, differs from those it gave before, so
    nothing it draws from now on pairs with what it drew before. Needs no frame; applies from the next sl_owner_begin or
    sl_owner_begin_keyed of the owner, in this frame or a later one. SL_ERROR_NOT_INITIALIZED when the module is
    stopped. SL_ERROR_BUSY, counted as an overflow, when more than max_xforms + max_draws + max_frame_meshes owners
    were retired and begun since the frame before the one being recorded. Game thread. */
SL_API sl_result sl_owner_retire(uint64_t owner);

/** Hands the frame to the presenter, which takes it as the newest of its two frames. Checks and hashes it first (the
    sink), then leaves a worker to prepare it for presenting. The frame it replaces, when that holds a copy and no
    present has shown it or run its copies, is drawn unpresented first, so its copies run: the submit then waits for any
    present running. The frame pointer is invalid afterwards.
    A frame with problems is still taken, and SL_OK returned: its problems count in sl_render_stats (frames_invalid
    and problems). SL_ERROR_NOT_INITIALIZED when the module is stopped. SL_ERROR_INVALID_ARGUMENT, counted as a
    problem, for a frame that is not the one being recorded, NULL included. Game thread. */
SL_API sl_result sl_frame_submit(sl_frame* frame);

/** Labels the draws recorded after it in frame, until the next label: a recorder's own value, such as the address
    of the command that made them, for captures to report. Each frame starts at 0. Instances' draws take the label
    current at sl_frame_instance. Sinks and the frame hash ignore labels. Ignored when the module is stopped, and for
    a NULL frame or one not being recorded, counted as a problem. Game thread. */
SL_API void sl_frame_label(sl_frame* frame, uint64_t label);

/** Marks the draws recorded after it in frame, until the next call, as unseen (nonzero) or not (0): what a culling
    hook keeps beside or behind the view only because it may light the view or cast a shadow into it
    (sl_render_get_reach, sl_render_get_shadow_throw, docs/rendering.md, Culling at the wider edges). An unseen draw is
    left out of the view's own pass, its reflections and captures, and kept where it lights or shades what the view
    shows: the shadow maps, the lights the frame's draws give and the occlusion around characters. Each frame starts at
    0. Instances' draws take the mark current at sl_frame_instance. Ignored when the module is stopped, and for a NULL
    frame or one not being recorded, counted as a problem. Game thread. */
SL_API void sl_frame_unseen(sl_frame* frame, int unseen);

/** Marks the draws recorded after it in frame, until the next call, as unseen for their light alone (nonzero) or
    not marked at all (0): what a culling hook keeps beside or behind the view only because it may light the view,
    past where its shadow could fall. It shares sl_frame_unseen's mark, and a draw recorded under it is an unseen one,
    but only a draw that may give light is recorded: one whose flags hold SL_DRAW_GIVES_LIGHT, or whose material adds
    (SL_BLEND_ADD, or a custom equation adding the source to the target) and lights no channel. Every other draw,
    and an instance's every other section, is left out with SL_OK, as though never asked for; a rule file's
    +gives_light does not keep one. Returns how many draws the frame recorded under this mark before the call, so a
    hook that marks one thing at a time learns whether it gave any light. 0 when the module is stopped, and for a NULL
    frame or one not being recorded, counted as a problem. Game thread. */
SL_API uint32_t sl_frame_unseen_light(sl_frame* frame, int light_only);

SL_EXTERN_C_END

#endif
