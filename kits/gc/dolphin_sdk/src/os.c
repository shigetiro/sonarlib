// SPDX-License-Identifier: GPL-3.0-or-later
/* The SDK library os, under its own names, on kits/dolphin_os. OSInit creates main memory through the kit at the desc's
   size, which sets the arena past low memory, and binds the calling game thread as the SDK's default thread at the main
   priority. Message queues, mutexes, alarms, thread queues and interrupts are the kit's, on the game's own structures,
   whose layouts are the kit's. Threads are the kit's too, and the glue keeps in the game's OSThread the fields game
   code reads. The time base is the kit's, the bus clock over four, and the SDK's clocks and memory sizes in low
   memory are defined here under their names. The caches and the locked cache have nothing to do on the host. Contexts
   hold no registers: the glue keeps the last one set per thread, and a thread's own is the first field of its OSThread.
   The sound and progressive modes are the kit's, on core os's settings. OSResetSystem runs the reset functions in their
   priority order, as the SDK did, then the kit's reset, or ends the program when the game forces the console's menu,
   which a host does not have; the reset button reads released. A game's start of another program of its disc
   restarts through it (sl_dolphin_sdk_start_program). OSLink links no module and returns FALSE. OSReport writes
   whole lines to the log, and OSPanic logs and stops the program. */
#include "internal.h"

#include <sonar/log.h>
#include <sonar/settings.h>

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* BOOL OSDisableInterrupts(void) */
int OSDisableInterrupts(void);
/* BOOL OSEnableInterrupts(void) */
int OSEnableInterrupts(void);
/* BOOL OSRestoreInterrupts(BOOL level) */
int OSRestoreInterrupts(int level);

/* void DCFlushRange(void* addr, u32 nBytes), and the same for the others */
void DCFlushRange(void* addr, uint32_t size);
void DCFlushRangeNoSync(void* addr, uint32_t size);
void DCInvalidateRange(void* addr, uint32_t size);
void DCStoreRange(void* addr, uint32_t size);
void DCStoreRangeNoSync(void* addr, uint32_t size);
void ICInvalidateRange(void* addr, uint32_t size);
void DCZeroRange(void* addr, uint32_t size);
/* void LCEnable(void), void LCDisable(void), u32 LCStoreData(...), void LCQueueWait(u32) */
void LCEnable(void);
void LCDisable(void);
uint32_t LCStoreData(void* dest_addr, void* src_addr, uint32_t n_bytes);
void LCQueueWait(uint32_t len);

/* u32 __OSPhysicalMemSize, __OSSimulatedMemSize, __OSBusClock, __OSCoreClock: the SDK's globals in low memory */
extern uint32_t __OSPhysicalMemSize;
extern uint32_t __OSSimulatedMemSize;
extern uint32_t __OSBusClock;
extern uint32_t __OSCoreClock;
extern uint32_t __OSFpscrEnableBits;

/* OSTick OSGetTick(void) */
uint32_t OSGetTick(void);
/* OSTime OSGetTime(void) */
int64_t OSGetTime(void);
/* void OSTicksToCalendarTime(OSTime ticks, OSCalendarTime* td) */
void OSTicksToCalendarTime(int64_t ticks, sl_dolphin_sdk_calendar_time* td);

/* void OSReport(const char* fmt, ...) */
void OSReport(const char* format, ...);
/* void OSPanic(const char* file, int line, const char* message, ...) */
void OSPanic(const char* file, int line, const char* format, ...);

/* void OSInitMessageQueue(OSMessageQueue* queue, OSMessage* msgArray, int msgCount) */
void OSInitMessageQueue(sl_dolphin_os_message_queue* queue, void** messages, int count);
/* BOOL OSSendMessage(OSMessageQueue* queue, OSMessage msg, int flags) */
int OSSendMessage(sl_dolphin_os_message_queue* queue, void* message, int flags);
/* BOOL OSJamMessage(OSMessageQueue* queue, OSMessage msg, int flags) */
int OSJamMessage(sl_dolphin_os_message_queue* queue, void* message, int flags);
/* BOOL OSReceiveMessage(OSMessageQueue* queue, OSMessage* msgPtr, int flags) */
int OSReceiveMessage(sl_dolphin_os_message_queue* queue, void** message, int flags);

/* void OSClearContext(OSContext* context) */
void OSClearContext(sl_dolphin_sdk_context* context);
/* void OSSetCurrentContext(OSContext* context) */
void OSSetCurrentContext(sl_dolphin_sdk_context* context);
/* OSContext* OSGetCurrentContext(void) */
sl_dolphin_sdk_context* OSGetCurrentContext(void);

