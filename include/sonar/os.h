// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   The console CPU model, which runs a game's threads and interrupts as the console's single CPU did: game threads
   under one CPU token, interrupt context, message queues, alarms, the console time base, the calendar and system
   settings, and reset. The arenas that hold the game's heaps are in mem.h.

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

   Errors. Before sl_os_start, a function that needs the model returns SL_ERROR_NOT_INITIALIZED, or does nothing and
   returns 0 or the zero handle; the time conversions, the calendar, the system settings and reset work without it.
   A function that returns sl_result gives SL_ERROR_NOT_FOUND for a zero or stale handle; the others do nothing or
   return 0. A call from a caller that a function's comment does not name is a bug: the functions that check log an
   error, fail an assertion in debug builds, and then do nothing or return SL_ERROR_UNSUPPORTED, as their comments
   say.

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

/** A game thread, made by sl_os_thread_create or sl_os_thread_attach and freed by sl_os_thread_destroy or
    sl_os_stop. A zero id is no thread. */
typedef struct sl_os_thread {
    uint32_t id; /**< the thread's id; 0 is none */
} sl_os_thread;
/** A message queue, made by sl_os_queue_create and freed by sl_os_queue_destroy or sl_os_stop. A zero id is no
    queue. */
typedef struct sl_os_queue {
    uint32_t id; /**< the queue's id; 0 is none */
} sl_os_queue;
/** An alarm, made by sl_os_alarm_create and freed by sl_os_alarm_destroy or sl_os_stop. A zero id is no alarm. */
typedef struct sl_os_alarm {
    uint32_t id; /**< the alarm's id; 0 is none */
} sl_os_alarm;
/** An interrupt source, made by sl_os_irq_create and freed by sl_os_irq_destroy or sl_os_stop. A zero id is no
    source. */
typedef struct sl_os_irq {
    uint32_t id; /**< the source's id; 0 is none */
} sl_os_irq;
/** A mutex, made by sl_os_mutex_create and freed by sl_os_mutex_destroy or sl_os_stop. A zero id is no mutex. */
typedef struct sl_os_mutex {
    uint32_t id; /**< the mutex's id; 0 is none */
} sl_os_mutex;
/** A condition variable, made by sl_os_cond_create and freed by sl_os_cond_destroy or sl_os_stop. A zero id is no
    condition variable. */
typedef struct sl_os_cond {
    uint32_t id; /**< the condition variable's id; 0 is none */
} sl_os_cond;

/* ---- Lifetime -------------------------------------------------------------------------------------------- */

/** GameCube time base: the 162 MHz bus clock divided by 4. */
#define SL_OS_TIME_BASE_GAMECUBE 40500000u
/** Wii time base: the 243 MHz bus clock divided by 4. */
#define SL_OS_TIME_BASE_WII 60750000u

/** A broken-down local date and time. month 1-12, day 1-31, weekday 0-6 from Sunday, year_day 0-365. weekday and
    year_day are outputs only. */
typedef struct sl_os_calendar {
    int32_t year;        /**< the full year; sl_os_calendar_to_ticks takes 2000 on */
    int32_t month;       /**< 1-12 */
    int32_t day;         /**< day of the month, 1-31 */
    int32_t hour;        /**< 0-23 */
    int32_t minute;      /**< 0-59 */
    int32_t second;      /**< 0-59 */
    int32_t millisecond; /**< 0-999 */
    int32_t microsecond; /**< 0-999, within the millisecond */
    int32_t weekday;     /**< 0-6 from Sunday; output only */
    int32_t year_day;    /**< days since January 1, 0-365; output only */
} sl_os_calendar;

/** Describes the CPU model for sl_os_start. A zeroed field means its documented default. */
typedef struct sl_os_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_os_desc); /**< in C: SL_SIZE(sl_os_desc) */
    /** Time base ticks per second; 0 means SL_OS_TIME_BASE_GAMECUBE. */
    uint32_t time_base_hz;
    /** Nonzero selects deterministic mode: interrupts and alarms are delivered only by sl_os_irq_dispatch. */
    int32_t deterministic;
    /** Now, in nanoseconds, on a clock that never goes backward. NULL means the host's monotonic clock, or in
        deterministic mode the runtime's virtual time, which moves only as the runtime's ticks and retraces do.
        Called with os's internal lock held, from game threads, interrupt context and os's own service thread. */
    uint64_t (*time_fn)(void* user);
    void* time_user; /**< passed to time_fn */
    /** The local date and time the time base starts from. NULL means the host's local date and time at
        sl_os_start; deterministic mode passes the date recorded with the replay. Read during sl_os_start. A date that
        sl_os_calendar_to_ticks refuses logs a warning, and the time base starts at 2000-01-01 instead. */
    const sl_os_calendar* start_calendar;
    /** Host stack size for game threads that do not ask for one; 0 means 1 MiB, or 4 MiB under sanitizers. */
    size_t stack_size;
} sl_os_desc;

