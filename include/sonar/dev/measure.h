// SPDX-License-Identifier: GPL-3.0-or-later
/* Measured runs: a run timed frame by frame on the GPU sink, its presents the same run after run, so that what the
   render module counts at them (sl_render_stats) is too.

   Frames. The game thread calls sl_measure_frame after each sl_frame_submit it measures, and waits there while the
   main thread, in sl_measure_serve, presents the frame (sl_render_present: the main target, with no window). No
   later frame can be submitted meanwhile. After each present the main thread waits for the GPU to finish it
   (sl_render_wait_gpu), so each present begins with the GPU idle.

   Presents. With no present rate, each frame is presented once, at alpha 1. With one, the display's times are
   base + sl_rate_time_ns(present_rate, j) for j from 0, base being the runtime's time (sl_runtime_time_ns) at the
   first hand-over. A frame handed over at time h, the next tick due at d (sl_tick_next_deadline_ns), is presented
   at each display time t from h with t < d, in order, at alpha sl_clock_alpha(t); a time once presented is never
   presented again. A display time before h with no present is late. A frame left no display time is dropped: it is
   not presented, and the next frame blends from it. While no tick is due (d is UINT64_MAX), the frame is presented
   once at alpha 1. The presents are made at once, one after another: the module never waits for a display time,
   so the game's time must stand still while the frame waits, as it does under os (os.h) or when the waiting thread
   is the one that begins ticks (runtime.h).

   Times, on the host's monotonic clock, in nanoseconds:
   - game: from one sl_measure_frame's return to the next call: what the game did for the next frame, its recording
     and submit included. Under os the game threads run one at a time, under its one CPU token. Every frame handed
     over has one, a dropped frame's included.
   - prepare: sl_render_stats' prepare_ns from the end of the previous frame's last present to the end of this
     frame's: the render worker's preparation of the frame, and of any dropped since.
   - present: sl_render_present's own work, its time less the present_wait_ns and gpu_wait_ns it adds, over the
     frame's presents.
   - gpu: sl_render_wait_gpu's gpu_ns after each of the frame's presents, summed: the GPU's work for them, and what
     was left of the copies the render worker submitted for the frame.
   A dropped frame has no prepare, present or gpu time. One with copies is still drawn, unpresented, so that its
   copies run: in the present, and so the present and gpu times, of the frame that blends from it, or, when the frame
   after it is dropped too, in the game time of the frame whose submit replaces it (render.h,
   frames_drawn_unpresented). The first frame has no game or prepare time: its game time has no start, and its
   prepare holds the frames submitted before it. Each time's median is of the first max_frames frames timed, its
   count, total and maximum of every one. */
#ifndef SONAR_DEV_MEASURE_H
#define SONAR_DEV_MEASURE_H

#include <sonar/dev/render.h>
#include <sonar/rate.h>
#include <sonar/render.h>
#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

typedef struct sl_measure_time {
    uint64_t count; /* frames timed */
    uint64_t total_ns;
    uint64_t median_ns; /* the lower of the middle two for an even count; 0 for none */
    uint64_t max_ns;
} sl_measure_time;

typedef struct sl_measure_desc {
    uint32_t max_frames;  /* the frames each time's median covers, allocated at open; above 0 */
    sl_rate present_rate; /* the display's rate (rate.h); {0, 0}: each frame presented once at alpha 1 */
} sl_measure_desc;

typedef struct sl_measure_stats {
    uint64_t frames; /* frames presented */
    sl_measure_time game;
    sl_measure_time prepare;
    sl_measure_time present;
    sl_measure_time gpu;
    uint64_t presents; /* sl_render_present calls */
    uint64_t held;     /* presents shown at alpha 1 (sl_resolved_frame.alpha) when asked for less */
    uint64_t late;     /* display times passed with no present */
    uint64_t dropped;  /* frames handed over with no display time left, so not presented */
    uint64_t backward; /* presents of an earlier frame than the present before, or of the same one at a lower alpha */
    uint64_t pairs;    /* frames presented with a previous frame to blend from (previous_serial not 0) */
    /* Transforms by cause (sl_resolved_frame.snap_counts) at each pair's first present: every present of a pair
       snaps the same transforms. */
    uint64_t snaps[SL_SNAP_CAUSE_COUNT];
    /* Snaps only the library's checks found: ROTATION, DISTANCE, DUPLICATE and AUTO_CUT. */
    uint64_t unexplained;
} sl_measure_stats;

/* Starts measuring, keeping up to max_frames of each time for the medians, allocated now: nothing allocates after.
   SL_ERROR_NOT_INITIALIZED while render is stopped, SL_ERROR_ALREADY_INITIALIZED while open, SL_ERROR_UNSUPPORTED on
   the null sink, SL_ERROR_INVALID_ARGUMENT for a NULL desc, a max_frames of 0 or a present rate neither {0, 0} nor
   valid, SL_ERROR_OUT_OF_MEMORY. Once open, it turns the shader wait on, then specialized shaders on and GX's exact
   steps off (sl_render_set_shader_wait, sl_render_set_specialized_shaders, sl_render_set_exact_materials), the last
   two's results ignored, so a measured run draws what a player's draws once its shaders are made: it returns once
   the pipeline list's specialized pipelines are made, and each frame waits for its own. A host measuring GX's steps
   turns exact materials on after. Main thread, after sl_render_init. */
SL_DEV_API sl_result sl_measure_open(const sl_measure_desc* desc);

/* Gives the open measured run a virtual window of width x height pixels, bound to the video settings (window.h), so
   that each measured present draws and presents through the window's full path (presets, post chain, effects, shadows,
   reflections) without opening a window on the desktop. Main thread, after sl_measure_open and sl_window_init. */
SL_DEV_API sl_result sl_measure_display(uint32_t width, uint32_t height);

/* The frame submitted last: waits until sl_measure_serve has presented it. After a stop it returns SL_OK at once,
   timing nothing; after a failed present or wait for the GPU, that error at once, and a frame waiting when the wait
   fails returns its error, unpresented. SL_ERROR_NOT_INITIALIZED while not open.
   Game thread, after each sl_frame_submit measured and before the next; one thread at a time. */
SL_DEV_API sl_result sl_measure_frame(void);

/* Presents each frame sl_measure_frame hands over, as the present rate says, each present followed by a wait for
   the GPU, until sl_measure_stop: SL_OK then; a frame whose presents have begun has the rest first, timed, their
   waits included. A failed present's or wait's error, after which it measures nothing. SL_ERROR_NOT_INITIALIZED
   while not open. Main thread. */
SL_DEV_API sl_result sl_measure_serve(void);

/* Stops measuring: sl_measure_serve returns, and a frame waiting for a present not begun returns, untimed. Ignored
   while not open. Any thread. */
SL_DEV_API void sl_measure_stop(void);

/* The times so far. SL_ERROR_NOT_INITIALIZED while not open, SL_ERROR_INVALID_ARGUMENT for a NULL out. Any thread. */
SL_DEV_API sl_result sl_measure_get_stats(sl_measure_stats* out);

/* Stops measuring, waits for sl_measure_frame calls to return and frees what open allocated, then turns the shader
   wait off and leaves specialized shaders and the exact steps as they are. sl_shutdown does this too, before the
   renderer. Main thread, not while sl_measure_serve runs. */
SL_DEV_API void sl_measure_close(void);

SL_EXTERN_C_END

#endif