/* BOOL OSCreateThread(OSThread* thread, void* (*func)(void*), void* param, void* stack, u32 stackSize,
                       OSPriority priority, u16 attr) */
int OSCreateThread(sl_dolphin_sdk_thread* thread, void* (*func)(void*), void* param, void* stack, uint32_t stack_size,
                   int32_t priority, uint16_t attr);
/* s32 OSResumeThread(OSThread* thread) */
int32_t OSResumeThread(sl_dolphin_sdk_thread* thread);
/* s32 OSSuspendThread(OSThread* thread) */
int32_t OSSuspendThread(sl_dolphin_sdk_thread* thread);
/* void OSCancelThread(OSThread* thread) */
void OSCancelThread(sl_dolphin_sdk_thread* thread);
/* void OSSleepThread(OSThreadQueue* queue) */
void OSSleepThread(sl_dolphin_os_thread_queue* queue);
/* void OSWakeupThread(OSThreadQueue* queue) */
void OSWakeupThread(sl_dolphin_os_thread_queue* queue);
/* void OSYieldThread(void) */
void OSYieldThread(void);
/* OSThread* OSGetCurrentThread(void) */
sl_dolphin_sdk_thread* OSGetCurrentThread(void);
/* BOOL OSSetThreadPriority(OSThread* thread, OSPriority priority) */
int OSSetThreadPriority(sl_dolphin_sdk_thread* thread, int32_t priority);
/* OSPriority OSGetThreadPriority(OSThread* thread) */
int32_t OSGetThreadPriority(sl_dolphin_sdk_thread* thread);
/* BOOL OSIsThreadSuspended(OSThread* thread) */
int OSIsThreadSuspended(sl_dolphin_sdk_thread* thread);
/* BOOL OSIsThreadTerminated(OSThread* thread) */
int OSIsThreadTerminated(sl_dolphin_sdk_thread* thread);
/* void OSInitThreadQueue(OSThreadQueue* queue) */
void OSInitThreadQueue(sl_dolphin_os_thread_queue* queue);
/* s32 OSDisableScheduler(void) */
int32_t OSDisableScheduler(void);
/* s32 OSEnableScheduler(void) */
int32_t OSEnableScheduler(void);
/* void __OSReschedule(void) */
void __OSReschedule(void);

/* void OSInitMutex(OSMutex* mutex) */
void OSInitMutex(sl_dolphin_os_mutex* mutex);
/* void OSLockMutex(OSMutex* mutex) */
void OSLockMutex(sl_dolphin_os_mutex* mutex);
/* void OSUnlockMutex(OSMutex* mutex) */
void OSUnlockMutex(sl_dolphin_os_mutex* mutex);
/* BOOL OSTryLockMutex(OSMutex* mutex) */
int OSTryLockMutex(sl_dolphin_os_mutex* mutex);
/* void OSInitCond(OSCond* cond) */
void OSInitCond(sl_dolphin_os_cond* cond);
/* void OSWaitCond(OSCond* cond, OSMutex* mutex) */
void OSWaitCond(sl_dolphin_os_cond* cond, sl_dolphin_os_mutex* mutex);
/* void OSSignalCond(OSCond* cond) */
void OSSignalCond(sl_dolphin_os_cond* cond);

/* void OSCreateAlarm(OSAlarm* alarm) */
void OSCreateAlarm(sl_dolphin_os_alarm* alarm);
/* void OSSetAlarm(OSAlarm* alarm, OSTime tick, OSAlarmHandler handler) */
void OSSetAlarm(sl_dolphin_os_alarm* alarm, int64_t tick, sl_dolphin_os_alarm_handler handler);
/* void OSSetPeriodicAlarm(OSAlarm* alarm, OSTime start, OSTime period, OSAlarmHandler handler) */
void OSSetPeriodicAlarm(sl_dolphin_os_alarm* alarm, int64_t start, int64_t period, sl_dolphin_os_alarm_handler handler);
/* void OSCancelAlarm(OSAlarm* alarm) */
void OSCancelAlarm(sl_dolphin_os_alarm* alarm);

