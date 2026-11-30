// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   The runtime loop: the tick clock that paces the game's frames and the retrace clock beside it, in game-thread
   mode or callback mode.

   Ticks. The game's frame loop ends each tick with sl_tick_wait, which blocks until the next tick is due, begins
   it and runs the tick boundary's work: pending settings changes that apply per tick (settings.h), then file
   reads completing at the boundary (fs.h). A fixed-rate game steps by the rate; a variable-rate game steps by
   sl_tick_info.elapsed_ns. After a stall at most catch_up_limit ticks are due back to back; the rest are dropped,
   so simulation time slows instead of spiraling.

   Retraces. The console's vertical retraces fall at the video rate, and a tick at video_rate / n
   (sl_clock_set_retraces_per_tick) holds exactly n of them, the first on the tick's deadline. Code that waited
   for retraces outside the frame loop, such as a pad manager's loop, calls sl_retrace_wait. A retrace fires while
   some thread waits in sl_tick_wait or sl_retrace_wait, or, with os, while the tick thread waits in os (below);
   one that falls while every thread is busy fires at the next wait, so the count per tick never changes. Retraces never
   run ahead of the ticks: a thread waiting past the current tick's retraces waits for the next tick.

   The tick thread. The thread that last called sl_tick_wait, or sl_runtime_start, owns the ticks. When it waits
   for a retrace past the last one of its tick, the wait begins the next tick as sl_tick_wait would, so a loop
   that waits only for retraces, such as a load screen's, keeps time moving. With os in deterministic mode, a tick
   thread that is a game thread may also wait in os, on a queue, a mutex, a condition, a sleep or a join, or be
   suspended: while it does and no other game thread can run, the runtime's own thread moves time retrace by
   retrace as the tick thread's retrace wait would, beginning ticks as they fall due, until a game thread can run.
   With os in normal mode the same thread fires each retrace at its deadline while the tick thread waits in os,
   whatever the other game threads do, as the console's video interrupt came whatever its CPU did, and begins
   ticks as they fall due. It runs the tick boundary's work holding the CPU, as the tick
   thread runs it holding its token, so a tick waits for the running game threads to block. A tick thread outside
   os is never covered: its retraces wait for its next wait.

   Deterministic mode. Time is virtual and starts at 0: a wait moves it to its deadline at once, so ticks and retraces
   depend only on the waits the game makes, never on the host. With os, time also keeps moving while every game thread
   waits, as the console's video interrupt kept coming while its CPU idled, so a game whose threads all wait on each
   other runs on with nothing woken instead of hanging. A thread in a blocking host call (sl_os_token_release) holds
   time until it returns, and so does a tick thread outside os. A paced run (sl_runtime_desc.paced) is the same run at
   the game's speed, for a window: before time moves to a deadline it waits for the host clock to reach that deadline's
   time on the run's schedule, which starts with the runtime and again at each resume, and moves to a jump more than one
   retrace late. The game observes only virtual time, so it runs as unpaced, only slower; a window's frames are timed on
   virtual time too (sl_window_frame_begin).

   Game threads (os.h). Start os before the runtime and stop it after. A game thread blocked in a wait gives up the
   CPU token, so the game's other threads run, and takes it back before returning. Each retrace raises an
   interrupt, as the console's video interrupt did: it runs the retrace callbacks in interrupt context, then wakes
   the game threads other than the tick thread that wait in sl_retrace_wait. The tick thread delivers what its
   retraces raised before its wait returns, with its own interrupts disabled too (sl_os_irq_disable): they came
   while it waited, so the count it reads after the wait is the same in both modes. In deterministic mode, os's time
   base and alarms run on the runtime's virtual time, which moves only at fixed points, one per retrace: the tick
   thread, or the runtime's own thread while the tick thread waits in os, holds the CPU until every other game thread
   has blocked, moves time to the retrace, then delivers the alarms due and the retrace's interrupt. So a game thread
   that spins without blocking stops time; a yield never moves it, and a spin loop sleeps instead
   (sl_os_thread_sleep(1)).

   Callback mode. sl_runtime_run owns the loop instead: it calls tick for every tick it begins and present at the
   presentation rate, with the alpha of the presented time, for programs that build each image from their previous
   and current state. Before anything due fires or begins, it calls pump with the time it is due by, so the events
   pump reports reach the partitions their timestamps fall in at any presentation rate. */
#ifndef SONAR_RUNTIME_H
#define SONAR_RUNTIME_H

#include <sonar/rate.h>
#include <sonar/sonar.h>
#include <sonar/window.h>

SL_EXTERN_C_BEGIN

/** How simulation time advances from one tick to the next. */
typedef enum sl_tick_mode {
    SL_TICK_FIXED = 0,   /**< simulation time advances by exactly one period per tick */
    SL_TICK_VARIABLE = 1 /**< by the real time between tick starts, clamped */
} sl_tick_mode;