/** Starts the CPU model. `desc` may be NULL, meaning every default. Returns SL_OK; SL_ERROR_ALREADY_INITIALIZED
    when started; SL_ERROR_BUSY when the caller is a game thread, or when an attached thread was left in the model at
    an earlier sl_os_stop, after which the model cannot start again in this process; or SL_ERROR_OUT_OF_MEMORY when
    the host refuses os's service thread in normal mode. Any thread that is not a game thread. */
SL_API sl_result sl_os_start(const sl_os_desc* desc);

/** Stops the CPU model and destroys every object it holds. Waits until no game thread holds the token. Threads that
    are still blocked with game code on their stacks never run again: their host threads are abandoned, parked, so
    their stack objects are never destroyed, as on the console. sl_shutdown does this too. Does nothing when not
    started, or from a game thread. Every attached thread must have exited (sl_os_thread_exit) first: one that has
    not is a logged error and an assertion, and the model's memory stays taken, so sl_os_start fails with
    SL_ERROR_BUSY for the rest of the process. Any thread that is not a game thread. */
SL_API void sl_os_stop(void);

/** Nonzero between sl_os_start and sl_os_stop. Any thread. */
SL_API int sl_os_is_started(void);
/** Nonzero when started in deterministic mode. Any thread. */
SL_API int sl_os_is_deterministic(void);

/* ---- Game threads ---------------------------------------------------------------------------------------- */

/** A game thread's entry point. Returning from it exits the thread with the returned value. */
typedef void* (*sl_os_thread_fn)(void* arg);

/** Describes a game thread for sl_os_thread_create and sl_os_thread_attach. */
typedef struct sl_os_thread_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_os_thread_desc); /**< in C: SL_SIZE(sl_os_thread_desc) */
    sl_os_thread_fn entry; /**< required for sl_os_thread_create; ignored by sl_os_thread_attach */
    void* arg;             /**< passed to entry */
    int32_t priority;      /**< larger runs first; 0 is a valid priority and the default */
    /** Host stack size; 0 means sl_os_desc.stack_size. sonarlib sizes every game thread's stack: kits pass 0 and
        ignore the stack memory and size the game passes, which are too small for native code. */
    size_t stack_size;
    const char* name; /**< copied, up to 31 bytes; shown to debuggers where the host allows */
} sl_os_thread_desc;

/** A game thread's state, as sl_os_thread_get_info reports it. */
typedef enum sl_os_thread_state {
    SL_OS_THREAD_INVALID = 0, /**< no thread; never reported */
    SL_OS_THREAD_CREATED = 1, /**< not started */
    SL_OS_THREAD_READY = 2,   /**< waiting for the token */
    SL_OS_THREAD_RUNNING = 3, /**< holds the token */
    SL_OS_THREAD_WAITING = 4, /**< blocked on a queue, mutex, condition, sleep or join */
    SL_OS_THREAD_HOST = 5,    /**< gave the token up for a blocking host call */
    SL_OS_THREAD_EXITED = 6   /**< exited or cancelled; the handle stays until sl_os_thread_destroy */
} sl_os_thread_state;

/** A game thread's state and priorities, filled by sl_os_thread_get_info. */
typedef struct sl_os_thread_info {
    uint32_t struct_size SL_SIZE_INIT(sl_os_thread_info); /**< in C: SL_SIZE(sl_os_thread_info) */
    sl_os_thread_state state;                             /**< its state at the time of the call */
    int32_t priority;            /**< effective, raised by priority inheritance while it owns a contended mutex */
    int32_t base_priority;       /**< as set */
    uint32_t suspend_count;      /**< suspends not yet resumed; nonzero keeps the thread from running */
    int32_t interrupts_disabled; /**< nonzero while the thread keeps interrupts disabled (sl_os_irq_disable) */
    const char* name;            /**< valid until the thread is destroyed */
} sl_os_thread_info;

/** Creates a game thread that has not started; its host thread exists and waits. Returns the zero handle when not
    started, when `desc` or its entry is NULL, when no handle is free, or when the host refuses a thread, which is
    logged. Any thread. */
SL_API sl_os_thread sl_os_thread_create(const sl_os_thread_desc* desc);

/** Makes a created thread ready. If it outranks the caller, the caller gives up the token here. Returns SL_OK;
    SL_ERROR_NOT_INITIALIZED; SL_ERROR_NOT_FOUND for a zero or stale handle; or SL_ERROR_BUSY when the thread was
    already started or was cancelled. Any thread; from outside the model the new thread runs once the token is
    free. */
