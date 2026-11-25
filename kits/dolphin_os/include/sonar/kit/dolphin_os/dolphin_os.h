// SPDX-License-Identifier: GPL-3.0-or-later
/* The Dolphin SDK's OS objects on core os: the message queues, threads, mutexes, conditions, alarms, interrupt state,
   time base, settings, reset and main memory of the GameCube SDK's OS library, which a port's glue defines
   OSInitMessageQueue, OSSendMessage and the rest on. Game code and the middleware built on the SDK, such as Animal
   Crossing's libultra and JSystem's JKRThread, keep calling the SDK's names; the objects they pass are bound to core os
   handles here.

   Each SDK object is the game's own struct, at the game's address. The kit declares its layout on the host
   (sl_dolphin_os_message_queue for OSMessageQueue), and a port checks that its SDK headers declare the same, field
   for field, so the glue passes the game's pointer straight through. Threads are the exception (Threads, below).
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

/* Forgets every binding without touching core os, for a port that stops core os, which destroys the objects
   (sl_os_stop), and starts it again. Any thread that is not a game thread, while no game thread runs. */
SL_API void sl_dolphin_os_reset(void);

/* ---- Message queues -------------------------------------------------------------------------------------- */

/* OS_MESSAGE_NOBLOCK and OS_MESSAGE_BLOCK. */
#define SL_DOLPHIN_OS_MESSAGE_NOBLOCK 0
#define SL_DOLPHIN_OS_MESSAGE_BLOCK 1

/* OSThreadQueue. The SDK linked the threads waiting on a queue here; core os keeps its own wait lists, so the kit
   leaves both NULL. */
typedef struct sl_dolphin_os_thread_queue {
    void* head;
    void* tail;
} sl_dolphin_os_thread_queue;

/* OSMessageQueue. msg_array holds the messages, and core os keeps them there, in the SDK's order: the oldest at
   first_index, and the rest after it, wrapping at msg_count. used_count is the number waiting. */
typedef struct sl_dolphin_os_message_queue {
    sl_dolphin_os_thread_queue queue_send;
    sl_dolphin_os_thread_queue queue_receive;
    void** msg_array;
    int32_t msg_count;
    int32_t first_index;
    int32_t used_count;
} sl_dolphin_os_message_queue;

/* OSInitMessageQueue: binds `queue` to a new core queue of `count` messages kept in `messages`, replacing any
   binding at its address. A count below 1 leaves the queue unbound, so every call on it fails. Game thread, or any
   thread before the game's threads run. */
SL_API void sl_dolphin_os_queue_init(sl_dolphin_os_message_queue* queue, void** messages, int32_t count);

/* OSSendMessage and OSJamMessage: nonzero when the message went in. `flags` is SL_DOLPHIN_OS_MESSAGE_BLOCK or
   SL_DOLPHIN_OS_MESSAGE_NOBLOCK. Zero for a queue that is not bound. */
SL_API int sl_dolphin_os_queue_send(sl_dolphin_os_message_queue* queue, void* message, int32_t flags);
SL_API int sl_dolphin_os_queue_jam(sl_dolphin_os_message_queue* queue, void* message, int32_t flags);

/* OSReceiveMessage: nonzero when a message came out, stored in *message when it is not NULL. */
SL_API int sl_dolphin_os_queue_receive(sl_dolphin_os_message_queue* queue, void** message, int32_t flags);

/* Destroys the binding at the queue's address, for a port whose game frees a queue's memory for good. Threads
   blocked on it wake, and their calls fail. Any thread. */
SL_API void sl_dolphin_os_queue_release(sl_dolphin_os_message_queue* queue);

/* The core queue a game queue is bound to, or the zero handle. Any thread. */
SL_API sl_os_queue sl_dolphin_os_queue_handle(const sl_dolphin_os_message_queue* queue);

/* ---- Threads -------------------------------------------------------------------------------------------- */

/* The SDK's priorities: 0 is the most urgent, 31 the least. Core os runs SDK priority p at -p. */
#define SL_DOLPHIN_OS_PRIORITY_MIN 0
#define SL_DOLPHIN_OS_PRIORITY_MAX 31

/* OS_THREAD_STATE_*: what sl_dolphin_os_thread_state returns, for the glue to keep in OSThread.state. 0 is a thread
   that is not bound: never created, or joined or cancelled since. */
#define SL_DOLPHIN_OS_THREAD_READY 1
#define SL_DOLPHIN_OS_THREAD_RUNNING 2
#define SL_DOLPHIN_OS_THREAD_WAITING 4
#define SL_DOLPHIN_OS_THREAD_MORIBUND 8