/* void OSDetachThread(OSThread* thread) */
void OSDetachThread(sl_dolphin_sdk_thread* thread);
/* s32 OSCheckActiveThreads(void) */
int32_t OSCheckActiveThreads(void);
/* void OSExitThread(void* val) */
void OSExitThread(void* val);
/* OSSwitchThreadCallback OSSetSwitchThreadCallback(OSSwitchThreadCallback callback) */
void* OSSetSwitchThreadCallback(void* callback);
/* void OSFillFPUContext(OSContext* context) */
void OSFillFPUContext(sl_dolphin_sdk_context* context);
/* u32 OSGetStackPointer(void) */
uint32_t OSGetStackPointer(void);
/* u32 OSGetConsoleType(void) */
uint32_t OSGetConsoleType(void);
/* u32 OSGetResetCode(void) */
uint32_t OSGetResetCode(void);
/* BOOL OSGetResetSwitchState(void) */
int OSGetResetSwitchState(void);
/* OSErrorHandler OSSetErrorHandler(OSError error, OSErrorHandler handler) */
void* OSSetErrorHandler(uint16_t error, void* handler);
/* void OSProtectRange(u32 chan, void* addr, u32 nBytes, u32 control) */
void OSProtectRange(uint32_t chan, void* addr, uint32_t n_bytes, uint32_t control);
/* void OSSetSaveRegion(void* start, void* end) */
void OSSetSaveRegion(void* start, void* end);
/* BOOL OSSetStringTable(const void* stringTable) */
int OSSetStringTable(const void* string_table);
/* BOOL OSLinkFixed(OSModuleInfo* newModule, void* bss) */
int OSLinkFixed(void* module, void* bss);

/* void OSInit(void) */
void OSInit(void);
/* void OSResetSystem(int reset, u32 resetCode, BOOL forceMenu) */
void OSResetSystem(int reset, uint32_t code, int force_menu);
/* void OSRegisterResetFunction(OSResetFunctionInfo* info) */
void OSRegisterResetFunction(sl_dolphin_sdk_reset_function_info* info);
/* BOOL OSGetResetButtonState(void) */
int OSGetResetButtonState(void);

/* void* OSGetArenaLo(void), void* OSGetArenaHi(void), void OSSetArenaLo(void*), void OSSetArenaHi(void*),
   void* OSAllocFromArenaLo(u32 size, u32 align) */
void* OSGetArenaLo(void);
void* OSGetArenaHi(void);
void OSSetArenaLo(void* lo);
void OSSetArenaHi(void* hi);
void* OSAllocFromArenaLo(uint32_t size, uint32_t align);

/* u32 OSGetSoundMode(void), void OSSetSoundMode(u32 mode) */
uint32_t OSGetSoundMode(void);
void OSSetSoundMode(uint32_t mode);
/* u32 OSGetProgressiveMode(void), void OSSetProgressiveMode(u32 on) */
uint32_t OSGetProgressiveMode(void);
void OSSetProgressiveMode(uint32_t on);

/* BOOL OSLink(OSModuleInfo* newModule, void* bss) */
int OSLink(void* module, void* bss);
/* BOOL OSUnlink(OSModuleInfo* module) */
int OSUnlink(void* module);

/* The SDK's main thread priority, which OSInit gave the default thread. */
#define OS_MAIN_PRIORITY 16
#define OS_THREAD_ATTR_DETACH 0x0001u
#define OS_THREAD_STACK_MAGIC 0xDEADBABEu
/* Threads that may have a context set apart from their own at once. */
#define CONTEXT_SLOTS 32
/* The longest line OSReport keeps before writing it. */
#define REPORT_LINE 256

typedef struct context_slot {
    void* thread;
    sl_dolphin_sdk_context* context;
} context_slot;

static struct {
    int initialized;
    int made_memory;
    sl_dolphin_sdk_thread boot_thread;
    int32_t scheduler_lock;
    sl_dolphin_sdk_reset_function_info* reset_head;
    sl_dolphin_sdk_reset_function_info* reset_tail;
    context_slot contexts[CONTEXT_SLOTS];
    char report[REPORT_LINE];
    size_t report_length;
    int logged_contexts_full;
    int logged_link;
    int logged_shutdown;
    void* switch_cb;
    void* error_handlers[17];
    const void* string_table;
    void* save_region_start;
    void* save_region_end;
} os;

/* ---- Interrupts */

int OSDisableInterrupts(void) { return sl_dolphin_os_disable_interrupts(); }
int OSEnableInterrupts(void) { return sl_dolphin_os_enable_interrupts(); }
int OSRestoreInterrupts(int level) { return sl_dolphin_os_restore_interrupts(level); }

/* ---- Caches: the host's memory is coherent, and the locked cache is never used as such. */

