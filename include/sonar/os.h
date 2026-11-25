// SPDX-License-Identifier: GPL-3.0-or-later
/* The console CPU model: game threads under one CPU token, interrupt context, message queues, alarms, the console
   time base, the calendar and system settings, and reset. The arenas that hold the game's heaps are in mem.h.

   One CPU. GameCube and Wii code was written for a single core, so game threads are host threads that run game code
   only while they hold the CPU token. The token changes hands only at handoff points: every function in this header
   that a game thread calls is one. A thread holding the token is never suspended by sonarlib; a loop that never calls
   into os never gives the token up.

   Priorities. A larger number runs first. The ready thread with the highest priority holds the token; a thread
   keeps it until it waits, yields to a thread of equal or higher priority, or a thread of strictly higher
   priority becomes ready, which takes effect at the running thread's next handoff point. Threads of equal
   priority run in the order they became ready, and are never time-sliced. A kit maps its SDK's scale onto this
   one: a scale where 0 is most urgent maps p to -p.

   Interrupt context. Alarms, raised interrupts (sl_os_irq), and through them the retrace, audio-frame and
   completion callbacks, run in interrupt context: on the host thread that delivers them, while the thread that
   was running stays held. Interrupt context takes the token ahead of every thread, at the next handoff point of a
   thread whose interrupts are enabled, or at once when no thread holds the token. Code in interrupt context may
   use only the non-blocking forms of the functions here.

   Callers. Each comment names who may call:
     - "game thread": a game thread while it holds the token, which is whenever its game code is running.
     - "interrupt context": a callback this module runs.
     - "any thread": any host thread, game or not.
   Host threads outside the model reach game threads only by raising interrupts and setting alarms.

   Deterministic mode. Time comes from sl_os_desc.time_fn, interrupts and alarms are delivered only at the fixed points
   where the runtime calls sl_os_irq_dispatch, and the calendar starts at a recorded date, so the same inputs give the
   same interleaving of game threads and interrupts. While the runtime's tick thread waits here and no game thread can
   run, the runtime moves time on retrace by retrace, so a sleep, an alarm or a retrace still comes, as the console's
   interrupts kept coming while its CPU idled. A thread in a blocking host call holds time until it returns. A yield
   never moves time, so a loop that spins until another thread or interrupt context sets a flag calls
   sl_os_thread_sleep(1) instead, which waits for the next fixed point. */
#ifndef SONAR_OS_H
#define SONAR_OS_H

#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

typedef struct sl_os_thread {
    uint32_t id;
} sl_os_thread;
typedef struct sl_os_queue {
    uint32_t id;
} sl_os_queue;
typedef struct sl_os_alarm {
    uint32_t id;
} sl_os_alarm;
typedef struct sl_os_irq {
    uint32_t id;
} sl_os_irq;
typedef struct sl_os_mutex {
    uint32_t id;
} sl_os_mutex;
typedef struct sl_os_cond {
    uint32_t id;
} sl_os_cond;

/* ---- Lifetime -------------------------------------------------------------------------------------------- */

/* GameCube time base: the 162 MHz bus clock divided by 4. */
#define SL_OS_TIME_BASE_GAMECUBE 40500000u
/* Wii time base: the 243 MHz bus clock divided by 4. */
#define SL_OS_TIME_BASE_WII 60750000u

/* A broken-down local date and time. month 1-12, day 1-31, weekday 0-6 from Sunday, year_day 0-365. weekday and
   year_day are outputs only. */
typedef struct sl_os_calendar {
    int32_t year;
    int32_t month;
    int32_t day;
    int32_t hour;
    int32_t minute;
    int32_t second;
    int32_t millisecond;
    int32_t microsecond;
    int32_t weekday;
    int32_t year_day;
} sl_os_calendar;

