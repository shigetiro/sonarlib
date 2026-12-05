// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Presenting: the present that blends the two latest frames, the frame hash, the module's counters, the main
   target's size and layout, the display's widening and the main target's pixels. Part of render.h. */
#ifndef SONAR_RENDER_PRESENT_H
#define SONAR_RENDER_PRESENT_H

#include <sonar/config.h>
#include <sonar/result.h>

SL_EXTERN_C_BEGIN

/* ---- Presentation ------------------------------------------------------------------------------------------ */

/** Takes the two latest submitted frames, blends the newer with the older at alpha and hands the result to the sink,
    which presents it. alpha runs from 0, the older frame, to 1, the newer: it is clamped to that, NaN is 1, and a value
    below the smallest normal float is 0. With one frame submitted so far it shows that frame unblended, and once a tick
    has begun since the latest frame's submit (a load, a stall) it holds that frame at alpha 1 until another arrives
    (sl_render_stats' presents_held). After sl_window_alpha presents late (sonar.video.present_delay, window.h), the
    tick is the one that alpha is in, and the pair is that tick's: the two latest, or the pair the last present showed
    once a newer frame has come.
    When the older frame holds a copy and was never shown, the present first draws it unpresented, so its copies run.
    The GPU sink lets at most three presents be unfinished on the GPU, frames drawn unpresented among them: while the
    third before this one is, the present first waits for it (sl_render_stats' gpu_waits). A window's present waits for
    its own frames in flight, so with a window none waits here. SL_ERROR_NOT_FOUND before the first submit,
    SL_ERROR_NOT_INITIALIZED while stopped. Never allocates. Main thread. */
SL_API sl_result sl_render_present(float alpha);

/* ---- Checks ------------------------------------------------------------------------------------------------ */

/** The hash of the frame submitted last: its values in a defined order, little-endian, floats by their bits, no
    pointers. The same on every host. 0 before the first submit, without SL_RENDER_HASH_FRAMES or while stopped. Any
    thread. */
SL_API uint64_t sl_render_frame_hash(void);

/** The render module's counters since sl_render_init, which sl_render_get_stats fills: what was recorded, refused and
    drawn, and where the host's and the GPU's time went. A field the null sink never counts says so. */