SL_API sl_result sl_os_thread_start(sl_os_thread thread);

/** Makes the calling host thread a game thread, as the console's boot thread was, and returns once it holds the
    token. desc may be NULL; entry and arg are ignored. `out` may be NULL. The thread leaves the model through
    sl_os_thread_exit, which it must call before sl_os_stop. Returns SL_OK; SL_ERROR_NOT_INITIALIZED; SL_ERROR_BUSY
    when the caller already is a game thread or runs in interrupt context; or SL_ERROR_OUT_OF_MEMORY when no handle
    is free. Any thread that is not a game thread. */
SL_API sl_result sl_os_thread_attach(const sl_os_thread_desc* desc, sl_os_thread* out);

/** Exits the calling thread with `value`, waking threads that join it. On a created thread this never returns: the
    host thread parks for good with the game's frames on its stack, unwinding nothing, as the console abandoned the
    stack. On an attached thread it gives up the token and returns, and the host thread is no longer a game thread.
    Game thread. */
SL_API void sl_os_thread_exit(void* value);

/** Waits for `thread` to exit and stores its exit value in *value when value is not NULL; a cancelled thread's is
    NULL. A game thread gives up the token while it waits. Returns SL_OK; SL_ERROR_NOT_INITIALIZED;
    SL_ERROR_UNSUPPORTED in interrupt context or on a game thread that gave its token up; SL_ERROR_NOT_FOUND for a
    zero or stale handle, or when the thread is destroyed while the caller waits; or SL_ERROR_INVALID_ARGUMENT for
    the calling thread itself. Game thread, or any thread that is not a game thread. */
SL_API sl_result sl_os_thread_join(sl_os_thread thread, void** value);

/** Stops a thread for good. A created thread that never ran ends now. A thread that is ready, waiting or suspended
    never runs again, and threads joining it wake with a NULL value; its host thread is parked as in
    sl_os_thread_exit. It lets go of every mutex it owns. Cancelling the calling thread is sl_os_thread_exit(NULL).
    Returns SL_OK, also for a thread that has already exited; SL_ERROR_NOT_INITIALIZED; SL_ERROR_UNSUPPORTED from
    another caller; SL_ERROR_NOT_FOUND for a zero or stale handle; or SL_ERROR_INVALID_ARGUMENT for an attached
    thread, or in interrupt context for the interrupted thread. Game thread or interrupt context (not the interrupted
    thread). */
SL_API sl_result sl_os_thread_cancel(sl_os_thread thread);

/** Releases an exited or never-started thread's handle, joining its host thread. Returns SL_OK;
    SL_ERROR_NOT_INITIALIZED; SL_ERROR_NOT_FOUND for a zero or stale handle; or SL_ERROR_BUSY for a thread that is
    still running or could run, for the calling thread, or while another call destroys the thread. Any thread. */
SL_API sl_result sl_os_thread_destroy(sl_os_thread thread);

/** The thread holding the token: in interrupt context, the interrupted thread. The zero handle on a host thread
    outside the model, in interrupt context delivered while no thread held the token, and when not started. Any
    thread. */
SL_API sl_os_thread sl_os_thread_current(void);

/** Gives the token to the first ready thread of equal or higher priority, if any; the caller becomes ready behind
    the threads of its own priority. Game thread. */
SL_API void sl_os_thread_yield(void);

/** Waits for `ticks` of the time base; 0 yields. The thread wakes in interrupt context when its time comes: in
    deterministic mode, at the first sl_os_irq_dispatch at or after it. Game thread. */
SL_API void sl_os_thread_sleep(uint64_t ticks);

/** Adds one to a thread's suspend count and returns the previous count. A suspended thread does not run until its
    count returns to 0; suspending the caller gives up the token. Returns 0 without suspending for a zero or stale
    handle, an exited thread, or a count already at UINT32_MAX, so 0 alone does not tell success. Game thread or
    interrupt context. */
SL_API uint32_t sl_os_thread_suspend(sl_os_thread thread);

/** Subtracts one from a nonzero suspend count and returns the previous count. Reaching 0 makes the thread ready,
    and it takes the token at once if it outranks the caller. Returns 0, changing nothing, for a zero or stale handle
    or a count already at 0. Game thread or interrupt context. */
SL_API uint32_t sl_os_thread_resume(sl_os_thread thread);

/** Sets a thread's base priority; reordering ready and wait lists, and giving up the token when the caller no
    longer outranks a ready thread. Returns SL_OK, SL_ERROR_NOT_INITIALIZED, or SL_ERROR_NOT_FOUND for a zero or
    stale handle. Game thread or interrupt context. */
SL_API sl_result sl_os_thread_set_priority(sl_os_thread thread, int32_t priority);

