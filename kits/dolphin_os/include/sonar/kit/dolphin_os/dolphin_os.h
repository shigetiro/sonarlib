// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   The Dolphin SDK's OS objects on core os: the message queues, threads, mutexes, conditions, alarms, interrupt state,
   time base, settings, reset and main memory of the GameCube SDK's OS library, on which the Dolphin SDK kit
   (sonar/kit/dolphin_sdk) defines OSInitMessageQueue, OSSendMessage and the rest. Game code and the middleware built on
   the SDK, such as a libultra layer or JSystem's JKRThread, keep calling the SDK's names; the objects they pass are
   bound to core os handles here.

   Each SDK object is the game's own struct, at the game's address. The kit declares its layout on the host
   (sl_dolphin_os_message_queue for OSMessageQueue), and a port checks that its SDK headers declare the same, field
   for field, so the glue passes the game's pointer straight through. Threads are the exception: they are the game's
   OSThread structs, which the kit does not read or write, since their register context is the console's and their
   size the game's. The kit keeps each thread's state with its binding, and the glue copies what game code reads into
   the struct (sl_dolphin_os_thread_state).
   The kit binds each object to a core handle, keyed by its address: initializing an object binds it, and
   initializing again at the same address replaces the binding, as the SDK reinitializes an object in place.
   Initializing an object writes all of its bytes, the padding the host's layout adds among them, so none keeps what
   the memory held before, as none did on the console. The fields game code reads are kept as the SDK kept them.

   Callers are as in sonar/os.h: an SDK function that core os lets only game threads call is the same here, and the
   non-blocking forms are also for interrupt context. */
#ifndef SONAR_KIT_DOLPHIN_OS_DOLPHIN_OS_H
#define SONAR_KIT_DOLPHIN_OS_DOLPHIN_OS_H

#include <sonar/mem.h>
#include <sonar/os.h>

SL_EXTERN_C_BEGIN

/** Forgets every binding without touching core os, for a port that stops core os, which destroys the objects
    (sl_os_stop), and starts it again. Any thread that is not a game thread, while no game thread runs. */
SL_API void sl_dolphin_os_reset(void);

/* ---- Message queues -------------------------------------------------------------------------------------- */

/** @name Message flags: the SDK's OS_MESSAGE_NOBLOCK and OS_MESSAGE_BLOCK */
/** @{ */
#define SL_DOLPHIN_OS_MESSAGE_NOBLOCK 0 /**< fail at once on a full or empty queue */
#define SL_DOLPHIN_OS_MESSAGE_BLOCK 1   /**< wait for room or for a message */
/** @} */

/** OSThreadQueue. The SDK linked the threads waiting on a queue here; core os keeps its own wait lists, so the kit
    leaves both NULL. */
typedef struct sl_dolphin_os_thread_queue {
    void* head; /**< the SDK's first waiting thread */
    void* tail; /**< the SDK's last waiting thread */
} sl_dolphin_os_thread_queue;

/** OSMessageQueue. msg_array holds the messages, and core os keeps them there, in the SDK's order: the oldest at
    first_index, and the rest after it, wrapping at msg_count. used_count is the number waiting. */
typedef struct sl_dolphin_os_message_queue {
    sl_dolphin_os_thread_queue queue_send;    /**< the SDK's threads waiting for room; left NULL */
    sl_dolphin_os_thread_queue queue_receive; /**< the SDK's threads waiting for a message; left NULL */
    void** msg_array;                         /**< the messages, as sl_dolphin_os_queue_init was given them */
    int32_t msg_count;                        /**< the room in msg_array, as sl_dolphin_os_queue_init was given it */
    int32_t first_index;                      /**< the oldest message's index in msg_array */
    int32_t used_count;                       /**< the messages waiting */
} sl_dolphin_os_message_queue;

/** OSInitMessageQueue: binds `queue` to a new core queue of `count` messages kept in `messages`, replacing any
    binding at its address. A count below 1 or NULL messages leaves the queue unbound, as does core os making no
    queue, so every call on it fails. Game thread, or any thread before the game's threads run. */
SL_API void sl_dolphin_os_queue_init(sl_dolphin_os_message_queue* queue, void** messages, int32_t count);

/** OSSendMessage: appends the message; nonzero when it went in. `flags` is SL_DOLPHIN_OS_MESSAGE_BLOCK to wait for
    room; any other value does not wait. Zero for a queue that is not bound, a full queue without waiting, or a queue
    released while the caller waited. Game thread; without waiting also interrupt context. */
