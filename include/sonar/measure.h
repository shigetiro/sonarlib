/* Measured runs (validation.md, Performance budgets, Measured runs): a run timed frame by frame on the GPU sink, each
   frame presented once at alpha 1, so that what the render module counts at its presents (sl_render_stats) is the
   same run after run.

   Frames. The game thread calls sl_measure_frame after each sl_frame_submit it measures, and waits there while the
   main thread, in sl_measure_serve, presents the frame (sl_render_present: the main target, with no window). No later
   frame can be submitted meanwhile. Once it is presented, the game goes on to the next while the main thread waits for
   the GPU to finish it (sl_render_wait_gpu), so each present begins with the GPU idle.

   Times, on the host's monotonic clock, in nanoseconds:
   - game: from one sl_measure_frame's return to the next call: what the game did for the next frame, its recording
     and submit included. Under os (os.h) the game threads run one at a time, under its one CPU token.
   - prepare: sl_render_stats' prepare_ns from the end of the previous present to the end of the frame's: the render
     worker's preparation of the frame.
   - present: sl_render_present's own work, its time less the present_wait_ns and gpu_wait_ns it adds.
   - gpu: sl_render_wait_gpu's gpu_ns after the present: the GPU's work for the frame, its present and what was left of
     the copies the render worker submitted for it.
   The first frame has no game or prepare time: its game time has no start, and its prepare holds the frames submitted
   before it. Each time's median is of the first max_frames frames timed, its count, total and maximum of every one. */
#ifndef SONAR_MEASURE_H
#define SONAR_MEASURE_H

#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

typedef struct sl_measure_time {
    uint64_t count; /* frames timed */
    uint64_t total_ns;
    uint64_t median_ns; /* the lower of the middle two for an even count; 0 for none */
    uint64_t max_ns;
} sl_measure_time;

typedef struct sl_measure_stats {
    uint64_t frames; /* frames presented */
    sl_measure_time game;
    sl_measure_time prepare;
    sl_measure_time present;
    sl_measure_time gpu;
} sl_measure_stats;

/* Starts measuring, keeping up to max_frames of each time for the medians, allocated now: nothing allocates after.
   SL_ERROR_NOT_INITIALIZED while render is stopped, SL_ERROR_ALREADY_INITIALIZED while open, SL_ERROR_UNSUPPORTED on
   the null sink, SL_ERROR_INVALID_ARGUMENT for a max_frames of 0, SL_ERROR_OUT_OF_MEMORY. Main thread, after
   sl_render_init. */
SL_API sl_result sl_measure_open(uint32_t max_frames);

/* The frame submitted last: waits until sl_measure_serve has presented it. After a stop it returns SL_OK at once,
   timing nothing; after a failed present or wait for the GPU, that error at once, and a frame waiting when the wait
   fails returns its error, unpresented. SL_ERROR_NOT_INITIALIZED while not open.
   Game thread, after each sl_frame_submit measured and before the next; one thread at a time. */
SL_API sl_result sl_measure_frame(void);

/* Presents each frame sl_measure_frame hands over, once, then waits for the GPU to finish it, until sl_measure_stop:
   SL_OK then; a present begun is finished and timed first, its wait for the GPU included. A failed present's or
   wait's error, after which it measures nothing. SL_ERROR_NOT_INITIALIZED while not open. Main thread. */
SL_API sl_result sl_measure_serve(void);

/* Stops measuring: sl_measure_serve returns, and a frame waiting for a present not begun returns, untimed. Ignored
   while not open. Any thread. */
SL_API void sl_measure_stop(void);

/* The times so far. SL_ERROR_NOT_INITIALIZED while not open, SL_ERROR_INVALID_ARGUMENT for a NULL out. Any thread. */
SL_API sl_result sl_measure_get_stats(sl_measure_stats* out);

/* Stops measuring, waits for sl_measure_frame calls to return and frees what open allocated. sl_shutdown does this
   too, before the renderer. Main thread, not while sl_measure_serve runs. */
SL_API void sl_measure_close(void);

SL_EXTERN_C_END

#endif