/** Fills *info with the thread's state and priorities. Returns SL_OK; SL_ERROR_NOT_INITIALIZED;
    SL_ERROR_INVALID_ARGUMENT when info is NULL; or SL_ERROR_NOT_FOUND for a zero or stale handle. Any thread. */
SL_API sl_result sl_os_thread_get_info(sl_os_thread thread, sl_os_thread_info* info);

/** Gives the token up before a blocking host call, such as a file read, so other game threads keep running:
    release, make the call, then sl_os_token_acquire. Between the two the thread must not touch game state or call
    os; it is in SL_OS_THREAD_HOST. Game thread. */
SL_API void sl_os_token_release(void);
/** Takes the token back after sl_os_token_release: returns once the thread holds it again, ready at its priority
    like a woken thread. A thread cancelled during its host call, as sl_os_stop cancels every created thread, parks
    here for good. Without a release it fails an assertion in debug builds and does nothing. The thread that called
    sl_os_token_release. */
SL_API void sl_os_token_acquire(void);

/* ---- Interrupts ------------------------------------------------------------------------------------------ */

/** Runs in interrupt context. */
typedef void (*sl_os_irq_fn)(void* user);

/** Describes an interrupt source for sl_os_irq_create. */
typedef struct sl_os_irq_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_os_irq_desc); /**< in C: SL_SIZE(sl_os_irq_desc) */
    sl_os_irq_fn fn;                                   /**< required */
    void* user;                                        /**< passed to fn */
    const char* name;                                  /**< copied, up to 31 bytes; NULL is an empty name */
} sl_os_irq_desc;

/** An interrupt source: the retrace, audio-frame, disc and card sources are each one. Pending raises are delivered
    in source creation order, each source's in the order raised, after the alarms that are due. Returns the zero
    handle when not started, when `desc` or its fn is NULL, or when no handle is free. Any thread. */
SL_API sl_os_irq sl_os_irq_create(const sl_os_irq_desc* desc);
/** Removes the source and drops its pending raises. A zero or stale handle does nothing. Any thread. */
SL_API void sl_os_irq_destroy(sl_os_irq irq);

/** Asks for one run of the source's callback in interrupt context. From a game thread the raise is a handoff point,
    as every function here is, so the callback and any thread it readies may run before it returns. From any other
    thread it never blocks: os's service thread or a game thread's next handoff point delivers it. In deterministic
    mode only the next sl_os_irq_dispatch delivers it. Returns SL_OK; SL_ERROR_NOT_INITIALIZED; SL_ERROR_NOT_FOUND
    for a zero or stale handle; or SL_ERROR_BUSY when UINT32_MAX raises are already pending. Any thread. */
SL_API sl_result sl_os_irq_raise(sl_os_irq irq);

/** Keeps interrupt context out of the calling thread until restored, exactly where the game disabled interrupts.
    Returns the previous state for sl_os_irq_restore: nonzero when interrupts were already disabled. The state
    belongs to the thread, as the console saved it with the thread's registers: a thread that waits with interrupts
    disabled lets interrupts run while others hold the token. In interrupt context it returns nonzero; elsewhere,
    and when not started, it does nothing and returns 0. Game thread or interrupt context (always disabled). */
SL_API int sl_os_irq_disable(void);
/** Lets interrupt context into the calling thread again, delivering what is pending, and returns the previous state
    for sl_os_irq_restore as sl_os_irq_disable does. In interrupt context it does nothing and returns nonzero;
    elsewhere, and when not started, it does nothing and returns 0. Game thread or interrupt context. */
SL_API int sl_os_irq_enable(void);
/** Restores a state from sl_os_irq_disable or sl_os_irq_enable. Re-enabling delivers what is pending. Does nothing
    outside a game thread. Game thread or interrupt context. */
SL_API void sl_os_irq_restore(int previous);

/** Nonzero while the caller is running in interrupt context. Any thread. */
SL_API int sl_os_is_irq_active(void);

/** A fixed point: runs, in interrupt context on the calling thread, every alarm due at the current time in order of due
    time then alarm creation, then every pending raise. A game thread is interrupted where it calls this, and gives the
    token to a higher-priority thread the interrupts readied; it gets SL_ERROR_BUSY with interrupts disabled. A thread
    that holds the CPU, as the runtime does at a tick's boundary, dispatches at once. Any other thread waits until no
    game thread holds the token or is ready; a game thread that gave its token up gets SL_ERROR_UNSUPPORTED. Returns
    SL_ERROR_NOT_INITIALIZED when not started. The only way interrupts are delivered in deterministic mode; optional
    in normal mode. Game thread, or any thread that is not a game thread; in interrupt context it does nothing and
    returns SL_OK. */
SL_API sl_result sl_os_irq_dispatch(void);