SL_API int sl_dolphin_os_queue_send(sl_dolphin_os_message_queue* queue, void* message, int32_t flags);
/** OSJamMessage: puts the message at the front, so it is received next; otherwise as sl_dolphin_os_queue_send.
    Game thread; without waiting also interrupt context. */
SL_API int sl_dolphin_os_queue_jam(sl_dolphin_os_message_queue* queue, void* message, int32_t flags);

/** OSReceiveMessage: nonzero when a message came out, stored in *message when it is not NULL. `flags` is
    SL_DOLPHIN_OS_MESSAGE_BLOCK to wait for a message; any other value does not wait. Zero for a queue that is not
    bound, an empty queue without waiting, or a queue released while the caller waited. Game thread; without waiting
    also interrupt context. */
SL_API int sl_dolphin_os_queue_receive(sl_dolphin_os_message_queue* queue, void** message, int32_t flags);

/** Destroys the binding at the queue's address, for a port whose game frees a queue's memory for good. Threads
    blocked on it wake, and their calls fail. Any thread. */
SL_API void sl_dolphin_os_queue_release(sl_dolphin_os_message_queue* queue);

/** The core queue a game queue is bound to, or the zero handle. Any thread. */
SL_API sl_os_queue sl_dolphin_os_queue_handle(const sl_dolphin_os_message_queue* queue);

/* ---- Threads -------------------------------------------------------------------------------------------- */

/** @name The SDK's thread priorities, which core os runs at their negation */
/** @{ */
#define SL_DOLPHIN_OS_PRIORITY_MIN 0  /**< OS_PRIORITY_MIN: the most urgent */
#define SL_DOLPHIN_OS_PRIORITY_MAX 31 /**< OS_PRIORITY_MAX: the least urgent */
/** @} */

/** @name Thread states: the SDK's OS_THREAD_STATE_*, for the glue to keep in OSThread.state */
/** @{ */
#define SL_DOLPHIN_OS_THREAD_READY 1    /**< ready to run, or created and not yet resumed */
#define SL_DOLPHIN_OS_THREAD_RUNNING 2  /**< running */
#define SL_DOLPHIN_OS_THREAD_WAITING 4  /**< waiting, or in a blocking host call such as a disc read */
#define SL_DOLPHIN_OS_THREAD_MORIBUND 8 /**< ended, its binding not ended yet */
/** @} */

/** A thread's entry point; returning from it is OSExitThread with the value. */
typedef void* (*sl_dolphin_os_thread_fn)(void* param);

/* Threads are the game's OSThread structs, which the kit does not read or write: their register context is the
   console's, and its size the game's. The kit keeps each thread's state with its binding, and the glue copies what
   game code reads into the struct (sl_dolphin_os_thread_state). */

/** Binds `thread` to the calling game thread, which the port attached to core os, at SDK priority `priority`, as
    OSInit made the boot thread the SDK's default thread. Nonzero on success; binding the same thread again only
    sets its priority. Zero when the caller is not a game thread or is in interrupt context, for a priority out of
    range, when another thread that could still run is bound at the address, or when memory runs out. Game thread. */
SL_API int sl_dolphin_os_thread_bind_current(void* thread, int32_t priority);

/** OSCreateThread: binds `thread` to a new core thread that runs fn(param), replacing a binding at its address that
    has ended. The thread starts suspended once, as the SDK created it, and runs at the first OSResumeThread. Its
    stack is core os's (sonar/os.h): the glue keeps the game's stack fields only for game code to read. Zero for a
    NULL fn or a priority out of range, when a thread bound at the address could still run, or when core os makes no
    thread or memory runs out. Game thread. */
SL_API int sl_dolphin_os_thread_create(void* thread, sl_dolphin_os_thread_fn fn, void* param, int32_t priority);

/** OSResumeThread: subtracts one from a nonzero suspend count and returns the previous count; the thread runs once
    the count is 0. -1 for a thread that is not bound. Game thread or interrupt context. */
SL_API int32_t sl_dolphin_os_thread_resume(void* thread);
/** OSSuspendThread: adds one to the suspend count and returns the previous count; the thread does not run until the
    count is back to 0. -1 for a thread that is not bound. Game thread or interrupt context. */
