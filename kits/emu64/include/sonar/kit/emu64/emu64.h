// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   emu64's entry points on the kit. One object holds the kit's materials, textures, static ranges, program cache and
   replay, and records each of emu64's tasks into a frame, for the port's emu64 glue to call from emu64's entry points.
   It is made and destroyed while the render module runs, whose materials, textures and models it makes. A NULL emu is
   ignored. Game thread, as the render module's frames are.
   A view the kit adds is one of two kinds, by its shape at emu64's 640 columns (sl_view_default_anchor). A perspective
   view of the whole frame's columns is the scene: stretched, so a display wider than the frame
   (sonar.video.widescreen, window.h) shows more of it. Every other is the game's 2D, an orthographic view, the
   rectangles' and a perspective view of part of the columns: it carries SL_VIEW_2D, which core draws at the UI scale
   against the display's edges, and the anchor of the task's mark, the center until a port's anchor marker says another
   (gfx.h, SL_EMU64_TAG_ANCHOR). A draw's anchor is the mark's too.
   Each view the kit adds has an id (sl_view_desc::id) from its kind and its order among the task's views of that
   kind. Its kind is whether it is the copy clear's, a copy's, the scene's or another, its target, whether its
   projection is orthographic, SL_VIEW_2D and its anchor. So a 2D view a task adds or drops leaves the scene's view
   paired with the scene's, and its camera blends; a view whose kind the previous task lacked has no previous.
   A fill rectangle of the whole frame, a fade or a clear, in a view that spans the frame's width
   (sl_view_spans_width) is stretched whatever the mark, so it covers the display.
   G_CULLDL, which only draws, tests a list's volume against the display's sides in place of the frame's
   (sl_render_get_widening, taken once as a task begins) where the list draws into the scene's view while the mark's
   column is the center, and as emu64 tests it everywhere else.
   A G_DL list the game built for GX, which emu64 hands GXCallDisplayList, is decoded as data (sonar/fmt/gx): its
   EFB copies to textures become core's copies, each in a view of its own after the frame's draws so far, into a copy
   target kept for the copy's memory, and the draws after it start a new view. A list that does anything
   else, draws, sets other registers, copies to the XFB or clears, is refused whole. On a display wider than the frame,
   a frame copy, a copy of the whole frame that is not halved, copies the display's columns, and a texture rectangle of
   the whole frame whose tile binds it is stretched, so the copy drawn back fills the display one for one. */
#ifndef SONAR_KIT_EMU64_EMU64_H
#define SONAR_KIT_EMU64_EMU64_H

#include <sonar/config.h>
#include <sonar/kit/emu64/gfx.h>
#include <sonar/render.h>

#include <stddef.h>
#include <stdint.h>

SL_EXTERN_C_BEGIN

/** An emu64 instance: its materials, textures, static ranges, program cache and replay. Made by sl_emu64_create and
    freed by sl_emu64_destroy; opaque. */
typedef struct sl_emu64 sl_emu64;

/** The owner of part `part` of an owner (gfx.h, SL_EMU64_TAG_PART), by which a port forgets or snaps the part: the
    two made into one id as sl_id_make makes it. Any thread. */
SL_API uint64_t sl_emu64_part(uint64_t owner, uint32_t part);

/** SL_EMU64_VALIDATE: every use of a program hashes its ranges again, and every frame's first bind of static texels
    hashes them again. */
#define SL_EMU64_VALIDATE 0x1u

/** The kit's counts since create, from sl_emu64_get_stats. */
typedef struct sl_emu64_stats {
    uint32_t struct_size SL_SIZE_INIT(sl_emu64_stats); /**< in C: SL_SIZE(sl_emu64_stats) */
    uint64_t compiles;   /**< lists compiled, again included; a transient list kept with the same commands is not */
    uint64_t recompiles; /**< of those, after a write or a changed hash */
    uint64_t vertex_holes /**< replayed: G_VTX read at replay */, list_holes; /**< transient lists, kept or compiled */
    uint64_t cpu_draws;      /**< draws worked out on the CPU, as set_position draws them */
    uint64_t refused;        /**< the other failures: aborts, bounds, stack overflows, loads past 127, GX lists refused,
                                  and copies core or the copy target refused */
    uint64_t view_overflows; /**< views past max_views, the clear's view each time it is refused */
    /** closes with nothing open, part markers outside every owner or out of range, anchor markers whose w1 is no
        anchor with or without SL_EMU64_ANCHOR_FRAME, and owners and parts left open at a task's end, which the
        recorder closes */
    uint64_t strays;
    uint32_t programs;  /**< alive */
    uint32_t instances; /**< recorded by the last task */
} sl_emu64_stats;