typedef struct sl_render_stats {
    uint32_t struct_size SL_SIZE_INIT(sl_render_stats); /**< in C: SL_SIZE(sl_render_stats) */
    uint64_t frames_submitted;                          /**< frames sl_frame_submit took */
    uint64_t frames_presented;                          /**< sl_render_present calls that handed a frame to the sink */
    uint64_t frames_invalid;                            /**< submitted frames with at least one problem */
    uint64_t problems;         /**< every problem the sink found, and every recording call refused as invalid */
    uint64_t overflows;        /**< recording calls dropped because a frame was full */
    uint32_t meshes;           /**< alive, counting those pending release */
    uint32_t materials;        /**< alive, counting those pending release */
    uint32_t pending_releases; /**< released resources not destroyed yet */
    uint32_t pipelines;        /**< mesh pipelines the GPU sink made */
    uint32_t pipelines_warmed; /**< of those, made at sl_render_init from the pipeline list */
    uint32_t textures;         /**< alive, counting those pending release */
    /** Host time, for measuring where the render module's work runs. A worker prepares each submitted frame;
        sl_render_present waits for the two frames it blends, and sl_frame_begin for the last frame in its slot. */
    uint64_t prepare_ns;      /**< spent preparing submitted frames */
    uint64_t present_waits;   /**< presents that waited for a preparation */
    uint64_t present_wait_ns; /**< and how long they waited */
    uint64_t begin_waits;     /**< sl_frame_begin calls that waited for one */
    uint64_t begin_wait_ns;   /**< and how long they waited */
    uint32_t models;          /**< alive, counting those pending release */
    /** What the GPU sink encoded for the frames' draws, at every present: the main target's views at each
        sl_render_present and each frame drawn unpresented (frames_drawn_unpresented), the 2D layer's at each window
        present that draws it. Not clears, copies, the post chain or the overlay. 0 on the null sink. */
    uint64_t draws;          /**< draws drawn, each once however many passes or calls draw it */
    uint64_t draw_calls;     /**< draw commands, each pass of each; an indirect one once, however many it draws */
    uint64_t pipeline_binds; /**< pipeline bindings, each call once */
    uint64_t buffer_binds;   /**< vertex and index buffer bindings, each call once */
    uint64_t texture_binds;  /**< texture and sampler bindings, each call once */
    uint64_t storage_binds;  /**< storage buffer bindings, each call once */
    uint64_t uniform_pushes; /**< uniform data pushes, each call once */
    /** GPU sink presents, and frames drawn unpresented, that waited for the GPU, the third before them unfinished
        (sl_render_present), and how long they waited. 0 on the null sink. */
    uint64_t gpu_waits;
    uint64_t gpu_wait_ns; /**< how long gpu_waits waited */
    /** Pipeline lists the GPU sink wrote, during the run and at a shutdown, counted as each write succeeds. 0 on the
        null sink. */
    uint32_t pipeline_lists_written;
    /** @name Specialized shaders
        The GPU sink's specialized pipelines, each with a classic material's own native shaders, and the draws that
        took them or the general shader. The general shader is an interpreter that runs any material's stages at every
        pixel, which goes against the library's design: a temporary fallback, planned for removal together with its
        switch (sonar.video.specialized_shaders, window.h), that switch's call (sl_render_set_specialized_shaders,
        sonar/dev/render.h) and these counts (sl_render_desc.max_specializations). pipelines and pipelines_warmed above
        count the general ones. Each is 0 on the null sink and on a device that takes no SPIR-V. */
    /** @{ */
    uint32_t pipelines_specialized;        /**< made, each once however often a change of samples made it again */
    uint32_t pipelines_specializing;       /**< asked for or read from the pipeline list, and not made yet */
    uint32_t pipelines_specialized_warmed; /**< of pipelines_specialized, those the pipeline list named */
    uint64_t draws_specialized;            /**< of draws, those drawn with specialized pipelines */
    /** Of draws, those of a combiner material drawn by the general shader, the temporary fallback above, while
        specialized shaders are on: its specialized pipeline not made yet, failed or refused, or its material past the
        sink's specializations (sl_render_desc.max_specializations). With the draws of a run's own frames counted from
        its list, what remains is what its list did not name. */
    uint64_t draws_unspecialized;
    /** @} */
    /** Frames drawn unpresented so their copies run: each frame with a copy the sink took, never the current frame of a
        present, is drawn once into the main target, by the present that blends from it or by the sl_frame_submit that
        replaces it. Counted on every sink. */
    uint64_t frames_drawn_unpresented;
    /** Dynamic resolution (sonar.video.dynamic_resolution, window.h): what the GPU
        clock timed and the controller did. 0 on the null sink. */
    uint64_t presents_timed;       /**< presents whose GPU time the clock reported */
    uint64_t presents_over;        /**< of presents_timed, those over their target */
    uint64_t gpu_present_ns;       /**< the latest report: a present's draw, with a window's present of it */
    uint64_t resolution_target_ns; /**< the target followed or set, 0 while off */
    uint64_t draw_scale_changes;   /**< the controller's changes of the draw scale */
    /** The draw scale the latest sl_render_present drew at, in sixteenths of a logical pixel:
        the ceiling, which draws the whole target (sl_target_layout), but while dynamic
        resolution lowers it or a host fixes it. 0 on the null sink. */
    uint32_t draw_scale;
    /** Texture packs (sonar.video.texture_packs, window.h): what the packs in use hold, and what packs replaced since
        sl_render_init, counted on every sink; a load the null sink takes replaces nothing it draws. */
    uint32_t pack_files;             /**< names the packs in use index; 0 while none is */
    uint64_t pack_textures_made;     /**< textures made while a pack was in use, or looked up since
                                          (sl_texture_set_pack), copy targets not counted */
    uint64_t pack_textures_found;    /**< of those, the textures given an entry of the packs in use */
    uint64_t pack_loads;             /**< replacements loaded and checked */
    uint64_t pack_loads_refused;     /**< files refused, each logged with why */
    uint64_t pack_textures_replaced; /**< textures handed their replacement, the first time */
    /** Frames submitted between a texture's make and its replacement's first hand-over, summed over
        pack_textures_replaced, and the most for one. */
    uint64_t pack_wait_frames;
    uint32_t pack_wait_most;    /**< the most such frames for one texture */
    uint64_t pack_cached_bytes; /**< the loaded replacements kept, at most 256 MiB past the frame's */
    /** Generated mipmaps (sonar.video.mipmaps, window.h): the game's textures of one level the GPU sink gave the rest,
        0 on the null sink, and the pack loads given them on their workers, on every sink. */
    uint64_t mipmapped;
    uint64_t pack_mipmapped; /**< pack loads given generated levels on their workers, on every sink */
    /** The textures handed a pack replacement's made levels after its file's one level, and the frames submitted
        between those two hand-overs, summed over them. */
    uint64_t pack_levels_replaced;
    uint64_t pack_levels_wait_frames; /**< frames submitted between those two hand-overs, summed over them */
    /** The effects (sonar.video.bloom and ambient_occlusion, window.h): the main passes the GPU sink drew with
        bloom, and with ambient occlusion; and those with bloom, ambient occlusion or the reflections' kept scene on
        that had no scene view before the effect point, so drew none of them. 0 on the null sink. */
    uint64_t bloom_presents;
    uint64_t occlusion_presents; /**< main passes drawn with ambient occlusion */
    uint64_t effects_unplaced;   /**< main passes with one on and no scene view before the effect point */
    /** The scene's classes (the overlay's Classes page, goldens): the frames classed;
        the draws of views of the world classed without their mesh's shape, one of a mesh with no data, summed
        over them; the textures given names (sl_texture_set_names); and, of the rule files loaded last, the
        rules and the bad lines skipped. */
    uint64_t classes_frames;
    uint64_t classes_unshaped;       /**< draws classed without their mesh's shape, summed over the frames */
    uint64_t classes_textures_named; /**< textures given names (sl_texture_set_names) */
    uint32_t classes_rules;          /**< rules in the rule files loaded last */
    uint32_t classes_bad_lines;      /**< bad lines those files skipped */
    /** The lighting (sonar.video.pixel_lighting, made_normals and added_lights, window.h): the meshes the GPU sink gave
        made normals; and the draws, summed over the frames submitted, that would light by made normals but whose mesh
        was made without them. 0 on the null sink. */
    uint64_t normals_made;
    uint64_t normals_missing; /**< draws that would light by made normals, their mesh made without them, summed */
    /** The added lights (sonar.video.added_lights), summed over the frames submitted while it was on: the lights given,
        those past the 256 nearest dropped, and the draws giving light that added none, their mesh made without a
        shape or their texture without a mean color. 0 on the null sink. */
    uint64_t lights_added;
    uint64_t lights_dropped;  /**< lights past the 256 nearest, dropped */
    uint64_t lights_unshaped; /**< draws giving light that added none: no mesh shape or texture mean color */
    /** The shadows (sonar.video.shadows, window.h), while they are on: the presents drawn with maps; those whose frame
        had no key light, or no view of the world, drawn without; the caster batches drawn, summed over the cascades;
        the casters not drawn, their pipeline not made yet or refused, counted once a present; and the blob shadows
        hidden, summed over the frames submitted. 0 on the null sink. */
    uint64_t shadow_presents;
    uint64_t shadow_keyless;        /**< presents drawn without maps: no key light or no view of the world */
    uint64_t shadow_casters;        /**< caster batches drawn, summed over the cascades */
    uint64_t shadow_casters_unmade; /**< casters not drawn, pipeline unmade or refused, once a present */
    uint64_t blob_shadows_hidden;   /**< blob shadows hidden, summed over the frames submitted */
    /** The reflections (sonar.video.reflections, window.h), while they are on: the presents drawn with a mirror; those
        without a plane, drawn without; the batches drawn in the mirror; and those not drawn there, their pipeline not
        made yet or refused. 0 on the null sink. */
    uint64_t reflect_presents;
    uint64_t reflect_planeless; /**< presents drawn without a mirror: no reflective plane the camera is over */
    uint64_t reflect_batches;   /**< batches drawn in the mirror */
    uint64_t reflect_unmade;    /**< batches not drawn in the mirror, pipeline unmade or refused */
    /** Presents whose reflective draws read the previous present's scene (SL_REFLECTIONS_SCREEN, and
        SL_REFLECTIONS_PLANAR off the mirror's plane), while reflections are on. 0 on the null sink. */
    uint64_t reflect_screen_presents;
    /** Presents that held the newer frame whole (alpha 1) because the tick their alpha is in had begun and its frame
        was not submitted yet: a load, a stall, or a tick's frame not in by the time sl_window_alpha presents at,
        sonar.video.present_delay on or off. Each is the picture standing still for a present. */
    uint64_t presents_held;
    /** Presents whose reflective draws read what rays reflected from them meet (SL_REFLECTIONS_RAYS), while
        reflections are on. 0 on the null sink. */
    uint64_t reflect_ray_presents;
    /** The layers of the textures' small copies a reflected ray's hit samples, held at the present (docs/rendering.md,
        Ray tracing). 0 on the null sink. */
    uint64_t hit_texture_layers;
    uint64_t hit_textures_missed; /**< textures made with no small copy, every layer taken, summed */
} sl_render_stats;