/* ---- Message queues -------------------------------------------------------------------------------------- */

/** Whether a queue call waits when it cannot complete at once. */
typedef enum sl_os_block {
    SL_OS_NOBLOCK = 0, /**< fail with SL_ERROR_BUSY instead of waiting */
    SL_OS_BLOCK = 1    /**< wait; game threads only */
} sl_os_block;

/** Describes a message queue for sl_os_queue_create. */
typedef struct sl_os_queue_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_os_queue_desc); /**< in C: SL_SIZE(sl_os_queue_desc) */
    uint32_t capacity;                                   /**< messages; 0 means 1 */
    /** Storage for `capacity` messages, owned by the caller, such as the array a game passes with its queue; NULL
        makes the queue allocate its own. The messages then sit where the game put them, for state dumps. It must
        stay valid until the queue is destroyed. */
    void** storage;
    const char* name; /**< copied, up to 31 bytes; NULL is an empty name */
} sl_os_queue_desc;

/** A fixed-capacity queue of pointer-sized messages. Sending and receiving never allocate. Threads blocked on a
    queue wake highest priority first, then in the order they blocked. `desc` may be NULL, meaning a capacity of 1.
    Returns the zero handle when not started, when allocating the messages fails, or when no handle is free. Any
    thread. */
SL_API sl_os_queue sl_os_queue_create(const sl_os_queue_desc* desc);
/** Wakes threads blocked on the queue; their calls fail with SL_ERROR_NOT_FOUND. Frees the messages' storage when
    the queue allocated it. A zero or stale handle does nothing. Any thread. */
SL_API void sl_os_queue_destroy(sl_os_queue queue);

/** Appends a message, or with SL_OS_BLOCK waits for room. Wakes the highest-priority receiver, which takes the
    token here if it outranks the caller. Returns SL_OK; SL_ERROR_NOT_INITIALIZED; SL_ERROR_UNSUPPORTED from a caller
    not named below; SL_ERROR_NOT_FOUND for a zero or stale handle, or a queue destroyed while the caller waits; or
    SL_ERROR_BUSY when full and not blocking. Game thread; with
    SL_OS_NOBLOCK also interrupt context or a host thread outside the model, whose wakeup takes effect at the token
    holder's next os call. */
SL_API sl_result sl_os_queue_send(sl_os_queue queue, void* message, sl_os_block block);
/** sl_os_queue_send to the front, so the message is received next, with the same results. The same threads as
    sl_os_queue_send. */
SL_API sl_result sl_os_queue_jam(sl_os_queue queue, void* message, sl_os_block block);
/** Takes the oldest message into *message (when not NULL), or with SL_OS_BLOCK waits for one. Wakes the
    highest-priority blocked sender. Returns SL_OK; SL_ERROR_NOT_INITIALIZED; SL_ERROR_UNSUPPORTED from a caller not
    named below; SL_ERROR_NOT_FOUND for a zero or stale handle, or a queue destroyed while the caller waits; or
    SL_ERROR_BUSY when empty and not blocking. Game thread; with
    SL_OS_NOBLOCK also interrupt context or a host thread outside the model. */
SL_API sl_result sl_os_queue_receive(sl_os_queue queue, void** message, sl_os_block block);
/** Messages waiting; 0 for a zero or stale handle, and when not started. Game thread or interrupt context. */
SL_API uint32_t sl_os_queue_count(sl_os_queue queue);
/** The most messages the queue holds; 0 for a zero or stale handle, and when not started. Game thread or interrupt
    context. */
SL_API uint32_t sl_os_queue_capacity(sl_os_queue queue);

/* ---- Mutexes and conditions ------------------------------------------------------------------------------ */

/** Describes a mutex for sl_os_mutex_create. */
typedef struct sl_os_mutex_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_os_mutex_desc); /**< in C: SL_SIZE(sl_os_mutex_desc) */
    const char* name;                                    /**< copied, up to 31 bytes; NULL is an empty name */
} sl_os_mutex_desc;

/** A recursive mutex between game threads, with priority inheritance: a thread that owns a mutex runs at least at
    the priority of the threads waiting for it. `desc` may be NULL. Returns the zero handle when not started or when
    no handle is free. Any thread. */
SL_API sl_os_mutex sl_os_mutex_create(const sl_os_mutex_desc* desc);
/** Takes the mutex from its owner and wakes waiters; their calls fail with SL_ERROR_NOT_FOUND. A zero or stale
    handle does nothing. Any thread. */
SL_API void sl_os_mutex_destroy(sl_os_mutex mutex);
/** Locks the mutex, waiting while another thread owns it. The owner may lock it again, and unlocks it as many
    times. Returns SL_OK; SL_ERROR_NOT_INITIALIZED; SL_ERROR_UNSUPPORTED outside a game thread; SL_ERROR_NOT_FOUND
    for a zero or stale handle, or a mutex destroyed while the caller waits; or SL_ERROR_BUSY when the caller already
    holds it UINT32_MAX times. Game thread. */