/* A zeroed field means its documented default. */
typedef struct sl_os_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_os_desc); /* in C: SL_SIZE(sl_os_desc) */
    /* Time base ticks per second; 0 means SL_OS_TIME_BASE_GAMECUBE. */
    uint32_t time_base_hz;
    /* Nonzero selects deterministic mode: interrupts and alarms are delivered only by sl_os_irq_dispatch. */
    int32_t deterministic;
    /* Now, in nanoseconds, on a clock that never goes backward. NULL means the host's monotonic clock, or in
       deterministic mode the runtime's virtual time, which moves only as the runtime's ticks and retraces do.
       Called with os's internal lock held, from game threads, interrupt context and os's own service thread. */
    uint64_t (*time_fn)(void* user);
    void* time_user;
    /* The local date and time the time base starts from. NULL means the host's local date and time at
       sl_os_start; deterministic mode passes the date recorded with the replay. */
    const sl_os_calendar* start_calendar;
    /* Host stack size for game threads that do not ask for one; 0 means 1 MiB, or 4 MiB under sanitizers. */
    size_t stack_size;
} sl_os_desc;

/* Starts the CPU model. NULL means every default. Fails with SL_ERROR_ALREADY_INITIALIZED when started. Any thread
   that is not a game thread. */
SL_API sl_result sl_os_start(const sl_os_desc* desc);

/* Stops the CPU model and destroys every object it holds. Waits until no game thread holds the token. Threads that
   are still blocked with game code on their stacks never run again: their host threads are abandoned, parked, so
   their stack objects are never destroyed, as on the console. sl_shutdown does this too. Any thread that is not a game
   thread. */
SL_API void sl_os_stop(void);

/* Nonzero between sl_os_start and sl_os_stop. Any thread. */
SL_API int sl_os_is_started(void);
/* Nonzero when started in deterministic mode. Any thread. */
SL_API int sl_os_is_deterministic(void);

/* ---- Game threads ---------------------------------------------------------------------------------------- */

/* A game thread's entry point. Returning from it exits the thread with the returned value. */
typedef void* (*sl_os_thread_fn)(void* arg);

typedef struct sl_os_thread_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_os_thread_desc); /* in C: SL_SIZE(sl_os_thread_desc) */
    sl_os_thread_fn entry; /* required for sl_os_thread_create; ignored by sl_os_thread_attach */
    void* arg;
    int32_t priority; /* larger runs first; 0 is a valid priority and the default */
    /* Host stack size; 0 means sl_os_desc.stack_size. sonarlib sizes every game thread's stack: kits pass 0 and
       ignore the stack memory and size the game passes, which are too small for native code. */
    size_t stack_size;
    const char* name; /* copied; shown to debuggers where the host allows */
} sl_os_thread_desc;

typedef enum sl_os_thread_state {
    SL_OS_THREAD_INVALID = 0,
    SL_OS_THREAD_CREATED = 1, /* not started */
    SL_OS_THREAD_READY = 2,   /* waiting for the token */
    SL_OS_THREAD_RUNNING = 3, /* holds the token */
    SL_OS_THREAD_WAITING = 4, /* blocked on a queue, mutex, condition, sleep or join */
    SL_OS_THREAD_HOST = 5,    /* gave the token up for a blocking host call */
    SL_OS_THREAD_EXITED = 6
} sl_os_thread_state;

typedef struct sl_os_thread_info {
    uint32_t struct_size SL_SIZE_INIT(sl_os_thread_info); /* in C: SL_SIZE(sl_os_thread_info) */
    sl_os_thread_state state;
    int32_t priority;      /* effective, raised by priority inheritance while it owns a contended mutex */
    int32_t base_priority; /* as set */
    uint32_t suspend_count;
    int32_t interrupts_disabled;
    const char* name; /* valid until the thread is destroyed */
} sl_os_thread_info;

/* Creates a game thread that has not started; its host thread exists and waits. Returns the zero handle when
   desc->entry is NULL or the host refuses a thread. Any thread. */
SL_API sl_os_thread sl_os_thread_create(const sl_os_thread_desc* desc);

/* Makes a created thread ready. If it outranks the caller, the caller gives up the token here. Fails with
   SL_ERROR_BUSY when the thread was already started. Any thread; from outside the model the new thread runs once
   the token is free. */
SL_API sl_result sl_os_thread_start(sl_os_thread thread);