/** The counters since sl_render_init. While stopped, zeros and SL_ERROR_NOT_INITIALIZED; SL_ERROR_INVALID_ARGUMENT for
    a NULL out. Any thread. */
SL_API sl_result sl_render_get_stats(sl_render_stats* out);

/** The GPU sink's main target in pixels, sl_target_layout's target_width and target_height: its logical size, widened
    to the display's aspect ratio (sonar.video.widescreen, window.h), times the render scale, or a followed window's box
    or a whole multiple of it. SL_ERROR_UNSUPPORTED on the null sink, SL_ERROR_NOT_INITIALIZED while stopped,
    SL_ERROR_INVALID_ARGUMENT for a NULL width or height. Any thread. */
SL_API sl_result sl_render_get_target_size(uint32_t* width, uint32_t* height);

/** How the GPU sink's main target is laid out.
    - The target: at a whole scale, (width + added_columns) * scale pixels wide and height * scale high. A window
      followed at sonar.video.render_scale 0 or with supersampling (window.h) has its box instead, the display
      letterboxed in the window at its own size, or a whole multiple of the box; a box smaller than the display keeps
      the whole scale's.
    - The ceiling: the draw scale that draws the whole target. It is the lesser of 16 * target_width over the
      display's columns, width + added_columns, and 16 * target_height / height, rounded down: 16 * scale at a whole
      scale, and less at a box, 35 for 1920 x 1079 at 854 x 480.
    - The frame is drawn in the target's top-left drawn_width x drawn_height pixels alone, the whole target at the
      ceiling, at drawn_width / (width + added_columns) pixels a logical column and drawn_height / height a row. It
      begins added_columns / 2 * drawn_width / (width + added_columns) pixels from the left edge. */