SL_API int32_t sl_dolphin_os_thread_suspend(void* thread);

/** OSGetCurrentThread: the bound thread holding the CPU token, or NULL. Game thread or interrupt context. */
SL_API void* sl_dolphin_os_thread_current(void);

/** OSExitThread: ends the calling thread with `value` for its join, as sl_os_thread_exit does; never returns on a
    created thread. Game thread. */
SL_API void sl_dolphin_os_thread_exit(void* value);

/** OSCancelThread: the thread never runs again, and threads joining it wake. A detached thread's binding ends here;
    another ends at its join. Cancelling the calling thread exits it. Game thread or interrupt context. */
SL_API void sl_dolphin_os_thread_cancel(void* thread);

/** OSJoinThread: waits for the thread to end and stores its exit value in *value when value is not NULL, then ends
    the binding. Zero for a detached thread, one that is not bound, or the calling thread itself. Game thread. */
SL_API int sl_dolphin_os_thread_join(void* thread, void** value);

/** OSDetachThread: nobody will join the thread, so its binding ends when it does. Game thread. */
SL_API void sl_dolphin_os_thread_detach(void* thread);

/** OSIsThreadTerminated: nonzero for a thread that has ended or is not bound. Game thread or interrupt context. */
SL_API int sl_dolphin_os_thread_is_terminated(void* thread);

/** The thread's SL_DOLPHIN_OS_THREAD_* state, or 0 for a thread that is not bound: never created, joined, or
    detached and ended. Game thread or interrupt context. */
SL_API int32_t sl_dolphin_os_thread_state(void* thread);

/** OSGetThreadPriority: the thread's base priority on the SDK's scale, -1 for a thread that is not bound. Game
    thread or interrupt context. */
SL_API int32_t sl_dolphin_os_thread_priority(void* thread);
/** OSSetThreadPriority: sets the thread's base priority on the SDK's scale. Nonzero when set; zero for a thread
    that is not bound, a priority out of range, or a priority core os does not take. Game thread or interrupt
    context. */
SL_API int sl_dolphin_os_thread_set_priority(void* thread, int32_t priority);

/** OSYieldThread: lets a ready thread of equal or higher priority run first (sl_os_thread_yield). Game thread. */
SL_API void sl_dolphin_os_thread_yield(void);

/** OSCheckActiveThreads: the bound threads, which the SDK kept on its active list: those not joined yet, less the
    detached ones that have ended. Game thread or interrupt context. */
SL_API int32_t sl_dolphin_os_thread_count(void);

/** OSSleepThread: waits until a wakeup on `queue`. A queue binds at its first sleep, so a zeroed one works, as on
    the console; interrupts stay disabled from the call to the wait, so no wakeup comes between them. Game thread. */
SL_API void sl_dolphin_os_thread_sleep(sl_dolphin_os_thread_queue* queue);
/** OSWakeupThread: wakes every thread sleeping on `queue`; does nothing for a queue no thread has slept on. Game
    thread or interrupt context. */
SL_API void sl_dolphin_os_thread_wakeup(sl_dolphin_os_thread_queue* queue);

/* ---- Mutexes and conditions ------------------------------------------------------------------------------ */

/** OSMutex. thread is the owning OSThread and count its lock count, as the SDK kept them; link stays NULL. */
typedef struct sl_dolphin_os_mutex {
    sl_dolphin_os_thread_queue queue; /**< the SDK's threads waiting for the mutex; left NULL */
    void* thread;                     /**< the owning OSThread, NULL while free */
    int32_t count;                    /**< how many times the owner has locked it */
    struct {
        void* next; /**< the next mutex the owner holds, in the SDK */
        void* prev; /**< the previous mutex the owner holds, in the SDK */
    } link;         /**< the SDK's link in the owner's list of mutexes it holds; left NULL */
} sl_dolphin_os_mutex;

/** OSCond. */
typedef struct sl_dolphin_os_cond {
    sl_dolphin_os_thread_queue queue; /**< the SDK's threads waiting for a signal; left NULL */
} sl_dolphin_os_cond;

/** OSInitMutex: binds the mutex anew, replacing any binding at its address. A mutex that was never initialized
    binds at its first lock, so a zeroed one works, as on the console. Game thread. */
SL_API void sl_dolphin_os_mutex_init(sl_dolphin_os_mutex* mutex);
/** OSInitCond: binds the condition anew, replacing any binding at its address. A condition that was never
    initialized binds at its first wait, so a zeroed one works, as on the console. Game thread. */