void DCFlushRange(void* addr, uint32_t size) {
    (void)addr;
    (void)size;
}
void DCFlushRangeNoSync(void* addr, uint32_t size) {
    (void)addr;
    (void)size;
}
void DCInvalidateRange(void* addr, uint32_t size) {
    (void)addr;
    (void)size;
}
void DCStoreRange(void* addr, uint32_t size) {
    (void)addr;
    (void)size;
}
void DCStoreRangeNoSync(void* addr, uint32_t size) {
    (void)addr;
    (void)size;
}
void ICInvalidateRange(void* addr, uint32_t size) {
    (void)addr;
    (void)size;
}
void DCZeroRange(void* addr, uint32_t size) {
    if (addr != NULL && size > 0)
        memset(addr, 0, size);
}
void LCEnable(void) {}
void LCDisable(void) {}
uint32_t LCStoreData(void* dest_addr, void* src_addr, uint32_t n_bytes) {
    if (dest_addr != NULL && src_addr != NULL && n_bytes > 0)
        memcpy(dest_addr, src_addr, n_bytes);
    return 0u;
}
void LCQueueWait(uint32_t len) { (void)len; }

/* ---- Low memory: the console's boot left these at fixed addresses (OS_BASE_CACHED | 0x28, 0xF0, 0xF8 and 0xFC),
   where the SDK's headers declare them. Game code reads them, and so do OS_BUS_CLOCK and the SDK's tick conversions.
   A host cannot place data at an address, so a port's headers declare them extern or weak, and these are the
   definitions the program links. They hold the console's values until OSInit, which sets the clocks from the time
   base, the bus clock four times it and the core clock three times the bus clock as on the console, and the
   memory sizes to the main memory's; a shutdown puts the console's values back. The threads, the TV mode and the
   device code the SDK also kept there are the kit's own, and are not defined here. */

#define CONSOLE_BUS_CLOCK 162000000u
#define CORE_CLOCK_RATIO 3u

uint32_t __OSPhysicalMemSize = SL_DSDK_MAIN_MEMORY_DEFAULT;
uint32_t __OSSimulatedMemSize = SL_DSDK_MAIN_MEMORY_DEFAULT;
uint32_t __OSBusClock = CONSOLE_BUS_CLOCK;
uint32_t __OSCoreClock = CONSOLE_BUS_CLOCK * CORE_CLOCK_RATIO;
uint32_t __OSFpscrEnableBits = 0u;

static void set_low_memory(uint32_t bus_clock, uint32_t memory_size) {
    __OSBusClock = bus_clock;
    __OSCoreClock = bus_clock * CORE_CLOCK_RATIO;
    __OSPhysicalMemSize = memory_size;
    __OSSimulatedMemSize = memory_size;
}

/* ---- Time base */

uint32_t OSGetTick(void) { return sl_dolphin_os_get_tick(); }
int64_t OSGetTime(void) { return sl_dolphin_os_get_time(); }

/* The SDK's calendar, in its arithmetic: days counted from 1 January of year 0, which BIAS puts the time base's
   zero, 1 January 2000, after. */
#define SECS_IN_DAY (24 * 60 * 60)
#define BIAS 0xB2575