/** How sl_runtime_start runs the clocks. A zeroed field means its documented default. */
typedef struct sl_runtime_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_runtime_desc); /**< in C: SL_SIZE(sl_runtime_desc) */
    /** Ticks per second; zero means the video rate. */
    sl_rate tick_rate;
    /** Retraces per second; zero means 60000/1001 (NTSC). sl_rate{50, 1} for PAL. */
    sl_rate video_rate;
    /** SL_TICK_FIXED, the default, or SL_TICK_VARIABLE. */
    sl_tick_mode tick_mode;
    /** Most ticks due back to back after a stall in fixed mode, and in variable mode the most tick periods one
        tick's elapsed_ns covers; 0 means 4. */
    uint32_t catch_up_limit;
    /** Nonzero: virtual time (deterministic mode). Must match os's mode when os is started. */
    int32_t deterministic;
    /** Nonzero: a deterministic run paced by the host clock (Deterministic mode, above). Needs deterministic. */
    int32_t paced;
} sl_runtime_desc;

/** A tick as sl_tick_wait and the loop's tick callback give it. */
typedef struct sl_tick_info {
    uint32_t struct_size SL_SIZE_INIT(sl_tick_info); /**< in C: SL_SIZE(sl_tick_info) */
    uint64_t index;                                  /**< counting from 0 */
    uint64_t sim_time_ns; /**< the tick's start in simulation time, which excludes paused and dropped time */
    uint64_t elapsed_ns;  /**< simulation time since the previous tick's start; 0 for tick 0 */
    uint64_t deadline_ns; /**< the tick's scheduled start on the runtime's clock: its input deadline */
    sl_rate rate;         /**< the rate this tick runs at */
    uint32_t dropped;     /**< ticks dropped just before this one by the catch-up limit */
} sl_tick_info;

/** Starts the clocks and begins tick 0 on the calling thread, which becomes the tick thread. NULL means every
    default. SL_ERROR_NOT_INITIALIZED before sl_init, SL_ERROR_ALREADY_INITIALIZED when running,
    SL_ERROR_INVALID_ARGUMENT for an invalid rate or mode, a deterministic setting that differs from os's, paced
    without deterministic, or with a device script loaded (input.h), a run that is not deterministic at the
    script's video rate; SL_ERROR_OUT_OF_MEMORY when, with os started, the runtime cannot make its os objects or
    its own thread. The thread that owns the ticks: the main thread, or in game-thread mode the game thread that runs
    the game's main, which leaves the main thread to present. */
SL_API sl_result sl_runtime_start(const sl_runtime_desc* desc);
/** Stops the clocks. Every wait returns SL_ERROR_NOT_INITIALIZED, and this returns once none is left; retrace
    callbacks are forgotten. sl_shutdown stops the runtime too. The main thread, or the thread that started it. */
SL_API void sl_runtime_stop(void);
/** Nonzero between sl_runtime_start and sl_runtime_stop. Any thread. */
SL_API int sl_runtime_is_running(void);
/** The runtime's clock in nanoseconds: host time, or virtual time in deterministic mode. 0 when stopped. Any
    thread. */
SL_API uint64_t sl_runtime_time_ns(void);

/** Waits until the next tick is due, begins it and runs the tick boundary's work, then fills *info when not NULL.
    SL_ERROR_BUSY while another thread is beginning ticks, SL_ERROR_UNSUPPORTED from a retrace callback or interrupt
    context, SL_ERROR_NOT_INITIALIZED when stopped (also when stopped during the wait). The game's frame thread. */
SL_API sl_result sl_tick_wait(sl_tick_info* info);
/** Ticks begun, tick 0 included. Any thread. */
SL_API uint64_t sl_tick_count(void);

/** Waits for the next retrace, then writes the retrace count to *count when not NULL. With os, a game thread other
    than the tick thread waits for the retrace's interrupt. SL_ERROR_UNSUPPORTED from a retrace callback or
    interrupt context, SL_ERROR_NOT_INITIALIZED when stopped. Any thread. */
SL_API sl_result sl_retrace_wait(uint64_t* count);
/** Retraces fired: the console's retrace counter. With os, the retraces whose interrupt has run. Any thread,
    retrace callbacks included. */
SL_API uint64_t sl_retrace_count(void);

/** Runs on every retrace with its index, counting from 0, in the order added; sl_retrace_count already includes
    it. Without os it runs like an interrupt, on whichever thread fires the retrace, with the runtime locked; with
    os it runs in interrupt context. Either way it may read the counters and the time, and call nothing else in
    this header. */
typedef void (*sl_retrace_fn)(void* user, uint64_t retrace);
/** Adds a retrace callback, which runs after those added before it on each retrace that fires once this returns;
    sl_runtime_stop forgets it. SL_ERROR_INVALID_ARGUMENT for a NULL fn, SL_ERROR_BUSY when 16 callbacks are
    registered or from a retrace callback, SL_ERROR_NOT_INITIALIZED when stopped. Any thread. */
SL_API sl_result sl_retrace_add_callback(sl_retrace_fn fn, void* user);
/** Removes the callback registered with exactly this fn and user; once this returns it is not running and never
    runs again. SL_ERROR_NOT_FOUND when there is none, or from a retrace callback; SL_ERROR_NOT_INITIALIZED when
    stopped. Any thread. */