/* A thread's entry point; returning from it is OSExitThread with the value. */
typedef void* (*sl_dolphin_os_thread_fn)(void* param);

/* Threads are the game's OSThread structs, which the kit does not read or write: their register context is the
   console's, and its size the game's. The kit keeps each thread's state with its binding, and the glue copies what
   game code reads into the struct (sl_dolphin_os_thread_state). */

/* Binds `thread` to the calling game thread, which the port attached to core os, at SDK priority `priority`, as
   OSInit made the boot thread the SDK's default thread. Nonzero on success. Game thread. */
SL_API int sl_dolphin_os_thread_bind_current(void* thread, int32_t priority);

/* OSCreateThread: binds `thread` to a new core thread that runs fn(param), replacing a binding at its address that
   has ended. The thread starts suspended once, as the SDK created it, and runs at the first OSResumeThread. Its
   stack is core os's (sonar/os.h): the glue keeps the game's stack fields only for game code to read. Zero when the
   priority is out of range, or a thread bound at the address could still run. Game thread. */
SL_API int sl_dolphin_os_thread_create(void* thread, sl_dolphin_os_thread_fn fn, void* param, int32_t priority);

/* OSResumeThread and OSSuspendThread: return the previous suspend count. -1 for a thread that is not bound. Game
   thread or interrupt context. */
SL_API int32_t sl_dolphin_os_thread_resume(void* thread);
SL_API int32_t sl_dolphin_os_thread_suspend(void* thread);

/* OSGetCurrentThread: the bound thread holding the CPU token, or NULL. Game thread or interrupt context. */
SL_API void* sl_dolphin_os_thread_current(void);

/* OSExitThread: never returns on a created thread. Game thread. */
SL_API void sl_dolphin_os_thread_exit(void* value);

/* OSCancelThread: the thread never runs again, and threads joining it wake. A detached thread's binding ends here;
   another ends at its join. Cancelling the calling thread exits it. Game thread or interrupt context. */
SL_API void sl_dolphin_os_thread_cancel(void* thread);

/* OSJoinThread: waits for the thread to end and stores its exit value in *value when value is not NULL, then ends
   the binding. Zero for a detached thread or one that is not bound. Game thread. */
SL_API int sl_dolphin_os_thread_join(void* thread, void** value);

/* OSDetachThread: nobody will join the thread, so its binding ends when it does. Game thread. */
SL_API void sl_dolphin_os_thread_detach(void* thread);

/* OSIsThreadTerminated: nonzero for a thread that has ended or is not bound. Game thread or interrupt context. */
SL_API int sl_dolphin_os_thread_is_terminated(void* thread);

/* The thread's SL_DOLPHIN_OS_THREAD_* state, or 0. Game thread or interrupt context. */
SL_API int32_t sl_dolphin_os_thread_state(void* thread);

/* OSGetThreadPriority and OSSetThreadPriority, on the SDK's scale: the base priority, -1 for a thread that is not
   bound; and nonzero when set, zero for a priority out of range. Game thread or interrupt context. */
SL_API int32_t sl_dolphin_os_thread_priority(void* thread);
SL_API int sl_dolphin_os_thread_set_priority(void* thread, int32_t priority);

/* OSYieldThread. Game thread. */
SL_API void sl_dolphin_os_thread_yield(void);

/* OSCheckActiveThreads: the bound threads, which the SDK kept on its active list: those not joined yet, less the
   detached ones that have ended. Game thread or interrupt context. */
SL_API int32_t sl_dolphin_os_thread_count(void);

/* OSSleepThread and OSWakeupThread: waits until a wakeup on `queue`, and wakes every thread waiting on it. A queue
   binds at its first sleep, so a zeroed one works, as on the console. Sleep: game thread. Wakeup: game thread or
   interrupt context. */
SL_API void sl_dolphin_os_thread_sleep(sl_dolphin_os_thread_queue* queue);
SL_API void sl_dolphin_os_thread_wakeup(sl_dolphin_os_thread_queue* queue);

/* ---- Mutexes and conditions ------------------------------------------------------------------------------ */

/* OSMutex. thread is the owning OSThread and count its lock count, as the SDK kept them; link stays NULL. */
typedef struct sl_dolphin_os_mutex {
    sl_dolphin_os_thread_queue queue;
    void* thread;
    int32_t count;
    struct {
        void* next;
        void* prev;
    } link;
} sl_dolphin_os_mutex;

/* OSCond. */
typedef struct sl_dolphin_os_cond {
    sl_dolphin_os_thread_queue queue;
} sl_dolphin_os_cond;