/* Makes the calling host thread a game thread, as the console's boot thread was, and returns once it holds the
   token. desc may be NULL; entry and arg are ignored. Fails with SL_ERROR_BUSY when the caller already is one.
   Any thread that is not a game thread. */
SL_API sl_result sl_os_thread_attach(const sl_os_thread_desc* desc, sl_os_thread* out);

/* Exits the calling thread with `value`, waking threads that join it. On a created thread this never returns: the
   host thread parks for good with the game's frames on its stack, unwinding nothing, as the console abandoned the
   stack. On an attached thread it gives up the token and returns, and the host thread is no longer a game thread.
   Game thread. */
SL_API void sl_os_thread_exit(void* value);

/* Waits for `thread` to exit and stores its exit value in *value when value is not NULL. A game thread gives up
   the token while it waits. Fails with SL_ERROR_INVALID_ARGUMENT for the calling thread itself. Game thread, or any
   thread that is not a game thread. */
SL_API sl_result sl_os_thread_join(sl_os_thread thread, void** value);

/* Stops a thread for good. A created thread that never ran ends now. A thread that is ready, waiting or suspended
   never runs again, and threads joining it wake with a NULL value; its host thread is parked as in
   sl_os_thread_exit. Cancelling the calling thread is sl_os_thread_exit(NULL). Game thread or interrupt context
   (not the interrupted thread). */
SL_API sl_result sl_os_thread_cancel(sl_os_thread thread);

/* Releases an exited or never-started thread's handle, joining its host thread. Fails with SL_ERROR_BUSY for a
   thread that is still running or could run. Any thread. */
SL_API sl_result sl_os_thread_destroy(sl_os_thread thread);

/* The thread holding the token: in interrupt context, the interrupted thread. The zero handle on a host thread
   outside the model, and in interrupt context delivered while no thread held the token. Any thread. */
SL_API sl_os_thread sl_os_thread_current(void);

/* Gives the token to the first ready thread of equal or higher priority, if any; the caller becomes ready behind
   the threads of its own priority. Game thread. */
SL_API void sl_os_thread_yield(void);

/* Waits for `ticks` of the time base; 0 yields. The thread wakes in interrupt context when its time comes: in
   deterministic mode, at the first sl_os_irq_dispatch at or after it. Game thread. */
SL_API void sl_os_thread_sleep(uint64_t ticks);

/* Adds one to a thread's suspend count and returns the previous count. A suspended thread does not run until its
   count returns to 0; suspending the caller gives up the token. Game thread or interrupt context. */
SL_API uint32_t sl_os_thread_suspend(sl_os_thread thread);

/* Subtracts one from a nonzero suspend count and returns the previous count. Reaching 0 makes the thread ready,
   and it takes the token at once if it outranks the caller. Game thread or interrupt context. */
SL_API uint32_t sl_os_thread_resume(sl_os_thread thread);

/* Sets a thread's base priority; reordering ready and wait lists, and giving up the token when the caller no
   longer outranks a ready thread. Game thread or interrupt context. */
SL_API sl_result sl_os_thread_set_priority(sl_os_thread thread, int32_t priority);

/* Fills *info and returns SL_OK, or returns SL_ERROR_NOT_FOUND for a stale or zero handle. Any thread. */
SL_API sl_result sl_os_thread_get_info(sl_os_thread thread, sl_os_thread_info* info);

/* A blocking host call, such as a file read, gives the token up first so other game threads keep running:
   release, make the call, acquire. Between the two the thread must not touch game state or call os; it is
   in SL_OS_THREAD_HOST. acquire returns once the thread holds the token again, ready at its priority like a woken
   thread. Game thread (release); the same thread after release (acquire). */
SL_API void sl_os_token_release(void);
SL_API void sl_os_token_acquire(void);

/* ---- Interrupts ------------------------------------------------------------------------------------------ */

/* Runs in interrupt context. */
typedef void (*sl_os_irq_fn)(void* user);

typedef struct sl_os_irq_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_os_irq_desc); /* in C: SL_SIZE(sl_os_irq_desc) */
    sl_os_irq_fn fn; /* required */
    void* user;
    const char* name; /* copied */
} sl_os_irq_desc;