SL_API void sl_dolphin_os_cond_init(sl_dolphin_os_cond* cond);

/** OSLockMutex: waits for the mutex and locks it, recursive, with priority inheritance (sonar/os.h). Game
    thread. */
SL_API void sl_dolphin_os_mutex_lock(sl_dolphin_os_mutex* mutex);
/** OSUnlockMutex: unlocks the mutex once, freeing it when its count reaches 0. Unlocking a mutex the caller does not
    own does nothing. Game thread. */
SL_API void sl_dolphin_os_mutex_unlock(sl_dolphin_os_mutex* mutex);
/** OSTryLockMutex: locks the mutex as sl_dolphin_os_mutex_lock does, but without waiting; nonzero when locked, zero
    when another thread holds it. Game thread. */
SL_API int sl_dolphin_os_mutex_try_lock(sl_dolphin_os_mutex* mutex);

/** OSWaitCond: releases the mutex however many times the caller locked it, waits for a signal and locks it again as
    many times. Returns at once when the caller does not hold the mutex. Game thread. */
SL_API void sl_dolphin_os_cond_wait(sl_dolphin_os_cond* cond, sl_dolphin_os_mutex* mutex);
/** OSSignalCond: wakes every thread waiting on the condition, as the SDK's does; does nothing for a condition that
    is not bound. Game thread or interrupt context. */
SL_API void sl_dolphin_os_cond_signal(sl_dolphin_os_cond* cond);

/* ---- Alarms ---------------------------------------------------------------------------------------------- */

/** OSAlarmHandler, called in interrupt context with the alarm and, where the SDK passed the interrupted register
    context, NULL. */
typedef void (*sl_dolphin_os_alarm_handler)(void* alarm, void* context);

/** OSAlarm, with the fields the SDK kept: handler while the alarm is armed and NULL once a one-shot alarm fires or
    is cancelled, fire the time base value of the next occurrence, and period and start for a periodic alarm.
    The kit never writes prev and next. */
typedef struct sl_dolphin_os_alarm {
    sl_dolphin_os_alarm_handler handler; /**< the handler while armed, else NULL */
    int64_t fire;                        /**< the next occurrence, a time base value */
    void* prev;                          /**< the SDK's link in its alarm list */
    void* next;                          /**< the SDK's link in its alarm list */
    int64_t period;                      /**< a periodic alarm's period in time base ticks; 0 for a one-shot alarm */
    int64_t start;                       /**< a periodic alarm's start, a time base value */
} sl_dolphin_os_alarm;

/** OSCreateAlarm: disarms the alarm and ends any binding at its address. An alarm binds when it is first set, so one
    that was never created works, as on the console. Game thread or interrupt context. */
SL_API void sl_dolphin_os_alarm_create(sl_dolphin_os_alarm* alarm);

/** OSSetAlarm: arms the alarm to fire once, `ticks` time base ticks from now, replacing any earlier setting. Game
    thread or interrupt context. */
SL_API void sl_dolphin_os_alarm_set(sl_dolphin_os_alarm* alarm, int64_t ticks, sl_dolphin_os_alarm_handler handler);
/** OSSetAbsAlarm: arms the alarm to fire once, at time base value `time`, replacing any earlier setting. Game thread
    or interrupt context. */
SL_API void sl_dolphin_os_alarm_set_abs(sl_dolphin_os_alarm* alarm, int64_t time, sl_dolphin_os_alarm_handler handler);
/** OSSetPeriodicAlarm: arms the alarm to fire at start + n * period for each n, the first occurrence the first one
    after now, as the SDK chose it, replacing any earlier setting. A period below 1 sets nothing. Game thread or
    interrupt context. */
SL_API void sl_dolphin_os_alarm_set_periodic(sl_dolphin_os_alarm* alarm, int64_t start, int64_t period,
                                             sl_dolphin_os_alarm_handler handler);

/** OSCancelAlarm: disarms the alarm and sets its handler to NULL. Game thread or interrupt context. */
SL_API void sl_dolphin_os_alarm_cancel(sl_dolphin_os_alarm* alarm);

/* ---- Interrupts ------------------------------------------------------------------------------------------ */

/** OSDisableInterrupts: keeps interrupt context out of the calling thread (sl_os_irq_disable) and returns the
    previous state for sl_dolphin_os_restore_interrupts, nonzero when interrupts were enabled, as the SDK returned
    it. Game thread or interrupt context. */