SL_API sl_result sl_os_mutex_lock(sl_os_mutex mutex);
/** sl_os_mutex_lock without waiting: fails with SL_ERROR_BUSY also when another thread owns the mutex. Game
    thread. */
SL_API sl_result sl_os_mutex_try_lock(sl_os_mutex mutex);
/** Unlocks the mutex once; the last unlock lets it go and wakes its waiters. Returns SL_OK;
    SL_ERROR_NOT_INITIALIZED; SL_ERROR_UNSUPPORTED outside a game thread; SL_ERROR_NOT_FOUND for a zero or stale
    handle; or SL_ERROR_INVALID_ARGUMENT when the caller does not own it. Game thread. */
SL_API sl_result sl_os_mutex_unlock(sl_os_mutex mutex);

/** Describes a condition variable for sl_os_cond_create. */
typedef struct sl_os_cond_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_os_cond_desc); /**< in C: SL_SIZE(sl_os_cond_desc) */
    const char* name;                                   /**< copied, up to 31 bytes; NULL is an empty name */
} sl_os_cond_desc;

/** A condition variable for game threads, waited on with a mutex. `desc` may be NULL. Returns the zero handle when
    not started or when no handle is free. Any thread. */
SL_API sl_os_cond sl_os_cond_create(const sl_os_cond_desc* desc);
/** Wakes waiting threads, whose sl_os_cond_wait fails with SL_ERROR_NOT_FOUND once it has the mutex back. A zero or
    stale handle does nothing. Any thread. */
SL_API void sl_os_cond_destroy(sl_os_cond cond);
/** Releases `mutex` entirely, however many times the caller locked it, waits for a signal, then locks it again as
    many times. Returns SL_OK; SL_ERROR_NOT_INITIALIZED; SL_ERROR_UNSUPPORTED outside a game thread;
    SL_ERROR_NOT_FOUND for a zero or stale handle, for a condition variable destroyed while the caller waits (the
    mutex is locked again), or for a mutex destroyed meanwhile (it is not); or SL_ERROR_INVALID_ARGUMENT when the
    caller does not own `mutex`. Game thread. */
SL_API sl_result sl_os_cond_wait(sl_os_cond cond, sl_os_mutex mutex);
/** Wakes every waiting thread; they take the mutex back in priority order. A zero or stale handle does nothing.
    Game thread or interrupt context. */
SL_API void sl_os_cond_broadcast(sl_os_cond cond);

/* ---- Alarms ---------------------------------------------------------------------------------------------- */

/** Runs in interrupt context. The alarm may be set again or cancelled from its own callback. */
typedef void (*sl_os_alarm_fn)(void* user, sl_os_alarm alarm);

/** Describes an alarm for sl_os_alarm_create. */
typedef struct sl_os_alarm_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_os_alarm_desc); /**< in C: SL_SIZE(sl_os_alarm_desc) */
    sl_os_alarm_fn fn;                                   /**< required */
    void* user;                                          /**< passed to fn */
    const char* name;                                    /**< copied, up to 31 bytes; NULL is an empty name */
} sl_os_alarm_desc;

/** An alarm, not yet armed. Returns the zero handle when not started, when `desc` or its fn is NULL, or when no
    handle is free. Any thread. */
SL_API sl_os_alarm sl_os_alarm_create(const sl_os_alarm_desc* desc);
/** Disarms and frees the alarm. A zero or stale handle does nothing. Any thread. */
SL_API void sl_os_alarm_destroy(sl_os_alarm alarm);

/** Arms the alarm at time base value `due`, replacing any earlier setting. A nonzero period repeats it at
    due + n * period for every n, computed from n so it never drifts; every occurrence fires, late ones as soon as
    interrupts are delivered. An alarm already due fires at the next delivery. Returns SL_OK,
    SL_ERROR_NOT_INITIALIZED, or SL_ERROR_NOT_FOUND for a zero or stale handle. Any thread. */
SL_API sl_result sl_os_alarm_set(sl_os_alarm alarm, uint64_t due, uint64_t period);
/** sl_os_alarm_set at sl_os_get_ticks() + delay, saturating at UINT64_MAX, with the same results. Any thread. */
SL_API sl_result sl_os_alarm_set_in(sl_os_alarm alarm, uint64_t delay, uint64_t period);
/** Disarms the alarm. Returns SL_OK, also when it was not armed; SL_ERROR_NOT_INITIALIZED; or SL_ERROR_NOT_FOUND
    for a zero or stale handle. Any thread. */