/* An interrupt source: the retrace, audio-frame, disc and card sources are each one. Pending raises are delivered
   in source creation order, each source's in the order raised, after the alarms that are due. Any thread. */
SL_API sl_os_irq sl_os_irq_create(const sl_os_irq_desc* desc);
/* Drops pending raises. Any thread. */
SL_API void sl_os_irq_destroy(sl_os_irq irq);

/* Asks for one run of the source's callback in interrupt context. Never blocks and never runs game code on the
   caller: os's service thread or the next handoff point delivers it, or in deterministic mode the next
   sl_os_irq_dispatch. Any thread. */
SL_API sl_result sl_os_irq_raise(sl_os_irq irq);

/* Keeps interrupt context out of the calling thread until restored, exactly where the game disabled interrupts.
   Returns the previous state for sl_os_irq_restore: nonzero when interrupts were already disabled. The state
   belongs to the thread, as the console saved it with the thread's registers: a thread that waits with interrupts
   disabled lets interrupts run while others hold the token. Game thread or interrupt context (always disabled). */
SL_API int sl_os_irq_disable(void);
SL_API int sl_os_irq_enable(void);
/* Restores a state from sl_os_irq_disable or sl_os_irq_enable. Re-enabling delivers what is pending. Game thread or
   interrupt context. */
SL_API void sl_os_irq_restore(int previous);

/* Nonzero while the caller is running in interrupt context. Any thread. */
SL_API int sl_os_is_irq_active(void);

/* A fixed point: runs, in interrupt context on the calling thread, every alarm due at the current time in order of
   due time then alarm creation, then every pending raise. A game thread is interrupted where it calls this, and
   gives the token to a higher-priority thread the interrupts readied; it gets SL_ERROR_BUSY with interrupts
   disabled. A thread that holds the CPU, as the runtime does at a tick's boundary, dispatches at once. Any other thread
   waits until no game thread holds the token or is ready; a game thread that gave its token up gets
   SL_ERROR_UNSUPPORTED. The only way interrupts are delivered in deterministic mode; optional in normal mode. Game
   thread, or any thread that is not a game thread; no-op in interrupt context. */
SL_API sl_result sl_os_irq_dispatch(void);

/* ---- Message queues -------------------------------------------------------------------------------------- */

typedef enum sl_os_block {
    SL_OS_NOBLOCK = 0, /* fail with SL_ERROR_BUSY instead of waiting */
    SL_OS_BLOCK = 1    /* wait; game threads only */
} sl_os_block;

typedef struct sl_os_queue_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_os_queue_desc); /* in C: SL_SIZE(sl_os_queue_desc) */
    uint32_t capacity; /* messages; 0 means 1 */
    /* Storage for `capacity` messages, owned by the caller, such as the array a game passes with its queue; NULL
       makes the queue allocate its own. The messages then sit where the game put them, for state dumps. */
    void** storage;
    const char* name; /* copied */
} sl_os_queue_desc;

/* A fixed-capacity queue of pointer-sized messages. Sending and receiving never allocate. Threads blocked on a
   queue wake highest priority first, then in the order they blocked. Any thread. */
SL_API sl_os_queue sl_os_queue_create(const sl_os_queue_desc* desc);
/* Wakes threads blocked on the queue; their calls fail with SL_ERROR_NOT_FOUND. Any thread. */
SL_API void sl_os_queue_destroy(sl_os_queue queue);

/* Appends a message, or with SL_OS_BLOCK waits for room. Fails with SL_ERROR_BUSY when full and not blocking.
   Wakes the highest-priority receiver, which takes the token here if it outranks the caller. Game thread; with
   SL_OS_NOBLOCK also interrupt context or a host thread outside the model, whose wakeup takes effect at the token
   holder's next os call. */