typedef struct sl_target_layout {
    uint32_t struct_size SL_SIZE_INIT(sl_target_layout); /**< in C: SL_SIZE(sl_target_layout) */
    /** The logical width: the game's frame's columns. */
    uint32_t width, height; /**< the logical height: the game's frame's rows */
    /** The logical columns the display adds (sl_render_desc's aspect, or the bound window followed), half on each side:
        an even number, 0 at the logical ratio. */
    uint32_t added_columns;
    uint32_t scale;    /**< the whole scale copies are made at: the render scale, or the one a followed window took */
    uint32_t ui_scale; /**< the UI scale in percent (sonar.video.ui_scale, window.h) */
    /** The draw scale in sixteenths of a logical pixel, at most the ceiling, and the
        region drawn at it: the target at the ceiling, and below it (width + added_columns) * draw_scale / 16 by
        height * draw_scale / 16 pixels, each to the nearest, halves up. */
    uint32_t draw_scale;
    /** The drawn region's width in pixels of the target, from its left edge. */
    uint32_t drawn_width, drawn_height; /**< its height, from the top edge */
    /** The main target's width: the pixels sl_render_read_pixels gives a row. */
    uint32_t target_width, target_height; /**< its height: the rows sl_render_read_pixels gives */
} sl_target_layout;

/** The main target's layout as the latest sl_render_present left it, or sl_render_init before the first: what
    finds the logical frame in the pixels sl_render_read_pixels gives. SL_ERROR_UNSUPPORTED on the null sink,
    SL_ERROR_NOT_INITIALIZED while stopped, SL_ERROR_INVALID_ARGUMENT for a NULL out. Any thread. */
SL_API sl_result sl_render_get_target_layout(sl_target_layout* out);

/** How much wider than the logical frame the display shows a view anchored SL_ANCHOR_STRETCH: the display's logical
    columns over the logical width, 854 / 640 at 16:9 over 640 x 480. Such a view's projection is widened by it, so
    where the game's projection gives a clip x over w from -1 to 1 across its frame, the display shows -widening to
    widening. It is for a culling hook's drawing result: where game code culls what lies past 1, the hook draws what
    lies within the widening, and leaves the game its own result. 1 at the logical ratio and narrower, with
    sonar.video.widescreen off, on the null sink and while stopped; never below 1. The display is the bound window's
    (sl_window_settings_bind, window.h), by its size in pixels and sonar.video.widescreen, from the bind and then from
    each sl_window_frame_begin of that window, a window with no size keeping the last: with a window it changes only at
    those calls, never at a present, so a goldens run with a display (sl_goldens_display) has one value from its first
    frame. With no window bound it is the aspect sl_render_desc asked, from the call, and once a bound window is
    destroyed the display the target followed last, until an aspect is asked. A target the GPU sink made narrower than
    the display asks, at a large render scale or when the GPU could not make it, shows less than this says, and the
    hook's objects past its edge are clipped. The render scale is no part of it. Any thread. */