SL_API sl_result sl_os_alarm_cancel(sl_os_alarm alarm);
/** The time of the alarm's next occurrence, or 0 when it is not armed, for a zero or stale handle, and when not
    started. Any thread. */
SL_API uint64_t sl_os_alarm_due(sl_os_alarm alarm);

/* ---- Time base and calendar ------------------------------------------------------------------------------ */

/** The time base: console timer ticks since 2000-01-01 00:00 local time, plus the clock offset the game set
    (sl_os_set_ticks). 0 when not started. Game thread or interrupt context; any thread in normal mode. */
SL_API uint64_t sl_os_get_ticks(void);
/** Ticks per second of the running time base, or of the GameCube's when not started. Any thread. */
SL_API uint32_t sl_os_time_base_hz(void);
/** @name Time base conversions */
/** @{ */
/** Exact conversions at the running rate, or the GameCube's when not started: floor(ns * hz / 10^9) and
    ceil(ticks * 10^9 / hz), saturating at UINT64_MAX. Rounding the second up makes
    sl_os_ns_to_ticks(sl_os_ticks_to_ns(t)) == t for every t, and the nanoseconds name the first instant at which
    tick t has begun. Any thread. */
SL_API uint64_t sl_os_ns_to_ticks(uint64_t ns);
SL_API uint64_t sl_os_ticks_to_ns(uint64_t ticks);
/** @} */

/** Sets the console clock: sl_os_get_ticks() returns `ticks` now and counts on from there. Changes
    sl_os_settings.clock_offset_ticks, never the host clock. Returns SL_OK, or SL_ERROR_NOT_INITIALIZED when not
    started. Game thread or interrupt context. */
SL_API sl_result sl_os_set_ticks(uint64_t ticks);

/** Converts a time base value to the local date and time it names, at the running rate, or the GameCube's when not
    started. Does nothing when `out` is NULL. Any thread. */
SL_API void sl_os_ticks_to_calendar(uint64_t ticks, sl_os_calendar* out);
/** The time base value for a local date and time from 2000-01-01 on, at the running rate, or the GameCube's when
    not started; weekday and year_day are ignored. Fails with SL_ERROR_INVALID_ARGUMENT when either pointer is NULL,
    for a field out of range or a date before 2000, or when the value does not fit in 64 bits. Any thread. */
SL_API sl_result sl_os_calendar_to_ticks(const sl_os_calendar* calendar, uint64_t* ticks);

/* ---- System settings ------------------------------------------------------------------------------------- */

/** The console's language setting. */
typedef enum sl_os_language {
    SL_OS_LANGUAGE_DEFAULT = 0, /**< English */
    SL_OS_LANGUAGE_ENGLISH = 1, /**< English */
    SL_OS_LANGUAGE_GERMAN = 2,  /**< German */
    SL_OS_LANGUAGE_FRENCH = 3,  /**< French */
    SL_OS_LANGUAGE_SPANISH = 4, /**< Spanish */
    SL_OS_LANGUAGE_ITALIAN = 5, /**< Italian */
    SL_OS_LANGUAGE_DUTCH = 6,   /**< Dutch */
    SL_OS_LANGUAGE_JAPANESE = 7 /**< Japanese */
} sl_os_language;

/** The console's sound output setting. */
typedef enum sl_os_sound_mode {
    SL_OS_SOUND_DEFAULT = 0, /**< stereo */
    SL_OS_SOUND_MONO = 1,    /**< mono */
    SL_OS_SOUND_STEREO = 2,  /**< stereo */
    SL_OS_SOUND_SURROUND = 3 /**< Wii only */
} sl_os_sound_mode;

/** An on/off setting whose zero value means the setting's documented default. */
typedef enum sl_os_toggle {
    SL_OS_TOGGLE_DEFAULT = 0, /**< the setting's documented default */
    SL_OS_TOGGLE_OFF = 1,     /**< off */
    SL_OS_TOGGLE_ON = 2       /**< on */
} sl_os_toggle;

/** The character encoding of the console's system font. */
typedef enum sl_os_font_encoding {
    SL_OS_FONT_DEFAULT = 0,  /**< ANSI */
    SL_OS_FONT_ANSI = 1,     /**< ANSI */
    SL_OS_FONT_SHIFT_JIS = 2 /**< Shift JIS */
} sl_os_font_encoding;

/** The console's battery-backed settings that games read at boot. A port loads them from its settings store before
    the game boots and saves them when they change. Zero fields mean their defaults. */