SL_API sl_result sl_os_queue_send(sl_os_queue queue, void* message, sl_os_block block);
/* sl_os_queue_send to the front, so the message is received next. The same threads as sl_os_queue_send. */
SL_API sl_result sl_os_queue_jam(sl_os_queue queue, void* message, sl_os_block block);
/* Takes the oldest message into *message (when not NULL), or with SL_OS_BLOCK waits for one. Fails with
   SL_ERROR_BUSY when empty and not blocking. Wakes the highest-priority blocked sender. Game thread; with
   SL_OS_NOBLOCK also interrupt context or a host thread outside the model. */
SL_API sl_result sl_os_queue_receive(sl_os_queue queue, void** message, sl_os_block block);
/* Messages waiting; 0 for an invalid handle. Game thread or interrupt context. */
SL_API uint32_t sl_os_queue_count(sl_os_queue queue);
SL_API uint32_t sl_os_queue_capacity(sl_os_queue queue);

/* ---- Mutexes and conditions ------------------------------------------------------------------------------ */

typedef struct sl_os_mutex_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_os_mutex_desc); /* in C: SL_SIZE(sl_os_mutex_desc) */
    const char* name; /* copied */
} sl_os_mutex_desc;

/* A recursive mutex between game threads, with priority inheritance: a thread that owns a mutex runs at least at
   the priority of the threads waiting for it. Any thread. */
SL_API sl_os_mutex sl_os_mutex_create(const sl_os_mutex_desc* desc);
/* Wakes waiters; their calls fail with SL_ERROR_NOT_FOUND. Any thread. */
SL_API void sl_os_mutex_destroy(sl_os_mutex mutex);
/* Game thread. */
SL_API sl_result sl_os_mutex_lock(sl_os_mutex mutex);
/* Fails with SL_ERROR_BUSY instead of waiting. Game thread. */
SL_API sl_result sl_os_mutex_try_lock(sl_os_mutex mutex);
/* Fails with SL_ERROR_INVALID_ARGUMENT when the caller does not own it. Game thread. */
SL_API sl_result sl_os_mutex_unlock(sl_os_mutex mutex);

typedef struct sl_os_cond_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_os_cond_desc); /* in C: SL_SIZE(sl_os_cond_desc) */
    const char* name; /* copied */
} sl_os_cond_desc;

/* Any thread. */
SL_API sl_os_cond sl_os_cond_create(const sl_os_cond_desc* desc);
SL_API void sl_os_cond_destroy(sl_os_cond cond);
/* Releases `mutex` entirely, however many times the caller locked it, waits for a signal, then locks it again as
   many times. Game thread. */
SL_API sl_result sl_os_cond_wait(sl_os_cond cond, sl_os_mutex mutex);
/* Wakes every waiting thread; they take the mutex back in priority order. Game thread or interrupt context. */
SL_API void sl_os_cond_broadcast(sl_os_cond cond);

/* ---- Alarms ---------------------------------------------------------------------------------------------- */

/* Runs in interrupt context. The alarm may be set again or cancelled from its own callback. */
typedef void (*sl_os_alarm_fn)(void* user, sl_os_alarm alarm);

typedef struct sl_os_alarm_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_os_alarm_desc); /* in C: SL_SIZE(sl_os_alarm_desc) */
    sl_os_alarm_fn fn; /* required */
    void* user;
    const char* name; /* copied */
} sl_os_alarm_desc;

/* Any thread. */
SL_API sl_os_alarm sl_os_alarm_create(const sl_os_alarm_desc* desc);
SL_API void sl_os_alarm_destroy(sl_os_alarm alarm);

/* Arms the alarm at time base value `due`, replacing any earlier setting. A nonzero period repeats it at
   due + n * period for every n, computed from n so it never drifts; every occurrence fires, late ones as soon as
   interrupts are delivered. An alarm already due fires at the next delivery. Any thread. */
SL_API sl_result sl_os_alarm_set(sl_os_alarm alarm, uint64_t due, uint64_t period);
/* sl_os_alarm_set at sl_os_get_ticks() + delay. Any thread. */
SL_API sl_result sl_os_alarm_set_in(sl_os_alarm alarm, uint64_t delay, uint64_t period);
/* Disarms the alarm. Any thread. */
SL_API sl_result sl_os_alarm_cancel(sl_os_alarm alarm);
/* The time of the alarm's next occurrence, or 0 when it is not armed. Any thread. */
SL_API uint64_t sl_os_alarm_due(sl_os_alarm alarm);