SL_API sl_result sl_retrace_remove_callback(sl_retrace_fn fn, void* user);

/** Sets the tick rate from the next tick on. The tick in progress keeps its end, so interpolation across the change
    stays exact; the rate the clock already runs at changes nothing, so its ticks keep their exact times.
    SL_ERROR_INVALID_ARGUMENT for an invalid rate or from a retrace callback, SL_ERROR_NOT_INITIALIZED when stopped.
    Any thread. */
SL_API sl_result sl_clock_set_rate(sl_rate rate);
/** sl_clock_set_rate(video rate / retraces), such as 2 for a 30 Hz game. SL_ERROR_INVALID_ARGUMENT for 0
    retraces; otherwise sl_clock_set_rate's errors. Any thread. */
SL_API sl_result sl_clock_set_retraces_per_tick(uint32_t retraces);
/** The rate of the next tick; zero when stopped. Any thread. */
SL_API sl_rate sl_clock_get_rate(void);
/** The video rate, retraces per second, that sl_runtime_start set; zero when stopped. Any thread. */
SL_API sl_rate sl_clock_get_video_rate(void);
/** Pauses the tick clock. While paused nothing is due and simulation time stands still, so a wait for the next tick
    blocks until another thread calls sl_clock_resume. For focus loss: the port decides whether to pause. Does
    nothing when paused, stopped or called from a retrace callback. Any thread. */
SL_API void sl_clock_pause(void);
/** Resumes the tick clock: simulation time goes on from where it stood, the paused time left out, and a paced run's
    schedule starts again from now. Does nothing when not paused, stopped or called from a retrace callback. Any
    thread. */
SL_API void sl_clock_resume(void);
/** Nonzero while the tick clock is paused; 0 when stopped. Any thread. */
SL_API int sl_clock_is_paused(void);
/** Where an image presented at present_ns sits between the previous tick and the current one, from 0 (the previous
    tick's state) to 1 (the current tick's, reached at the next tick's deadline). It never extrapolates, and holds
    still while paused. 1 when stopped and before the first tick. Any thread. */
SL_API float sl_clock_alpha(uint64_t present_ns);
/** When the next tick is due on the runtime's clock; UINT64_MAX while paused or stopped. Any thread. */
SL_API uint64_t sl_tick_next_deadline_ns(void);

/* ---- Callback mode ------------------------------------------------------------------------------------------- */

/** The callbacks and pacing of sl_runtime_run's loop. A zeroed field means its documented default. */
typedef struct sl_loop_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_loop_desc); /**< in C: SL_SIZE(sl_loop_desc) */
    /** One tick of simulation; info is the tick just begun, its boundary's work done. Required. */
    void (*tick)(void* user, const sl_tick_info* info);
    /** One image at present_ns, between the previous and current tick at alpha. NULL: nothing is presented. */
    void (*present)(void* user, float alpha, uint64_t present_ns);
    /** Reports the platform's events up to now_ns to input and the rest of the main side. Called before any retrace
        or tick due by now_ns fires or begins, and at least once per pass of the loop. sl_window_pump as this pump
        drains at such a call, now being at or past the deadline (window.h). NULL: nothing to pump. */
    void (*pump)(void* user, uint64_t now_ns);
    /** Images per second, at present_rate's event times from the loop's start; one that the loop falls behind is
        skipped. Zero: one image after each tick, at alpha 1, which is presentation with interpolation off. */
    sl_rate present_rate;
    /** Nonzero: an image every pass of the loop, as often as it can, instead of at present_rate. Real time only. */
    int32_t uncapped;
    /** A window (window.h) whose pacing paces the images, instead of present_rate or uncapped. Each image waits in
        sl_window_frame_begin, the ticks due by the time it returns begin, present draws at alpha for that time, and
        the loop then presents the window. Bound with sonar.video.interpolation off (window.h), the loop presents
        once after each tick, at alpha 1, instead; while the runtime is paused or the overlay is shown, at the
        pacing, at alpha 1. Real time only. {0}: no window. */
    sl_window window;
    void* user; /**< passed to tick, present and pump as their first argument */
} sl_loop_desc;

/** Runs the loop on the calling thread, which becomes the tick thread, until sl_runtime_quit or the runtime stops.
    The callbacks run on this thread and must not wait for ticks or retraces (those calls fail with
    SL_ERROR_UNSUPPORTED); stopping the runtime from one ends the loop. SL_OK after sl_runtime_quit,
    SL_ERROR_NOT_INITIALIZED when the runtime is or becomes stopped, SL_ERROR_INVALID_ARGUMENT for a missing tick, an
    invalid present_rate, uncapped in deterministic mode, or a window that is stale, used in deterministic mode,
    without present, or with present_rate or uncapped, SL_ERROR_BUSY while another thread drives ticks or a
    loop runs, SL_ERROR_UNSUPPORTED from a retrace callback or interrupt. The thread that started the runtime. */
SL_API sl_result sl_runtime_run(const sl_loop_desc* desc);
/** Asks the running loop to return once its callback or wait in progress ends, within one tick or image. Any
    thread. */
SL_API void sl_runtime_quit(void);

SL_EXTERN_C_END

#endif