/* OSInitMutex and OSInitCond: bind the object anew, replacing any binding at its address. An object that was never
   initialized binds at its first use, so a zeroed one works, as on the console. Game thread. */
SL_API void sl_dolphin_os_mutex_init(sl_dolphin_os_mutex* mutex);
SL_API void sl_dolphin_os_cond_init(sl_dolphin_os_cond* cond);

/* OSLockMutex, OSUnlockMutex and OSTryLockMutex (nonzero when locked): recursive, with priority inheritance
   (sonar/os.h). Unlocking a mutex the caller does not own does nothing. Game thread. */
SL_API void sl_dolphin_os_mutex_lock(sl_dolphin_os_mutex* mutex);
SL_API void sl_dolphin_os_mutex_unlock(sl_dolphin_os_mutex* mutex);
SL_API int sl_dolphin_os_mutex_try_lock(sl_dolphin_os_mutex* mutex);

/* OSWaitCond: releases the mutex however many times the caller locked it, waits for a signal and locks it again as
   many times. OSSignalCond wakes every waiter, as the SDK's does. Wait: game thread. Signal: game thread or
   interrupt context. */
SL_API void sl_dolphin_os_cond_wait(sl_dolphin_os_cond* cond, sl_dolphin_os_mutex* mutex);
SL_API void sl_dolphin_os_cond_signal(sl_dolphin_os_cond* cond);

/* ---- Alarms ---------------------------------------------------------------------------------------------- */

/* OSAlarmHandler, called in interrupt context with the alarm and, where the SDK passed the interrupted register
   context, NULL. */
typedef void (*sl_dolphin_os_alarm_handler)(void* alarm, void* context);

/* OSAlarm, with the fields the SDK kept: handler while the alarm is armed and NULL once a one-shot alarm fires or
   is cancelled, fire the time base value of the next occurrence, and period and start for a periodic alarm.
   prev and next stay NULL. */
typedef struct sl_dolphin_os_alarm {
    sl_dolphin_os_alarm_handler handler;
    int64_t fire;
    void* prev;
    void* next;
    int64_t period;
    int64_t start;
} sl_dolphin_os_alarm;

/* OSCreateAlarm: disarms the alarm and ends any binding at its address. An alarm binds when it is first set, so one
   that was never created works, as on the console. Game thread or interrupt context. */
SL_API void sl_dolphin_os_alarm_create(sl_dolphin_os_alarm* alarm);

/* OSSetAlarm (`ticks` from now), OSSetAbsAlarm (at time base value `time`) and OSSetPeriodicAlarm (at
   start + n * period for each n, the first occurrence the first one after now, as the SDK chose it), replacing any
   earlier setting. A period below 1 sets nothing. Game thread or interrupt context. */
SL_API void sl_dolphin_os_alarm_set(sl_dolphin_os_alarm* alarm, int64_t ticks, sl_dolphin_os_alarm_handler handler);
SL_API void sl_dolphin_os_alarm_set_abs(sl_dolphin_os_alarm* alarm, int64_t time, sl_dolphin_os_alarm_handler handler);
SL_API void sl_dolphin_os_alarm_set_periodic(sl_dolphin_os_alarm* alarm, int64_t start, int64_t period,
                                             sl_dolphin_os_alarm_handler handler);

/* OSCancelAlarm. Game thread or interrupt context. */
SL_API void sl_dolphin_os_alarm_cancel(sl_dolphin_os_alarm* alarm);

/* ---- Interrupts ------------------------------------------------------------------------------------------ */

/* OSDisableInterrupts and OSEnableInterrupts: return the previous state for sl_dolphin_os_restore_interrupts,
   nonzero when interrupts were enabled, as the SDK returned it. OSRestoreInterrupts restores it. Game thread or
   interrupt context. */
SL_API int sl_dolphin_os_disable_interrupts(void);
SL_API int sl_dolphin_os_enable_interrupts(void);
SL_API int sl_dolphin_os_restore_interrupts(int enabled);

/* ---- Time base ------------------------------------------------------------------------------------------- */

/* OSGetTime: the time base (sl_os_get_ticks). OSGetTick: its low 32 bits. Game thread or interrupt context. */
SL_API int64_t sl_dolphin_os_get_time(void);
SL_API uint32_t sl_dolphin_os_get_tick(void);

/* The bus clock the SDK's OS_BUS_CLOCK read from low memory: four times the time base. Any thread. */
SL_API uint32_t sl_dolphin_os_bus_clock(void);

/* ---- Main memory ----------------------------------------------------------------------------------------- */

/* The console's low memory, which the SDK and the apploader kept their globals in: physical 0 to 0x3100. */
#define SL_DOLPHIN_OS_LOW_MEMORY_SIZE 0x3100u
/* Where low memory held the main memory's size. */
#define SL_DOLPHIN_OS_LOW_MEMORY_SIZE_FIELD 0x28u