SL_API int sl_dolphin_os_disable_interrupts(void);
/** OSEnableInterrupts: lets interrupt context in again (sl_os_irq_enable) and returns the previous state, as
    sl_dolphin_os_disable_interrupts does. Game thread or interrupt context. */
SL_API int sl_dolphin_os_enable_interrupts(void);
/** OSRestoreInterrupts: restores a state the two calls above returned, nonzero for enabled, and returns the state
    it replaced. Game thread or interrupt context. */
SL_API int sl_dolphin_os_restore_interrupts(int enabled);

/* ---- Time base ------------------------------------------------------------------------------------------- */

/** OSGetTime: the time base (sl_os_get_ticks). Game thread or interrupt context. */
SL_API int64_t sl_dolphin_os_get_time(void);
/** OSGetTick: the time base's low 32 bits. Game thread or interrupt context. */
SL_API uint32_t sl_dolphin_os_get_tick(void);

/** The bus clock the SDK's OS_BUS_CLOCK read from low memory: four times the time base. Any thread. */
SL_API uint32_t sl_dolphin_os_bus_clock(void);

/* ---- Main memory ----------------------------------------------------------------------------------------- */

/** The console's low memory, which the SDK and the apploader kept their globals in: physical 0 to 0x3100. */
#define SL_DOLPHIN_OS_LOW_MEMORY_SIZE 0x3100u
/** Where low memory held the main memory's size. */
#define SL_DOLPHIN_OS_LOW_MEMORY_SIZE_FIELD 0x28u
/** The console's cached address of physical 0, the SDK's OS_BASE_CACHED. */
#define SL_DOLPHIN_OS_BASE_CACHED 0x80000000u

/** The console's main memory as one arena (sonar/mem.h) whose first byte stands for physical address 0, so the SDK's
    physical addresses are offsets into it. Low memory comes first, zeroed except for the fields game code reads, which
    the kit writes in host byte order: the memory's size at SL_DOLPHIN_OS_LOW_MEMORY_SIZE_FIELD. The rest is the arena
    the game's heaps are carved from, and the arena's bounds start as the memory past low memory, as the console's boot
    left them. `size` is already scaled for 64-bit structures, a multiple of 32 above SL_DOLPHIN_OS_LOW_MEMORY_SIZE.
    `options` may be NULL; its guard and fill apply, and the kit sets its size, kind, name and placement: on a 64-bit
    host physical 0 lies at a host address whose low 32 bits are SL_DOLPHIN_OS_BASE_CACHED, so a pointer into the
    memory cast to 32 bits is the console's address and game code that keeps one, as a key or mixed into a value, does
    the same on every run. A 32-bit host has no such address free; its memory comes from the allocator.
    SL_ERROR_INVALID_ARGUMENT for a size that is not a multiple of 32 above SL_DOLPHIN_OS_LOW_MEMORY_SIZE,
    SL_ERROR_ALREADY_INITIALIZED while one exists, SL_ERROR_OUT_OF_MEMORY when sl_mem_arena_create makes no arena.
    Any thread, before game code runs. */
SL_API sl_result sl_dolphin_os_memory_create(uint32_t size, const sl_mem_arena_desc* options);
/** Frees the memory, after game code is done with it, and puts the arena bounds back as they were before
    sl_dolphin_os_memory_create; does nothing with none. Any thread. */
SL_API void sl_dolphin_os_memory_destroy(void);
/** Physical address 0: the memory's first byte, or NULL with none. Any thread. */
SL_API void* sl_dolphin_os_memory_base(void);
/** The memory's size in bytes, or 0 with none. Any thread. */
SL_API uint32_t sl_dolphin_os_memory_size(void);
/** The arena (sonar/mem.h) that holds the memory, or the zero handle with none. Any thread. */
SL_API sl_mem_arena sl_dolphin_os_memory_arena(void);

/** OSGetArenaLo: the low bound of the memory not yet given to a heap; with no memory, all bits set, as the SDK's
    was before the boot set it. Any thread. */
SL_API void* sl_dolphin_os_arena_lo(void);
/** OSGetArenaHi: the high bound of the memory not yet given to a heap, past its last byte; NULL with no memory. Any
    thread. */