/* ---- Time base and calendar ------------------------------------------------------------------------------ */

/* The time base: console timer ticks since 2000-01-01 00:00 local time, plus the clock offset the game set
   (sl_os_set_ticks). Game thread or interrupt context; any thread in normal mode. */
SL_API uint64_t sl_os_get_ticks(void);
/* Ticks per second of the running time base, or of the GameCube's when not started. Any thread. */
SL_API uint32_t sl_os_time_base_hz(void);
/* Exact conversions at the running rate: floor(ns * hz / 10^9) and ceil(ticks * 10^9 / hz), saturating at
   UINT64_MAX. Rounding the second up makes sl_os_ns_to_ticks(sl_os_ticks_to_ns(t)) == t for every t, and the
   nanoseconds name the first instant at which tick t has begun. Any thread. */
SL_API uint64_t sl_os_ns_to_ticks(uint64_t ns);
SL_API uint64_t sl_os_ticks_to_ns(uint64_t ticks);

/* Sets the console clock: sl_os_get_ticks() returns `ticks` now and counts on from there. Changes
   sl_os_settings.clock_offset_ticks, never the host clock. Game thread or interrupt context. */
SL_API sl_result sl_os_set_ticks(uint64_t ticks);

/* Converts a time base value at the running rate to the local date and time it names. Any thread. */
SL_API void sl_os_ticks_to_calendar(uint64_t ticks, sl_os_calendar* out);
/* The time base value for a local date and time from 2000-01-01 on; weekday and year_day are ignored. Fails with
   SL_ERROR_INVALID_ARGUMENT for a field out of range or a date before 2000. Any thread. */
SL_API sl_result sl_os_calendar_to_ticks(const sl_os_calendar* calendar, uint64_t* ticks);

/* ---- System settings ------------------------------------------------------------------------------------- */

typedef enum sl_os_language {
    SL_OS_LANGUAGE_DEFAULT = 0, /* English */
    SL_OS_LANGUAGE_ENGLISH = 1,
    SL_OS_LANGUAGE_GERMAN = 2,
    SL_OS_LANGUAGE_FRENCH = 3,
    SL_OS_LANGUAGE_SPANISH = 4,
    SL_OS_LANGUAGE_ITALIAN = 5,
    SL_OS_LANGUAGE_DUTCH = 6,
    SL_OS_LANGUAGE_JAPANESE = 7
} sl_os_language;

typedef enum sl_os_sound_mode {
    SL_OS_SOUND_DEFAULT = 0, /* stereo */
    SL_OS_SOUND_MONO = 1,
    SL_OS_SOUND_STEREO = 2,
    SL_OS_SOUND_SURROUND = 3 /* Wii only */
} sl_os_sound_mode;

/* An on/off setting whose zero value means the setting's documented default. */
typedef enum sl_os_toggle { SL_OS_TOGGLE_DEFAULT = 0, SL_OS_TOGGLE_OFF = 1, SL_OS_TOGGLE_ON = 2 } sl_os_toggle;

typedef enum sl_os_font_encoding {
    SL_OS_FONT_DEFAULT = 0, /* ANSI */
    SL_OS_FONT_ANSI = 1,
    SL_OS_FONT_SHIFT_JIS = 2
} sl_os_font_encoding;

/* The console's battery-backed settings that games read at boot. A port loads them from its settings store before
   the game boots and saves them when they change. Zero fields mean their defaults. */
typedef struct sl_os_settings {
    uint32_t struct_size SL_SIZE_INIT(sl_os_settings); /* in C: SL_SIZE(sl_os_settings) */
    sl_os_language language;           /* also picks the language of a PAL disc */
    sl_os_sound_mode sound_mode;       /* default stereo */
    sl_os_toggle progressive_scan;     /* default off */
    sl_os_toggle component_cable;      /* default on: games check it before offering progressive scan */
    sl_os_toggle pal60;                /* EuRGB60; default off */
    sl_os_font_encoding font_encoding; /* follows the disc's region; default ANSI */
    int64_t clock_offset_ticks;        /* added to the time base; set by sl_os_set_ticks */
} sl_os_settings;