/** How sl_emu64_create makes the object. */
typedef struct sl_emu64_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_emu64_desc); /**< in C: SL_SIZE(sl_emu64_desc) */
    uint32_t flags;                                   /**< SL_EMU64_VALIDATE */
} sl_emu64_desc;

/** Makes an emu64 object with its own materials and textures objects, as emu64_init leaves them. NULL desc means
    every default. NULL when out of memory, or for a desc of a size the kit does not know. Game thread. */
SL_API sl_emu64* sl_emu64_create(const sl_emu64_desc* desc);
/** Frees the object, releasing the materials, textures and models it made: before the render module stops, whose
    objects they are. NULL is ignored. Game thread. */
SL_API void sl_emu64_destroy(sl_emu64* emu);
/** Lists and vertices in [begin, end) are static: the executable's read-only and initialized
    data, and each range emu64_texture_cache_data_entry_set registers. A NULL bound or an empty range is ignored; a
    range the kit cannot hold for want of memory counts in refused. Game thread. */
SL_API void sl_emu64_static_range(sl_emu64* emu, const void* begin, const void* end);
/** The game wrote static data in [begin, end): programs that read it compile again at their next use, and texels in
    it are hashed again at their next bind. A NULL bound or an empty range is ignored. Game thread. */
SL_API void sl_emu64_written(sl_emu64* emu, const void* begin, const void* end);
/** emu64_init then emu64_taskstart: records the lists from gfx on into frame. It holds the renderer for its length
    (render.h, sl_render_hold_begin), so its one callback, the memory map, must wait for no other thread. Texels must
    not change while it runs: a tile's texels a draw of the task bound are not read again. The forgets and snaps
    queued since the last task are applied first. A NULL frame or gfx does nothing; failures count in refused. Game
    thread. */
SL_API void sl_emu64_task(sl_emu64* emu, sl_frame* frame, const sl_emu64_gfx* gfx);
/** The owner is gone: sl_owner_forget(owner) before the next task, or at once when the queue cannot grow. Owner 0
    is ignored; a refusal counts in refused. Game thread. */
SL_API void sl_emu64_forget(sl_emu64* emu, uint64_t owner);
/** The owner jumped: sl_owner_snap(owner) in the next task's frame. A refusal, or a queue that cannot grow, counts
    in refused. Game thread. */
SL_API void sl_emu64_snap(sl_emu64* emu, uint64_t owner);
/** Nothing blends in the next task's frame: sl_frame_snap_all. Game thread. */
SL_API void sl_emu64_snap_all(sl_emu64* emu);
/** GXSetCopyClear's colour (R in bits 24 to 31, then G, B, A) and depth (24 bits, 0xFFFFFF far), which clear the
    display as GX clears the rectangle a copy reads, whatever the viewport and scissor. Each later task that adds a
    view adds one of the whole display before its first, which clears colour and depth to them: no viewport, no
    scissor, SL_ANCHOR_STRETCH, an identity camera and projection, and no draws. So the clear reaches the edges of a
    wider display, and a task that draws nothing adds none. When core refuses the clear's view, the view that asked
    for it is not added either, and the task's next view tries again. Until it is called, no view clears. A z above
    0xFFFFFF is taken as 0xFFFFFF. Game thread. */
SL_API void sl_emu64_set_clear(sl_emu64* emu, uint32_t rgba, uint32_t z);
/** The port's memory, for the GX lists the game builds: size bytes at a GameCube address, or NULL out of reach, as
    sl_gx_dl_callbacks' memory gives them. Until it is set, every list is refused. Game thread. */
SL_API void sl_emu64_set_memory(sl_emu64* emu, const void* (*memory)(void* user, uint32_t address, size_t size),
                                void* user);
/** emu64_refresh: every program hashes its ranges again at its next use, and all static texels at their next bind.
    Game thread. */
SL_API void sl_emu64_refresh(sl_emu64* emu);
/** The counts since create into *out. SL_ERROR_INVALID_ARGUMENT for a NULL or unsized out, which is untouched, and for
    a NULL emu, which gives zeros. Game thread. */
SL_API sl_result sl_emu64_get_stats(const sl_emu64* emu, sl_emu64_stats* out);
/** The game's lights changed which light is where: every light the next task records snaps (SL_XFORM_SNAP), as lights
    are matched by their place in a draw's list. For a light added to the game's list or taken out of it. Game
    thread. */
SL_API void sl_emu64_snap_lights(sl_emu64* emu);

SL_EXTERN_C_END

#endif