SL_API void* sl_dolphin_os_arena_hi(void);
/** OSSetArenaLo: sets the low bound, as given. Any thread. */
SL_API void sl_dolphin_os_set_arena_lo(void* lo);
/** OSSetArenaHi: sets the high bound, as given. Any thread. */
SL_API void sl_dolphin_os_set_arena_hi(void* hi);

/* ---- System settings ------------------------------------------------------------------------------------- */

/** @name Sound modes: the SDK's OS_SOUND_MODE_MONO and OS_SOUND_MODE_STEREO */
/** @{ */
#define SL_DOLPHIN_OS_SOUND_MONO 0u   /**< mono */
#define SL_DOLPHIN_OS_SOUND_STEREO 1u /**< stereo */
/** @} */
/** @name Font encodings: the SDK's OS_FONT_ENCODE_ANSI and OS_FONT_ENCODE_SJIS */
/** @{ */
#define SL_DOLPHIN_OS_FONT_ANSI 0u /**< ANSI, a console sold outside Japan */
#define SL_DOLPHIN_OS_FONT_SJIS 1u /**< Shift JIS, a Japanese console */
/** @} */

/** OSGetSoundMode from sl_os_settings.sound_mode: SL_DOLPHIN_OS_SOUND_MONO for mono, else
    SL_DOLPHIN_OS_SOUND_STEREO, so surround, which only the Wii has, reads as stereo. Any thread. */
SL_API uint32_t sl_dolphin_os_sound_mode(void);
/** OSSetSoundMode on sl_os_settings.sound_mode: takes the mode's low bit, as the SDK's flag did, 0 for mono and 1
    for stereo. Any thread. */
SL_API void sl_dolphin_os_set_sound_mode(uint32_t mode);
/** OSGetProgressiveMode from sl_os_settings.progressive_scan: 1 for on, 0 for off. Any thread. */
SL_API uint32_t sl_dolphin_os_progressive_mode(void);
/** OSSetProgressiveMode on sl_os_settings.progressive_scan: on or off from the mode's low bit. Any thread. */
SL_API void sl_dolphin_os_set_progressive_mode(uint32_t mode);
/** OSGetFontEncode from sl_os_settings.font_encoding: SL_DOLPHIN_OS_FONT_SJIS for Shift JIS, else
    SL_DOLPHIN_OS_FONT_ANSI. Any thread. */
SL_API uint16_t sl_dolphin_os_font_encode(void);

/* ---- Reset ----------------------------------------------------------------------------------------------- */

/** @name OSResetSystem's kinds: the SDK's OS_RESET_* */
/** @{ */
#define SL_DOLPHIN_OS_RESET_RESTART 0  /**< reboot the disc */
#define SL_DOLPHIN_OS_RESET_HOTRESET 1 /**< reset, passing a code to the next boot */
#define SL_DOLPHIN_OS_RESET_SHUTDOWN 2 /**< the SDK's shutdown; sl_dolphin_os_reset_system refuses it */
/** @} */
/** OS_RESETCODE_RESTART: OSGetResetCode after a restart. */
#define SL_DOLPHIN_OS_RESETCODE_RESTART 0x80000000u

/** OSResetSystem on sl_os_reset. The next boot's OSGetResetCode reads as the console's did: the code's low 29 bits
    after a hot reset, which the SDK passed through a hardware register, and SL_DOLPHIN_OS_RESETCODE_RESTART after a
    restart, which reboots the disc. `region` is the memory the console kept for the next boot (sonar/os.h, Reset);
    it may be NULL. A shutdown, which the SDK returned from, fails with SL_ERROR_UNSUPPORTED and leaves it to the
    port, as does a kind the SDK does not have. Returns only on failure, otherwise with sl_os_reset's error:
    SL_ERROR_INVALID_ARGUMENT for a region over SL_OS_RESET_REGION_MAX, SL_ERROR_UNSUPPORTED when no reset handler
    can re-launch, SL_ERROR_OUT_OF_MEMORY when the reset state cannot be allocated, or the handler's error
    (SL_ERROR_IO when it returned SL_OK). Game thread. */
SL_API sl_result sl_dolphin_os_reset_system(int32_t reset, uint32_t code, const void* region, size_t region_size);
/** OSGetResetCode: 0 for a power-on boot, else as above (sl_os_boot_reset). Any thread. */
SL_API uint32_t sl_dolphin_os_reset_code(void);

SL_EXTERN_C_END

#endif