typedef struct sl_os_settings {
    uint32_t struct_size SL_SIZE_INIT(sl_os_settings); /**< in C: SL_SIZE(sl_os_settings) */
    sl_os_language language;                           /**< also picks the language of a PAL disc */
    sl_os_sound_mode sound_mode;                       /**< default stereo */
    sl_os_toggle progressive_scan;                     /**< default off */
    sl_os_toggle component_cable;      /**< default on: games check it before offering progressive scan */
    sl_os_toggle pal60;                /**< EuRGB60; default off */
    sl_os_font_encoding font_encoding; /**< follows the disc's region; default ANSI */
    int64_t clock_offset_ticks;        /**< added to the time base; set by sl_os_set_ticks */
} sl_os_settings;

/** Copies the settings with every default resolved, so no field is zero except clock_offset_ticks. Works before
    sl_os_start. SL_ERROR_INVALID_ARGUMENT for a NULL `out` or one whose struct_size is not set. Any thread. */
SL_API sl_result sl_os_settings_get(sl_os_settings* out);
/** Replaces the settings. Kept across sl_os_stop and sl_os_start. A new clock_offset_ticks moves sl_os_get_ticks at
    once. Returns SL_OK, or SL_ERROR_INVALID_ARGUMENT when `settings` is NULL or an enum field is out of range. Any
    thread. */
SL_API sl_result sl_os_settings_set(const sl_os_settings* settings);

/** Registers the system settings as library settings (settings.h), so the settings file keeps them and the overlay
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
    Returns SL_OK; SL_ERROR_ALREADY_INITIALIZED when bound; SL_ERROR_NOT_INITIALIZED before sl_init; or the error
    sl_settings_register or sl_settings_add_watch returns. Main thread. */
SL_API sl_result sl_os_settings_bind(void);

/* ---- Reset ----------------------------------------------------------------------------------------------- */

/** The most memory a hot reset keeps for the next boot. */
#define SL_OS_RESET_REGION_MAX (64u * 1024u)

/** Describes a hot reset for sl_os_reset. */
typedef struct sl_os_reset_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_os_reset_desc); /**< in C: SL_SIZE(sl_os_reset_desc) */
    uint32_t code;                                       /**< the game's reset code, read back at the next boot */
    const void* region; /**< memory a hot reset keeps, such as a game's reset buffer; NULL when region_size is 0 */
    size_t region_size; /**< at most SL_OS_RESET_REGION_MAX */
} sl_os_reset_desc;

/** Re-launches the process with the reset code and region. The default handler re-executes the program where the
    platform allows, which is Linux; a port that cannot, or that returns to its title screen instead, installs its
    own. Returns only on failure: SL_ERROR_INVALID_ARGUMENT when `desc` is NULL, region_size is over
    SL_OS_RESET_REGION_MAX, or region is NULL with a nonzero size; SL_ERROR_UNSUPPORTED when no handler can
    re-launch; SL_ERROR_OUT_OF_MEMORY when the state cannot be allocated; the handler's error; or SL_ERROR_IO when
    the handler returns SL_OK or the default handler fails. A run no player drives ends at its reset instead, with
    status 0 once the reset is logged and before any handler runs: one a device script drives
    (sonar/dev/input_script.h), one a replay drives (sl_input_replay_is_active), and a headless one, its runtime on
    virtual time that no host clock paces (sl_runtime_desc.deterministic without paced). Launched again with the same
    arguments, such a run would play the same input from its first tick and come to the same reset, without end.
    Either way a setting changed and still settling under sl_settings_autosave is written first, and so is the log
    file's every line. Game thread. */
SL_API sl_result sl_os_reset(const sl_os_reset_desc* desc);

/** Performs a reset. `state` is the serialized code and region for sl_os_reset_state_parse in the new process,
    `state_size` bytes, valid during the call. A handler that returns has failed: sl_os_reset returns its result, or
    SL_ERROR_IO in place of SL_OK. */
typedef sl_result (*sl_os_reset_fn)(void* user, const void* state, size_t state_size);
/** Installs the reset handler, with `user` passed to it; NULL restores the default. Any thread. */
SL_API void sl_os_set_reset_handler(sl_os_reset_fn fn, void* user);

/** The reset the process booted from: nonzero when there was one, filling *code and copying up to `capacity` bytes
    of the region into `region`, with the region's full size in *region_size. Each pointer may be NULL. Returns 0,
    with *code and *region_size 0, after a cold boot; a damaged reset state logs a warning and counts as one. Any
    thread. */
SL_API int sl_os_boot_reset(uint32_t* code, void* region, size_t capacity, size_t* region_size);

/** Reads serialized reset state that a handler carried to the new process itself, so sl_os_boot_reset reports it.
    Returns SL_OK, or SL_ERROR_INVALID_ARGUMENT when `state` is NULL or is not reset state as sl_os_reset writes it,
    leaving the boot reset as it was. Any thread. */
SL_API sl_result sl_os_reset_state_parse(const void* state, size_t state_size);

SL_EXTERN_C_END

#endif