/* The console's main memory as one arena (sonar/mem.h) whose first byte stands for physical address 0, so the SDK's
   physical addresses are offsets into it. Low memory comes first, zeroed except for the fields game code reads, which
   the kit writes in host byte order: the memory's size at SL_DOLPHIN_OS_LOW_MEMORY_SIZE_FIELD. The rest is the arena
   the game's heaps are carved from, and the arena's bounds start as the memory past low memory, as the console's boot
   left them. `size` is already scaled for 64-bit structures, a multiple of 32 above SL_DOLPHIN_OS_LOW_MEMORY_SIZE.
   `options` may be NULL; its guard and fill apply, and the kit sets its size, kind and name.
   SL_ERROR_ALREADY_INITIALIZED while one exists. Any thread, before game code runs. */
SL_API sl_result sl_dolphin_os_memory_create(uint32_t size, const sl_mem_arena_desc* options);
/* Frees the memory, after game code is done with it. Any thread. */
SL_API void sl_dolphin_os_memory_destroy(void);
/* Physical address 0 and the memory's size, or NULL and 0 with none. Any thread. */
SL_API void* sl_dolphin_os_memory_base(void);
SL_API uint32_t sl_dolphin_os_memory_size(void);
SL_API sl_mem_arena sl_dolphin_os_memory_arena(void);

/* OSGetArenaLo, OSGetArenaHi, OSSetArenaLo and OSSetArenaHi: the bounds of the memory not yet given to a heap. Any
   thread. */
SL_API void* sl_dolphin_os_arena_lo(void);
SL_API void* sl_dolphin_os_arena_hi(void);
SL_API void sl_dolphin_os_set_arena_lo(void* lo);
SL_API void sl_dolphin_os_set_arena_hi(void* hi);

/* ---- System settings ------------------------------------------------------------------------------------- */

/* OS_SOUND_MODE_MONO and OS_SOUND_MODE_STEREO. */
#define SL_DOLPHIN_OS_SOUND_MONO 0u
#define SL_DOLPHIN_OS_SOUND_STEREO 1u
/* OS_FONT_ENCODE_ANSI and OS_FONT_ENCODE_SJIS. */
#define SL_DOLPHIN_OS_FONT_ANSI 0u
#define SL_DOLPHIN_OS_FONT_SJIS 1u

/* OSGetSoundMode and OSSetSoundMode on sl_os_settings.sound_mode. Surround, which only the Wii has, reads as
   stereo, and setting takes the mode's low bit, as the SDK's flag did. Any thread. */
SL_API uint32_t sl_dolphin_os_sound_mode(void);
SL_API void sl_dolphin_os_set_sound_mode(uint32_t mode);
/* OSGetProgressiveMode and OSSetProgressiveMode on progressive_scan: 1 for on, setting from the low bit. Any
   thread. */
SL_API uint32_t sl_dolphin_os_progressive_mode(void);
SL_API void sl_dolphin_os_set_progressive_mode(uint32_t mode);
/* OSGetFontEncode from font_encoding. Any thread. */
SL_API uint16_t sl_dolphin_os_font_encode(void);

/* ---- Reset ----------------------------------------------------------------------------------------------- */

/* OSResetSystem's kinds. */
#define SL_DOLPHIN_OS_RESET_RESTART 0
#define SL_DOLPHIN_OS_RESET_HOTRESET 1
#define SL_DOLPHIN_OS_RESET_SHUTDOWN 2
/* OS_RESETCODE_RESTART: OSGetResetCode after a restart. */
#define SL_DOLPHIN_OS_RESETCODE_RESTART 0x80000000u

/* OSResetSystem on sl_os_reset. The next boot's OSGetResetCode reads as the console's did: the code's low 29 bits
   after a hot reset, which the SDK passed through a hardware register, and SL_DOLPHIN_OS_RESETCODE_RESTART after a
   restart, which reboots the disc. `region` is the memory the console kept for the next boot (sonar/os.h, Reset);
   it may be NULL. A shutdown, which the SDK returned from, fails with SL_ERROR_UNSUPPORTED and leaves it to the
   port. Returns only on failure. Game thread. */
SL_API sl_result sl_dolphin_os_reset_system(int32_t reset, uint32_t code, const void* region, size_t region_size);
/* OSGetResetCode: 0 for a power-on boot, else as above (sl_os_boot_reset). Any thread. */
SL_API uint32_t sl_dolphin_os_reset_code(void);

SL_EXTERN_C_END

#endif