/* Copies the settings with every default resolved, so no field is zero except clock_offset_ticks. Works before
   sl_os_start. SL_ERROR_INVALID_ARGUMENT for a NULL `out` or one whose struct_size is not set. Any thread. */
SL_API sl_result sl_os_settings_get(sl_os_settings* out);
/* Replaces the settings. Kept across sl_os_stop and sl_os_start. Any thread. */
SL_API sl_result sl_os_settings_set(const sl_os_settings* settings);

/* Registers the system settings as library settings (settings.h), so the settings file keeps them and the overlay
   shows them, and adopts their values:
     sonar.system.language          choice: english, german, french, spanish, italian, dutch, japanese
     sonar.system.sound_mode        choice: mono, stereo, surround
     sonar.system.progressive_scan  bool
     sonar.system.component_cable   bool, default true
     sonar.system.pal60             bool
     sonar.system.clock_offset      int, hidden: the clock offset the game set
   From then until sl_shutdown the two stay in step. A change to a library setting reaches sl_os_settings_get when
   it takes effect: at the next tick boundary, since games read these as part of the simulation, the clock offset
   too, so a recording holds each change with its tick (input.h). sl_os_settings_set and sl_os_set_ticks act at
   once and store their values in the library settings, a zero field resetting its setting to the default; the
   next boundary applies the stored value, which is the one already in effect. sl_os_settings_set stores only the
   fields it changes, so writing back a field as it is in effect, as a read-modify-write of another field does,
   leaves a command-line override (settings.h) unstored. During a replay (input.h) they act
   at once and store nothing: the recording gives the same change at that boundary, and a replayed game leaves the
   player's settings as they were. The font encoding is the port's to
   set and has no setting. Call it after sl_init and after loading the settings file, before the game boots.
   SL_ERROR_ALREADY_INITIALIZED when bound; SL_ERROR_NOT_INITIALIZED before sl_init. Main thread. */
SL_API sl_result sl_os_settings_bind(void);

/* ---- Reset ----------------------------------------------------------------------------------------------- */

/* The most memory a hot reset keeps for the next boot. */
#define SL_OS_RESET_REGION_MAX (64u * 1024u)

typedef struct sl_os_reset_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_os_reset_desc); /* in C: SL_SIZE(sl_os_reset_desc) */
    uint32_t code;      /* the game's reset code, read back at the next boot */
    const void* region; /* memory a hot reset keeps, such as Animal Crossing's reset buffer; may be NULL */
    size_t region_size; /* at most SL_OS_RESET_REGION_MAX */
} sl_os_reset_desc;

/* Re-launches the process with the reset code and region. The default handler re-executes the program where the
   platform allows; a port that cannot, or that returns to its title screen instead, installs its own. Returns only on
   failure: SL_ERROR_UNSUPPORTED when no handler can re-launch. Game thread. */
SL_API sl_result sl_os_reset(const sl_os_reset_desc* desc);

/* Performs a reset. `state` is the serialized code and region for sl_os_reset_state_parse in the new process. */
typedef sl_result (*sl_os_reset_fn)(void* user, const void* state, size_t state_size);
/* Installs the reset handler; NULL restores the default. Any thread. */
SL_API void sl_os_set_reset_handler(sl_os_reset_fn fn, void* user);

/* The reset the process booted from: nonzero when there was one, filling *code and copying up to `capacity` bytes
   of the region into `region`, with the region's full size in *region_size. Each pointer may be NULL. Any
   thread. */
SL_API int sl_os_boot_reset(uint32_t* code, void* region, size_t capacity, size_t* region_size);

/* Serialized reset state, for handlers that carry it to the new process themselves. parse makes the next
   sl_os_boot_reset report it. Any thread. */
SL_API sl_result sl_os_reset_state_parse(const void* state, size_t state_size);

SL_EXTERN_C_END

#endif