static const int32_t year_days[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
static const int32_t leap_year_days[12] = {0, 31, 60, 91, 121, 152, 182, 213, 244, 274, 305, 335};

static int is_leap_year(int32_t year) { return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0; }

static int32_t leap_days(int32_t year) {
    if (year < 1)
        return 0;
    return (year + 3) / 4 - (year - 1) / 100 + (year - 1) / 400;
}

static void get_dates(int32_t days, sl_dolphin_sdk_calendar_time* td) {
    int32_t year;
    int32_t n;
    int32_t month;
    const int32_t* md;
    td->wday = (days + 6) % 7;
    for (year = days / 365; days < (n = year * 365 + leap_days(year)); year--) {}
    days -= n;
    td->year = year;
    td->yday = days;
    md = is_leap_year(year) ? leap_year_days : year_days;
    for (month = 12; days < md[--month];) {}
    td->mon = month;
    td->mday = days - md[month] + 1;
}

void OSTicksToCalendarTime(int64_t ticks, sl_dolphin_sdk_calendar_time* td) {
    const int64_t speed = (int64_t)(sl_dolphin_os_bus_clock() / 4u);
    int32_t days;
    int32_t secs;
    int64_t d = ticks % speed;
    if (d < 0)
        d += speed;
    td->usec = (int32_t)((d * 8 / (speed / 125000)) % 1000);
    td->msec = (int32_t)((d / (speed / 1000)) % 1000);
    ticks -= d;
    days = (int32_t)(ticks / speed / SECS_IN_DAY) + BIAS;
    secs = (int32_t)(ticks / speed % SECS_IN_DAY);
    if (secs < 0) {
        days -= 1;
        secs += SECS_IN_DAY;
    }
    get_dates(days, td);
    td->hour = secs / 60 / 60;
    td->min = secs / 60 % 60;
    td->sec = secs % 60;
}

/* ---- Reports */

static void report_flush(void) {
    if (os.report_length == 0)
        return;
    os.report[os.report_length] = '\0';
    SL_INFO("os", "%s", os.report);
    os.report_length = 0;
}

/* The SDK printed what it was given; the log takes whole lines, so a report without its newline waits for the
   rest of its line. */
void OSReport(const char* format, ...) {
    char text[1024];
    const char* p;
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    va_end(args);
    for (p = text; *p; ++p) {
        if (*p == '\n') {
            report_flush();
            continue;
        }
        if (os.report_length == REPORT_LINE - 1)
            report_flush();
        os.report[os.report_length++] = *p;
    }
}

void OSPanic(const char* file, int line, const char* format, ...) {
    char text[1024];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    va_end(args);
    report_flush();
    SL_ERROR("os", "OSPanic in %s:%d: %s", file ? file : "?", line, text);
    sl_log_flush();
    abort();
}

/* ---- Message queues */

void OSInitMessageQueue(sl_dolphin_os_message_queue* queue, void** messages, int count) {
    sl_dolphin_os_queue_init(queue, messages, count);
}

int OSSendMessage(sl_dolphin_os_message_queue* queue, void* message, int flags) {
    return sl_dolphin_os_queue_send(queue, message, flags);
}

int OSJamMessage(sl_dolphin_os_message_queue* queue, void* message, int flags) {
    return sl_dolphin_os_queue_jam(queue, message, flags);
}

int OSReceiveMessage(sl_dolphin_os_message_queue* queue, void** message, int flags) {
    return sl_dolphin_os_queue_receive(queue, message, flags);
}

/* ---- Contexts: an interrupt handler set a context of its own while it ran and set the interrupted one back.
   The glue keeps each thread's last set context apart from its own; interrupt context counts as the thread it
   interrupted, as on the console. */

static context_slot* context_slot_of(void* thread) {
    int i;
    for (i = 0; i < CONTEXT_SLOTS; ++i)
        if (os.contexts[i].context && os.contexts[i].thread == thread)
            return &os.contexts[i];
    return NULL;
}

void OSClearContext(sl_dolphin_sdk_context* context) {
    context->mode = 0;
    context->state = 0;
}

void OSSetCurrentContext(sl_dolphin_sdk_context* context) {
    void* thread = sl_dolphin_os_thread_current();
    context_slot* slot = context_slot_of(thread);
    int i;
    if (context == (sl_dolphin_sdk_context*)thread && thread) {
        if (slot)
            slot->context = NULL;
        return;
    }
    for (i = 0; !slot && i < CONTEXT_SLOTS; ++i)
        if (!os.contexts[i].context)
            slot = &os.contexts[i];
    if (!slot) {
        if (!os.logged_contexts_full) {
            os.logged_contexts_full = 1;
            SL_ERROR("os", "OSSetCurrentContext: more than %d threads have a context set; this one is not kept",
                     CONTEXT_SLOTS);
        }
        return;
    }
    slot->thread = thread;
    slot->context = context;
}

sl_dolphin_sdk_context* OSGetCurrentContext(void) {
    void* thread = sl_dolphin_os_thread_current();
    context_slot* slot = context_slot_of(thread);
    return slot ? slot->context : (sl_dolphin_sdk_context*)thread;
}

/* ---- Threads: the kit keeps each thread's state, and the glue copies into the game's OSThread what game code
   reads. */

static void sync_thread(sl_dolphin_sdk_thread* thread) {
    const int32_t priority = sl_dolphin_os_thread_priority(thread);
    thread->state = (uint16_t)sl_dolphin_os_thread_state(thread);
    if (priority >= 0)
        thread->priority = thread->base = priority;
}

/* The thread runs on a stack core os sizes for native code; the game's stack keeps the SDK's bounds and magic
   word for the code that reads them. */
int OSCreateThread(sl_dolphin_sdk_thread* thread, void* (*func)(void*), void* param, void* stack, uint32_t stack_size,
                   int32_t priority, uint16_t attr) {
    if (!sl_dolphin_os_thread_create(thread, func, param, priority))
        return 0;
    memset(thread, 0, sizeof *thread);
    thread->state = SL_DOLPHIN_OS_THREAD_READY;
    thread->attr = attr & OS_THREAD_ATTR_DETACH;
    thread->suspend = 1;
    thread->priority = thread->base = priority;
    thread->val = (void*)(intptr_t)-1;
    thread->stack_base = (uint8_t*)stack;
    if (stack && stack_size >= sizeof(uint32_t)) {
        const uint32_t magic = OS_THREAD_STACK_MAGIC;
        thread->stack_end = (uint32_t*)(void*)((uint8_t*)stack - stack_size);
        memcpy(thread->stack_end, &magic, sizeof magic);
    }
    if (thread->attr & OS_THREAD_ATTR_DETACH)
        sl_dolphin_os_thread_detach(thread);
    return 1;
}

int32_t OSResumeThread(sl_dolphin_sdk_thread* thread) {
    const int32_t previous = sl_dolphin_os_thread_resume(thread);
    if (previous >= 0)
        thread->suspend = previous > 0 ? previous - 1 : 0;
    sync_thread(thread);
    return previous;
}

int32_t OSSuspendThread(sl_dolphin_sdk_thread* thread) {
    const int32_t previous = sl_dolphin_os_thread_suspend(thread);
    if (previous >= 0)
        thread->suspend = previous + 1;
    sync_thread(thread);
    return previous;
}

void OSCancelThread(sl_dolphin_sdk_thread* thread) {
    sl_dolphin_os_thread_cancel(thread);
    sync_thread(thread);
}

void OSSleepThread(sl_dolphin_os_thread_queue* queue) { sl_dolphin_os_thread_sleep(queue); }
void OSWakeupThread(sl_dolphin_os_thread_queue* queue) { sl_dolphin_os_thread_wakeup(queue); }
void OSYieldThread(void) { sl_dolphin_os_thread_yield(); }

sl_dolphin_sdk_thread* OSGetCurrentThread(void) {
    sl_dolphin_sdk_thread* thread = sl_dolphin_os_thread_current();
    if (thread)
        sync_thread(thread);
    return thread;
}

int OSSetThreadPriority(sl_dolphin_sdk_thread* thread, int32_t priority) {
    const int set = sl_dolphin_os_thread_set_priority(thread, priority);
    sync_thread(thread);
    return set;
}

int32_t OSGetThreadPriority(sl_dolphin_sdk_thread* thread) {
    const int32_t priority = sl_dolphin_os_thread_priority(thread);
    return priority >= 0 ? priority : thread->base;
}

int OSIsThreadSuspended(sl_dolphin_sdk_thread* thread) { return thread->suspend > 0; }
int OSIsThreadTerminated(sl_dolphin_sdk_thread* thread) { return sl_dolphin_os_thread_is_terminated(thread); }

void OSInitThreadQueue(sl_dolphin_os_thread_queue* queue) { queue->head = queue->tail = NULL; }

/* Core os schedules the threads, so the scheduler lock is only the count the SDK returned. */
int32_t OSDisableScheduler(void) { return os.scheduler_lock++; }
int32_t OSEnableScheduler(void) { return os.scheduler_lock--; }

/* The SDK switched here to a more urgent thread that had become ready; core os already gave it the token at the
   handoff point where it did. */
void __OSReschedule(void) {}

/* ---- Mutexes */

void OSInitMutex(sl_dolphin_os_mutex* mutex) { sl_dolphin_os_mutex_init(mutex); }
void OSLockMutex(sl_dolphin_os_mutex* mutex) { sl_dolphin_os_mutex_lock(mutex); }
void OSUnlockMutex(sl_dolphin_os_mutex* mutex) { sl_dolphin_os_mutex_unlock(mutex); }
int OSTryLockMutex(sl_dolphin_os_mutex* mutex) { return sl_dolphin_os_mutex_try_lock(mutex); }
void OSInitCond(sl_dolphin_os_cond* cond) { sl_dolphin_os_cond_init(cond); }
void OSWaitCond(sl_dolphin_os_cond* cond, sl_dolphin_os_mutex* mutex) { sl_dolphin_os_cond_wait(cond, mutex); }
void OSSignalCond(sl_dolphin_os_cond* cond) { sl_dolphin_os_cond_signal(cond); }

/* ---- Alarms: the kit calls the game's handler, which takes the alarm and its context as the kit's does. */

void OSCreateAlarm(sl_dolphin_os_alarm* alarm) { sl_dolphin_os_alarm_create(alarm); }
void OSSetAlarm(sl_dolphin_os_alarm* alarm, int64_t tick, sl_dolphin_os_alarm_handler handler) {
    sl_dolphin_os_alarm_set(alarm, tick, handler);
}
void OSSetPeriodicAlarm(sl_dolphin_os_alarm* alarm, int64_t start, int64_t period,
                        sl_dolphin_os_alarm_handler handler) {
    sl_dolphin_os_alarm_set_periodic(alarm, start, period, handler);
}
void OSCancelAlarm(sl_dolphin_os_alarm* alarm) { sl_dolphin_os_alarm_cancel(alarm); }

void OSDetachThread(sl_dolphin_sdk_thread* thread) { sl_dolphin_os_thread_detach(thread); }
int32_t OSCheckActiveThreads(void) { return sl_dolphin_os_thread_count(); }
void OSExitThread(void* val) { sl_dolphin_os_thread_exit(val); }
void* OSSetSwitchThreadCallback(void* callback) {
    void* prev = os.switch_cb;
    os.switch_cb = callback;
    return prev;
}
void OSFillFPUContext(sl_dolphin_sdk_context* context) { (void)context; }
static uint32_t stack_addr_u32(const volatile void* p) { return (uint32_t)(uintptr_t)p; }
uint32_t OSGetStackPointer(void) {
    volatile uint32_t local = 0;
    return stack_addr_u32(&local);
}
uint32_t OSGetConsoleType(void) { return 0x00000001u; }
uint32_t OSGetResetCode(void) { return sl_dolphin_os_reset_code(); }
int OSGetResetSwitchState(void) { return 0; }
void* OSSetErrorHandler(uint16_t error, void* handler) {
    if (error >= 17u)
        return NULL;
    void* prev = os.error_handlers[error];
    os.error_handlers[error] = handler;
    return prev;
}
void OSProtectRange(uint32_t chan, void* addr, uint32_t n_bytes, uint32_t control) {
    (void)chan;
    (void)addr;
    (void)n_bytes;
    (void)control;
}
void OSSetSaveRegion(void* start, void* end) {
    os.save_region_start = start;
    os.save_region_end = end;
}
int OSSetStringTable(const void* string_table) {
    os.string_table = string_table;
    return 1;
}
int OSLinkFixed(void* module, void* bss) { return OSLink(module, bss); }

/* ---- Start-up: the console's OSInit set up the arena and the OS. The OS is sonarlib's, so this creates main
   memory, unless the port already did, and makes the calling game thread the SDK's default thread. Its stack is
   the host's, so stack_base and stack_end stay NULL. Calling it again does nothing, as the SDK's guarded. */

void OSInit(void) {
    const sl_dolphin_sdk_desc* desc = sl_dsdk_desc();
    sl_result result;
    if (os.initialized)
        return;
    result = sl_dolphin_os_memory_create(desc->main_memory_size, NULL);
    if (result == SL_OK) {
        os.made_memory = 1;
    } else if (result != SL_ERROR_ALREADY_INITIALIZED) {
        SL_ERROR("os", "OSInit: no main memory of %u bytes: %d", (unsigned)desc->main_memory_size, (int)result);
        sl_log_flush();
        abort();
    }
    set_low_memory(sl_dolphin_os_bus_clock(), sl_dolphin_os_memory_size());
    memset(&os.boot_thread, 0, sizeof os.boot_thread);
    if (!sl_dolphin_os_thread_bind_current(&os.boot_thread, OS_MAIN_PRIORITY)) {
        SL_ERROR("os", "OSInit: the calling thread is not a game thread and cannot be the SDK's default thread");
        sl_log_flush();
        abort();
    }
    os.boot_thread.val = (void*)(intptr_t)-1;
    sync_thread(&os.boot_thread);
    os.initialized = 1;
}

/* ---- Reset */

void OSRegisterResetFunction(sl_dolphin_sdk_reset_function_info* info) {
    sl_dolphin_sdk_reset_function_info* next = os.reset_head;
    while (next && next->priority <= info->priority)
        next = next->next;
    info->next = next;
    info->prev = next ? next->prev : os.reset_tail;
    if (info->prev)
        info->prev->next = info;
    else
        os.reset_head = info;
    if (next)
        next->prev = info;
    else
        os.reset_tail = info;
}

/* Nonzero when every reset function is ready. Each is called on every round, as the SDK called them. */
static int call_reset_functions(int final) {
    sl_dolphin_sdk_reset_function_info* info;
    int failed = 0;
    for (info = os.reset_head; info; info = info->next)
        failed |= !info->func(final);
    return !failed;
}

/* The SDK asked each reset function until all were ready, which interrupts and other threads gave them the time
   to be, then told them the reset was final with interrupts disabled. The kit's reset re-launches the program and
   never returns; a shutdown, which the SDK returned from with interrupts still disabled, is left to the port. A
   restart or hot reset the host cannot do stops the program, as the console never returned from one. A restart or
   hot reset that forces the menu left the game for the console's own menu, its calendar and settings among it,
   which a host does not have: the program ends there, as the default reset handler does before it re-executes, and
   is not launched again into the same game, which would ask again for what sent it to the menu. */
void OSResetSystem(int reset, uint32_t code, int force_menu) {
    sl_result result;
    OSDisableScheduler();
    while (!call_reset_functions(0))
        sl_os_thread_sleep(1);
    sl_dolphin_os_disable_interrupts();
    call_reset_functions(1);
    if (force_menu && reset != SL_DOLPHIN_OS_RESET_SHUTDOWN) {
        SL_INFO("os", "OSResetSystem(%d, 0x%08x) forces the console's menu, which a host lacks: the program ends",
                reset, (unsigned)code);
        (void)sl_settings_autosave_flush(); /* a setting the player changed and that still settles */
        sl_log_flush();
        fflush(NULL);
        _Exit(0);
    }
    result = sl_dolphin_os_reset_system(reset, code, NULL, 0);
    if (reset == SL_DOLPHIN_OS_RESET_SHUTDOWN) {
        if (!os.logged_shutdown) {
            os.logged_shutdown = 1;
            SL_INFO("os", "OSResetSystem: a shutdown returns to the game, as the SDK's did");
        }
        return;
    }
    SL_ERROR("os", "OSResetSystem(%d, 0x%08x) failed: %d", reset, (unsigned)code, (int)result);
    sl_log_flush();
    abort();
}

/* A game's own code started another program of its disc: it read the program's image, ran the SDK's reset functions
   and jumped into it, and the console booted the disc again when that program ended, or at once when the program
   was the game itself. A port is the one program it was built from and runs no image of the disc, so the disc boots
   again here, through OSResetSystem's restart, and the log names the program the console would have run. */
void sl_dolphin_sdk_start_program(const char* path) {
    SL_WARN("os",
            "the game starts %s, a program of its disc: a port runs only the game it was built from, so the "
            "disc boots again, as the console's did when that program ended",
            path != NULL ? path : "(no name)");
    OSResetSystem(SL_DOLPHIN_OS_RESET_RESTART, 0, 0);
}

int OSGetResetButtonState(void) { return 0; }

/* ---- Arena: the kit's, which OSInit's main memory set. */

void* OSGetArenaLo(void) { return sl_dolphin_os_arena_lo(); }
void* OSGetArenaHi(void) { return sl_dolphin_os_arena_hi(); }
void OSSetArenaLo(void* lo) { sl_dolphin_os_set_arena_lo(lo); }
void OSSetArenaHi(void* hi) { sl_dolphin_os_set_arena_hi(hi); }
void* OSAllocFromArenaLo(uint32_t size, uint32_t align) {
    if (align == 0)
        align = 1u;
    uintptr_t lo = (uintptr_t)sl_dolphin_os_arena_lo();
    uintptr_t aligned = (lo + (uintptr_t)(align - 1u)) & ~(uintptr_t)(align - 1u);
    uintptr_t next = aligned + size;
    sl_dolphin_os_set_arena_lo((void*)next);
    return (void*)aligned;
}

/* ---- Settings */

uint32_t OSGetSoundMode(void) { return sl_dolphin_os_sound_mode(); }
void OSSetSoundMode(uint32_t mode) { sl_dolphin_os_set_sound_mode(mode); }
uint32_t OSGetProgressiveMode(void) { return sl_dolphin_os_progressive_mode(); }
void OSSetProgressiveMode(uint32_t on) { sl_dolphin_os_set_progressive_mode(on); }

/* ---- Modules: the module is the file the game read, in the console's byte order, so its id is its first four
   bytes big-endian. Its name is in a string table the module does not hold. Nothing is linked. */

int OSLink(void* module, void* bss) {
    (void)bss;
    if (!os.logged_link) {
        const uint8_t* bytes = (const uint8_t*)module;
        const uint32_t id =
            bytes ? ((uint32_t)bytes[0] << 24 | (uint32_t)bytes[1] << 16 | (uint32_t)bytes[2] << 8 | (uint32_t)bytes[3])
                  : 0u;
        os.logged_link = 1;
        SL_WARN("os", "OSLink: module %u is not linked; the glue links no module", (unsigned)id);
    }
    return 0;
}

int OSUnlink(void* module) {
    (void)module;
    return 0;
}

void sl_dsdk_os_shutdown(void) {
    report_flush();
    if (os.made_memory)
        sl_dolphin_os_memory_destroy();
    memset(&os, 0, sizeof os);
    set_low_memory(CONSOLE_BUS_CLOCK, SL_DSDK_MAIN_MEMORY_DEFAULT);
}