SL_API float sl_render_get_widening(void);

/** How far a port draws what the game hides by its distance from the camera or a player, by
    sonar.video.draw_distance (window.h): a factor on the game's own distances, for a culling hook's drawing result.
    Where game code hides what lies past a distance, the hook draws what lies within the distance times this, but
    never past the view's far plane, and leaves the game its own result (docs/rendering.md, Distance and detail).
    1, the game's distances and the setting's default; INFINITY, its far_plane, to the view's far plane. 1 with no
    window bound and while stopped. It is the bound window's (sl_window_settings_bind), from the bind and then from
    each sl_window_frame_begin of that window, so it changes only at those calls. Any thread. */
SL_API float sl_render_get_draw_distance(void);

/** How far outside the view, in the world's units (sl_render_desc.world_meter), the light a thing of bounding sphere
    `radius` gives may still light the view, for a culling hook's drawing result: where game code hides what lies
    beside or behind the view, the hook draws a thing that gives light within this of the view, and leaves the game its
    own result (docs/rendering.md, Culling at the wider edges). The added lights' reach while they are drawn
    (sonar.video.added_lights): the farthest of a class rule's reach=, a fixed light's 11 metres by world_meter, or
    without world_meter 20 times the thing's diameter; a light gives nothing farther, so what the hook drops there
    changes nothing shown. 0 with them off, on the null sink and while stopped. It changes only at sl_frame_begin,
    which takes the settings the sink draws by, so all the hooks of a frame answer alike. Any thread. */
SL_API float sl_render_get_reach(float radius);

/** Where the shadow a thing casts may fall, for a culling hook as sl_render_get_reach: writes to way[0..2] the way the
    key light's light travels in the world, as long as the distance along it that light takes to fall the thing's
    height, taken as its diameter, in its radii; and returns the share of its radius the shadow spreads beside that.
    The thing's shadow falls within its radius plus that share of the segment from its center to its center plus
    `radius` times way, so the hook draws a thing hidden beside or behind the view whose sphere swept along it comes
    into the view, and drops the rest, whose shadow falls outside the view. Under a key light its rise from the camera
    is held to at least 0.2 and the share is 0; under the sky, whose light comes straight down, way is (0, -2, 0) and
    the share is its filter's, 0.43. 0 and a way of 0 while shadows are off (sonar.video.shadows), on the null sink and
    while stopped, and before the first frame's key light. It changes only at sl_frame_begin, which takes the settings
    the sink draws by and its last frame's key light, so all the hooks of a frame answer alike. way may be NULL. Any
    thread. */
SL_API float sl_render_get_shadow_throw(float way[3]);

/** Copies the GPU sink's main target, as the latest sl_render_present left it, to out, capacity bytes: its pixels
    (sl_render_get_target_size) as RGBA, 8 bits per channel, from the top row down, row_bytes apart (0: width * 4),
    whatever the target's format. They take (height - 1) * row_bytes + width * 4 bytes, which the read checks capacity
    against, as the target can change size before it (a window's resize, dynamic resolution). After a present the
    bound window drew straight into its image (window.h, Following), the present's main pass is drawn again into the
    target first.
    On a display wider than the logical size they hold the added columns too (sl_render_get_target_layout). Below
    the ceiling the frame is in the drawn region at the top-left, and the rest of the target is black.
    Black before the first present. It waits for the GPU, so it is for captures and tests, not every frame.
    SL_ERROR_UNSUPPORTED on the null sink, SL_ERROR_INVALID_ARGUMENT for a NULL out, row_bytes below width * 4 or a
    capacity below the pixels', SL_ERROR_IO when the GPU fails, SL_ERROR_NOT_INITIALIZED while stopped. Main
    thread. */
SL_API sl_result sl_render_read_pixels(void* out, size_t capacity, uint32_t row_bytes);

SL_EXTERN_C_END

#endif
