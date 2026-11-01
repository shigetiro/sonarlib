/* The Dolphin SDK's OS objects on core os (decisions.md D41): the message queues, interrupt state and time base of
   the GameCube SDK's OS library, which a port's glue defines OSInitMessageQueue, OSSendMessage and the rest on.
   Game code and the middleware built on the SDK, such as Animal Crossing's libultra and JSystem's JKRThread, keep
   calling the SDK's names; the objects they pass are bound to core os handles here.

   Each SDK object is the game's own struct, at the game's address. The kit declares its layout on the host
   (sl_dolphin_os_message_queue for OSMessageQueue), and a port checks that its SDK headers declare the same, field
   for field, so the glue passes the game's pointer straight through. The kit binds each object to a core handle,
   keyed by its address: initializing an object binds it, and initializing again at the same address replaces the
   binding, as the SDK reinitializes an object in place. The fields game code reads are kept as the SDK kept them.

   Callers are as in sonar/os.h: an SDK function that core os lets only game threads call is the same here, and the
   non-blocking forms are also for interrupt context. */
#ifndef SONAR_DOLPHIN_OS_OS_H
#define SONAR_DOLPHIN_OS_OS_H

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

/* ---- Interrupts ------------------------------------------------------------------------------------------ */

/* OSDisableInterrupts and OSEnableInterrupts: return the previous state for sl_dolphin_os_restore_interrupts,
   nonzero when interrupts were enabled, as the SDK returned it. OSRestoreInterrupts restores it. Game thread or
   interrupt context. */
SL_API int sl_dolphin_os_disable_interrupts(void);
SL_API int sl_dolphin_os_enable_interrupts(void);
SL_API int sl_dolphin_os_restore_interrupts(int enabled);

/* ---- Time base ------------------------------------------------------------------------------------------- */

/* OSGetTime: the time base (sl_os_ticks). OSGetTick: its low 32 bits. Game thread or interrupt context. */
SL_API int64_t sl_dolphin_os_get_time(void);
SL_API uint32_t sl_dolphin_os_get_tick(void);

/* The bus clock the SDK's OS_BUS_CLOCK read from low memory: four times the time base. Any thread. */
SL_API uint32_t sl_dolphin_os_bus_clock(void);

SL_EXTERN_C_END

#endif
