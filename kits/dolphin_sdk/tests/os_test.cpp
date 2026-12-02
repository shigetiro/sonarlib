// SPDX-License-Identifier: GPL-3.0-or-later
// The SDK library os under its own names: OSInit's arena and default thread, the time base and calendar, threads,
// message queues, mutexes and alarms on the kit, contexts, reset functions in priority order, a reset that forces
// the console's menu, interrupt nesting and OSLink.
#include <sonar/kit/dolphin_os/dolphin_os.h>
#include <sonar/kit/dolphin_sdk/layouts.h>
#include <sonar/kit/dolphin_sdk/dolphin_sdk.h>
#include <sonar/os.h>

#include "os/hold.h"

#include "sl_test.hpp"

#include <atomic>
#include <cstdint>
#include <initializer_list>

#if !defined(_WIN32)
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#endif

extern "C" {
int OSDisableInterrupts(void);
int OSEnableInterrupts(void);
int OSRestoreInterrupts(int level);
void PPCSync(void);
void DCFlushRange(void* addr, uint32_t size);
void LCEnable(void);
uint32_t OSGetTick(void);
int64_t OSGetTime(void);
void OSTicksToCalendarTime(int64_t ticks, sl_dolphin_sdk_calendar_time* td);
void OSReport(const char* format, ...);
void OSInitMessageQueue(sl_dolphin_os_message_queue* queue, void** messages, int count);
int OSSendMessage(sl_dolphin_os_message_queue* queue, void* message, int flags);
int OSReceiveMessage(sl_dolphin_os_message_queue* queue, void** message, int flags);
void OSClearContext(sl_dolphin_sdk_context* context);
void OSSetCurrentContext(sl_dolphin_sdk_context* context);
sl_dolphin_sdk_context* OSGetCurrentContext(void);
int OSCreateThread(sl_dolphin_sdk_thread* thread, void* (*func)(void*), void* param, void* stack, uint32_t stack_size,
                   int32_t priority, uint16_t attr);
int32_t OSResumeThread(sl_dolphin_sdk_thread* thread);
int32_t OSSuspendThread(sl_dolphin_sdk_thread* thread);
void OSSleepThread(sl_dolphin_os_thread_queue* queue);
void OSWakeupThread(sl_dolphin_os_thread_queue* queue);
sl_dolphin_sdk_thread* OSGetCurrentThread(void);
int32_t OSGetThreadPriority(sl_dolphin_sdk_thread* thread);
int OSSetThreadPriority(sl_dolphin_sdk_thread* thread, int32_t priority);
int OSIsThreadSuspended(sl_dolphin_sdk_thread* thread);
int OSIsThreadTerminated(sl_dolphin_sdk_thread* thread);
void OSInitThreadQueue(sl_dolphin_os_thread_queue* queue);
int32_t OSDisableScheduler(void);
int32_t OSEnableScheduler(void);
void __OSReschedule(void);
void OSInitMutex(sl_dolphin_os_mutex* mutex);
void OSLockMutex(sl_dolphin_os_mutex* mutex);
void OSUnlockMutex(sl_dolphin_os_mutex* mutex);
void OSCreateAlarm(sl_dolphin_os_alarm* alarm);
void OSSetAlarm(sl_dolphin_os_alarm* alarm, int64_t tick, sl_dolphin_os_alarm_handler handler);
void OSCancelAlarm(sl_dolphin_os_alarm* alarm);
void OSInit(void);
void OSResetSystem(int reset, uint32_t code, int force_menu);
void OSRegisterResetFunction(sl_dolphin_sdk_reset_function_info* info);
int OSGetResetButtonState(void);
void* OSGetArenaLo(void);
void* OSGetArenaHi(void);
void OSSetArenaLo(void* lo);
uint32_t OSGetSoundMode(void);
void OSSetSoundMode(uint32_t mode);
int OSLink(void* module, void* bss);
int OSUnlink(void* module);

// A port's headers declare the SDK's low-memory globals weak in every unit, as pre:burst's do, or extern; the
// kit's definitions are the ones linked.
#if defined(__GNUC__) && !defined(_WIN32)
__attribute__((weak)) uint32_t __OSPhysicalMemSize;
__attribute__((weak)) uint32_t __OSBusClock;
#endif
extern uint32_t __OSPhysicalMemSize;
extern uint32_t __OSSimulatedMemSize;
extern uint32_t __OSBusClock;
extern uint32_t __OSCoreClock;
}

namespace {

// Core os started, the test's thread a game thread, the SDK set up and OSInit called, as a port boots a game.
struct Boot {
    explicit Boot(bool deterministic = false) {
        sl_os_desc desc{};
        sl_os_calendar start{};
        if (deterministic) {
            desc.deterministic = 1;
            desc.time_fn = [](void* user) { return static_cast<std::atomic<uint64_t>*>(user)->load(); };
            desc.time_user = &ns;
            start.year = 2000;
            start.month = 1;
            start.day = 1;
            desc.start_calendar = &start;
        }
        started = sl_os_start(&desc) == SL_OK;
        sl_os_thread_desc thread{};
        thread.priority = 0;
        thread.name = "test-main";
        attached = started && sl_os_thread_attach(&thread, &self) == SL_OK;
        sdk = attached && sl_dolphin_sdk_init(nullptr) == SL_OK;
        if (sdk)
            OSInit();
    }
    ~Boot() {
        if (sdk)
            sl_dolphin_sdk_shutdown();
        if (attached)
            sl_os_thread_exit(nullptr);
        sl_os_stop();
        sl_dolphin_os_reset();
    }
    Boot(const Boot&) = delete;
    Boot& operator=(const Boot&) = delete;

    // Deterministic: moves time to the start of time base tick `tick` with no game thread running, and delivers
    // what is due.
    void run_to(uint64_t tick) {
        sl_os_hold_begin();
        ns.store(sl_os_ticks_to_ns(tick));
        sl_os_irq_dispatch();
        sl_os_hold_end();
    }

    std::atomic<uint64_t> ns{0};
    sl_os_thread self{};
    bool started = false;
    bool attached = false;
    bool sdk = false;
};

// Written by game threads, interrupt context and reset functions, read by the test once it runs again.
struct Log {
    int entries[32] = {};
    int count = 0;
    void add(int value) {
        if (count < 32)
            entries[count++] = value;
    }
    bool is(std::initializer_list<int> expected) const {
        if (static_cast<int>(expected.size()) != count)
            return false;
        int i = 0;
        for (int value : expected)
            if (entries[i++] != value)
                return false;
        return true;
    }
};

alignas(32) unsigned char stack_a[4096];
alignas(32) unsigned char stack_b[4096];

void* stack_top(unsigned char* stack) { return stack + 4096; }

struct Sleeper {
    sl_dolphin_os_thread_queue* queue;
    Log* log;
    sl_dolphin_sdk_thread* seen = nullptr;
};

void* sleep_then_log(void* arg) {
    auto* s = static_cast<Sleeper*>(arg);
    s->seen = OSGetCurrentThread();
    s->log->add(1);
    OSSleepThread(s->queue);
    s->log->add(2);
    return nullptr;
}

struct Receiver {
    sl_dolphin_os_message_queue* queue;
    Log* log;
    void* message = nullptr;
};

void* receive_one(void* arg) {
    auto* r = static_cast<Receiver*>(arg);
    r->log->add(1);
    if (OSReceiveMessage(r->queue, &r->message, SL_DOLPHIN_OS_MESSAGE_BLOCK))
        r->log->add(2);
    return nullptr;
}

struct Locker {
    sl_dolphin_os_mutex* mutex;
    Log* log;
    void* owner = nullptr;
};

void* lock_then_log(void* arg) {
    auto* l = static_cast<Locker*>(arg);
    l->log->add(1);
    OSLockMutex(l->mutex);
    l->owner = l->mutex->thread;
    l->log->add(2);
    OSUnlockMutex(l->mutex);
    return nullptr;
}

std::atomic<int> alarm_fired{0};
void* alarm_seen = nullptr;

void on_alarm(void* alarm, void* context) {
    (void)context;
    alarm_seen = alarm;
    alarm_fired.fetch_add(1);
}

Log reset_log;
int reset_not_ready_rounds = 0;

// Each reset function logs its id, plus 100 on the final call.
int reset_a(int final) {
    reset_log.add(final ? 110 : 10);
    return 1;
}
int reset_b(int final) {
    reset_log.add(final ? 164 : 64);
    if (!final && reset_not_ready_rounds > 0) {
        --reset_not_ready_rounds;
        return 0;
    }
    return 1;
}
int reset_c(int final) {
    reset_log.add(final ? 227 : 127);
    return 1;
}

} // namespace

TEST_CASE("OSInit creates main memory and sets the arena past low memory") {
    Boot boot;
    REQUIRE(boot.sdk);
    auto* base = static_cast<unsigned char*>(sl_dolphin_os_memory_base());
    REQUIRE(base != nullptr);
    CHECK_EQ(sl_dolphin_os_memory_size(), 24u << 20);
    CHECK(OSGetArenaLo() == base + SL_DOLPHIN_OS_LOW_MEMORY_SIZE);
    CHECK(OSGetArenaHi() == base + (24u << 20));
    OSSetArenaLo(base + 0x10000);
    CHECK(OSGetArenaLo() == base + 0x10000);
    // A second OSInit changes nothing.
    OSInit();
    CHECK(OSGetArenaLo() == base + 0x10000);

    sl_dolphin_sdk_thread* self = OSGetCurrentThread();
    REQUIRE(self != nullptr);
    CHECK_EQ(OSGetThreadPriority(self), 16);
    CHECK_EQ(self->priority, 16);
    CHECK_EQ(self->base, 16);
    CHECK(self->val == reinterpret_cast<void*>(static_cast<intptr_t>(-1)));
    CHECK_EQ(self->state, SL_DOLPHIN_OS_THREAD_RUNNING);
    CHECK_EQ(OSGetResetButtonState(), 0);
    OSSetSoundMode(0);
    CHECK_EQ(OSGetSoundMode(), 0u);
    OSSetSoundMode(1);
    CHECK_EQ(OSGetSoundMode(), 1u);
    // The caches and the locked cache have nothing to do.
    DCFlushRange(base, 32);
    LCEnable();
    PPCSync();
    OSReport("os test: OSReport %d", 1);
    OSReport(" writes whole lines\n");
}

TEST_CASE("OSInit sets the SDK's clocks and memory sizes in low memory from the time base and main memory") {
    // The console's values before OSInit, for code that reads them first.
    CHECK_EQ(__OSBusClock, 162000000u);
    CHECK_EQ(__OSCoreClock, 486000000u);
    CHECK_EQ(__OSPhysicalMemSize, 24u << 20);
    CHECK_EQ(__OSSimulatedMemSize, 24u << 20);
    {
        Boot boot;
        REQUIRE(boot.sdk);
        CHECK_EQ(__OSBusClock / 4u, sl_os_time_base_hz());
        CHECK_EQ(__OSBusClock, 162000000u);
        CHECK_EQ(__OSCoreClock, 486000000u);
        CHECK_EQ(__OSPhysicalMemSize, sl_dolphin_os_memory_size());
        CHECK_EQ(__OSSimulatedMemSize, sl_dolphin_os_memory_size());
    }
    CHECK_EQ(__OSBusClock, 162000000u);

    // A Wii's time base and a development kit's 48 MB.
    sl_os_desc os{};
    os.time_base_hz = 60750000;
    REQUIRE(sl_os_start(&os) == SL_OK);
    sl_os_thread_desc thread{};
    thread.name = "test-main";
    sl_os_thread self{};
    REQUIRE(sl_os_thread_attach(&thread, &self) == SL_OK);
    sl_dolphin_sdk_desc sdk{};
    sdk.main_memory_size = 48u << 20;
    REQUIRE(sl_dolphin_sdk_init(&sdk) == SL_OK);
    OSInit();
    CHECK_EQ(__OSBusClock, 243000000u);
    CHECK_EQ(__OSCoreClock, 729000000u);
    CHECK_EQ(__OSPhysicalMemSize, 48u << 20);
    CHECK_EQ(__OSSimulatedMemSize, 48u << 20);
    sl_dolphin_sdk_shutdown();
    sl_os_thread_exit(nullptr);
    sl_os_stop();
    sl_dolphin_os_reset();
    // A shutdown puts the console's values back.
    CHECK_EQ(__OSBusClock, 162000000u);
    CHECK_EQ(__OSCoreClock, 486000000u);
    CHECK_EQ(__OSPhysicalMemSize, 24u << 20);
}

TEST_CASE("the time base runs at the bus clock over four and converts to the SDK's calendar") {
    Boot boot(true);
    REQUIRE(boot.sdk);
    const int64_t t0 = OSGetTime();
    const uint32_t k0 = OSGetTick();
    boot.run_to(40500000);
    const int64_t t1 = OSGetTime();
    CHECK(t1 > t0);
    CHECK(t1 >= 40500000);
    CHECK(static_cast<uint32_t>(OSGetTick() - k0) >= 40500000u);
    CHECK_EQ(sl_dolphin_os_bus_clock() / 4u, 40500000u);

    sl_dolphin_sdk_calendar_time td{};
    OSTicksToCalendarTime(0, &td);
    CHECK_EQ(td.year, 2000);
    CHECK_EQ(td.mon, 0);
    CHECK_EQ(td.mday, 1);
    CHECK_EQ(td.hour, 0);
    CHECK_EQ(td.wday, 6);
    CHECK_EQ(td.yday, 0);

    // 2001-01-01 13:14:15.250500, a year after the time base's zero, which 2000's leap day makes 366 days.
    const int64_t speed = 40500000;
    OSTicksToCalendarTime((366LL * 86400 + 13 * 3600 + 14 * 60 + 15) * speed + speed / 4 + speed / 2000, &td);
    CHECK_EQ(td.year, 2001);
    CHECK_EQ(td.mon, 0);
    CHECK_EQ(td.mday, 1);
    CHECK_EQ(td.hour, 13);
    CHECK_EQ(td.min, 14);
    CHECK_EQ(td.sec, 15);
    CHECK_EQ(td.msec, 250);
    CHECK_EQ(td.usec, 500);
    CHECK_EQ(td.wday, 1);
    CHECK_EQ(td.yday, 0);

    // One tick before the zero is the last microsecond of 1999.
    OSTicksToCalendarTime(-1, &td);
    CHECK_EQ(td.year, 1999);
    CHECK_EQ(td.mon, 11);
    CHECK_EQ(td.mday, 31);
    CHECK_EQ(td.hour, 23);
    CHECK_EQ(td.min, 59);
    CHECK_EQ(td.sec, 59);
    CHECK_EQ(td.msec, 999);
    CHECK_EQ(td.usec, 999);
    CHECK_EQ(td.wday, 5);
    CHECK_EQ(td.yday, 364);

    // 29 February 2000.
    OSTicksToCalendarTime(59LL * 86400 * speed, &td);
    CHECK_EQ(td.mon, 1);
    CHECK_EQ(td.mday, 29);
    CHECK_EQ(td.yday, 59);
}

TEST_CASE("a created thread starts suspended, runs when resumed, sleeps and wakes on a queue") {
    Boot boot;
    REQUIRE(boot.sdk);
    sl_dolphin_os_thread_queue queue;
    OSInitThreadQueue(&queue);
    CHECK(queue.head == nullptr);
    CHECK(queue.tail == nullptr);
    Log log;
    Sleeper sleeper{&queue, &log};
    sl_dolphin_sdk_thread thread{};
    REQUIRE(OSCreateThread(&thread, sleep_then_log, &sleeper, stack_top(stack_a), sizeof stack_a, 10, 0));
    CHECK_EQ(thread.state, SL_DOLPHIN_OS_THREAD_READY);
    CHECK_EQ(thread.suspend, 1);
    CHECK(OSIsThreadSuspended(&thread));
    CHECK_EQ(thread.priority, 10);
    CHECK(thread.stack_base == stack_top(stack_a));
    CHECK(reinterpret_cast<unsigned char*>(thread.stack_end) == stack_a);
    CHECK_EQ(*thread.stack_end, 0xDEADBABEu);
    CHECK(log.is({}));

    // More urgent than the test's priority 16, it runs at once and sleeps.
    CHECK_EQ(OSResumeThread(&thread), 1);
    CHECK_EQ(thread.suspend, 0);
    CHECK(!OSIsThreadSuspended(&thread));
    CHECK(log.is({1}));
    CHECK(sleeper.seen == &thread);
    CHECK_EQ(thread.state, SL_DOLPHIN_OS_THREAD_WAITING);
    CHECK(!OSIsThreadTerminated(&thread));

    OSWakeupThread(&queue);
    CHECK(log.is({1, 2}));
    CHECK(OSIsThreadTerminated(&thread));

    // The scheduler lock counts as the SDK's did.
    CHECK_EQ(OSDisableScheduler(), 0);
    CHECK_EQ(OSDisableScheduler(), 1);
    CHECK_EQ(OSEnableScheduler(), 2);
    CHECK_EQ(OSEnableScheduler(), 1);
    __OSReschedule();
}

TEST_CASE("a suspended thread does not run, and priorities set read back") {
    Boot boot;
    REQUIRE(boot.sdk);
    sl_dolphin_os_thread_queue queue{};
    Log log;
    Sleeper sleeper{&queue, &log};
    sl_dolphin_sdk_thread thread{};
    REQUIRE(OSCreateThread(&thread, sleep_then_log, &sleeper, stack_top(stack_a), sizeof stack_a, 20, 0));
    CHECK_EQ(OSSuspendThread(&thread), 1);
    CHECK_EQ(thread.suspend, 2);
    CHECK_EQ(OSResumeThread(&thread), 2);
    CHECK(log.is({}));
    CHECK(OSSetThreadPriority(&thread, 12));
    CHECK_EQ(OSGetThreadPriority(&thread), 12);
    CHECK_EQ(thread.base, 12);
    // The last resume runs it at once at its new priority.
    CHECK_EQ(OSResumeThread(&thread), 1);
    CHECK(log.is({1}));
    OSWakeupThread(&queue);
    CHECK(log.is({1, 2}));
}

TEST_CASE("a message queue sends and receives, blocking and not") {
    Boot boot;
    REQUIRE(boot.sdk);
    sl_dolphin_os_message_queue queue;
    void* slots[2];
    OSInitMessageQueue(&queue, slots, 2);
    void* message = nullptr;
    CHECK(!OSReceiveMessage(&queue, &message, SL_DOLPHIN_OS_MESSAGE_NOBLOCK));
    int a = 1, b = 2, c = 3;
    CHECK(OSSendMessage(&queue, &a, SL_DOLPHIN_OS_MESSAGE_NOBLOCK));
    CHECK(OSSendMessage(&queue, &b, SL_DOLPHIN_OS_MESSAGE_NOBLOCK));
    CHECK(!OSSendMessage(&queue, &c, SL_DOLPHIN_OS_MESSAGE_NOBLOCK));
    CHECK(OSReceiveMessage(&queue, &message, SL_DOLPHIN_OS_MESSAGE_NOBLOCK));
    CHECK(message == &a);
    CHECK(OSReceiveMessage(&queue, &message, SL_DOLPHIN_OS_MESSAGE_BLOCK));
    CHECK(message == &b);

    // A receiver blocks on the empty queue until the test sends.
    Log log;
    Receiver receiver{&queue, &log};
    sl_dolphin_sdk_thread thread{};
    REQUIRE(OSCreateThread(&thread, receive_one, &receiver, stack_top(stack_a), sizeof stack_a, 10, 0));
    OSResumeThread(&thread);
    CHECK(log.is({1}));
    CHECK(OSSendMessage(&queue, &c, SL_DOLPHIN_OS_MESSAGE_BLOCK));
    CHECK(log.is({1, 2}));
    CHECK(receiver.message == &c);
    CHECK(OSIsThreadTerminated(&thread));
}

TEST_CASE("a mutex held by one thread blocks another until unlocked") {
    Boot boot;
    REQUIRE(boot.sdk);
    sl_dolphin_os_mutex mutex;
    OSInitMutex(&mutex);
    OSLockMutex(&mutex);
    CHECK(mutex.thread == OSGetCurrentThread());
    CHECK_EQ(mutex.count, 1);
    OSLockMutex(&mutex);
    CHECK_EQ(mutex.count, 2);

    Log log;
    Locker locker{&mutex, &log};
    sl_dolphin_sdk_thread thread{};
    REQUIRE(OSCreateThread(&thread, lock_then_log, &locker, stack_top(stack_b), sizeof stack_b, 10, 0));
    OSResumeThread(&thread);
    CHECK(log.is({1}));
    OSUnlockMutex(&mutex);
    CHECK(log.is({1}));
    OSUnlockMutex(&mutex);
    CHECK(log.is({1, 2}));
    CHECK(locker.owner == &thread);
    CHECK(mutex.thread == nullptr);
    CHECK_EQ(mutex.count, 0);
}

TEST_CASE("an alarm fires once, and a cancelled one does not") {
    Boot boot(true);
    REQUIRE(boot.sdk);
    alarm_fired = 0;
    alarm_seen = nullptr;
    sl_dolphin_os_alarm once;
    sl_dolphin_os_alarm cancelled;
    OSCreateAlarm(&once);
    OSCreateAlarm(&cancelled);
    OSSetAlarm(&once, 100, on_alarm);
    OSSetAlarm(&cancelled, 200, on_alarm);
    OSCancelAlarm(&cancelled);
    boot.run_to(50);
    CHECK_EQ(alarm_fired.load(), 0);
    boot.run_to(150);
    CHECK_EQ(alarm_fired.load(), 1);
    CHECK(alarm_seen == &once);
    boot.run_to(1000);
    CHECK_EQ(alarm_fired.load(), 1);
}

TEST_CASE("contexts are kept per thread, a thread's own first") {
    Boot boot;
    REQUIRE(boot.sdk);
    sl_dolphin_sdk_thread* self = OSGetCurrentThread();
    REQUIRE(self != nullptr);
    sl_dolphin_sdk_context* own = OSGetCurrentContext();
    CHECK(own == &self->context);
    sl_dolphin_sdk_context temporary{};
    temporary.mode = 3;
    temporary.state = 2;
    OSClearContext(&temporary);
    CHECK_EQ(temporary.mode, 0);
    CHECK_EQ(temporary.state, 0);
    OSSetCurrentContext(&temporary);
    CHECK(OSGetCurrentContext() == &temporary);
    OSSetCurrentContext(own);
    CHECK(OSGetCurrentContext() == own);
}

TEST_CASE("reset functions run by priority until all are ready, then once more as final") {
    Boot boot;
    REQUIRE(boot.sdk);
    reset_log = Log{};
    reset_not_ready_rounds = 1;
    sl_dolphin_sdk_reset_function_info c{reset_c, 127, nullptr, nullptr};
    sl_dolphin_sdk_reset_function_info a{reset_a, 10, nullptr, nullptr};
    sl_dolphin_sdk_reset_function_info b{reset_b, 64, nullptr, nullptr};
    OSRegisterResetFunction(&c);
    OSRegisterResetFunction(&a);
    OSRegisterResetFunction(&b);
    CHECK(a.next == &b);
    CHECK(b.next == &c);
    CHECK(c.prev == &b);
    CHECK(a.prev == nullptr);
    CHECK(c.next == nullptr);

    // A shutdown returns, with interrupts left disabled as the SDK left them.
    OSResetSystem(SL_DOLPHIN_OS_RESET_SHUTDOWN, 0, 0);
    CHECK(reset_log.is({10, 64, 127, 10, 64, 127, 110, 164, 227}));
    CHECK_EQ(OSEnableInterrupts(), 0);
}

#if !defined(_WIN32)
namespace {

int menu_pipe = -1;

// Writes 'F' to the pipe on the final call, so the parent sees the reset functions ran before the program ended.
int reset_to_pipe(int final) {
    if (final) {
        const char byte = 'F';
        (void)!write(menu_pipe, &byte, 1);
    }
    return 1;
}

// A handler that stands for the default one's re-execution: the program would be launched again.
sl_result relaunch(void* user, const void* state, size_t size) {
    (void)user;
    (void)state;
    (void)size;
    _Exit(3);
}

// Boots in a child, resets as given, or starts the disc's program when one is named, and reports how the child ended
// and whether the reset functions' final call ran.
int reset_in_child(int reset, int force_menu, bool* final_ran, const char* program = nullptr) {
    int fds[2];
    REQUIRE_EQ(pipe(fds), 0);
    std::fflush(nullptr);
    const pid_t pid = fork();
    REQUIRE(pid >= 0);
    if (pid == 0) {
        close(fds[0]);
        menu_pipe = fds[1];
        Boot boot;
        if (!boot.sdk)
            _Exit(10);
        static sl_dolphin_sdk_reset_function_info info{reset_to_pipe, 127, nullptr, nullptr};
        OSRegisterResetFunction(&info);
        sl_os_set_reset_handler(relaunch, nullptr);
        if (program)
            sl_dolphin_sdk_start_program(program);
        else
            OSResetSystem(reset, 0, force_menu);
        _Exit(11); // a restart or hot reset never returns
    }
    close(fds[1]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    char byte = 0;
    *final_ran = read(fds[0], &byte, 1) == 1 && byte == 'F';
    close(fds[0]);
    return status;
}

} // namespace

TEST_CASE("a reset that forces the console's menu ends the program instead of launching it again") {
    // The game leaves for the console's menu, its calendar among it: the reset functions run, then the program ends
    // cleanly, for a host has no such menu, and is not launched again into the same game.
    bool hot_final = false;
    const int hot = reset_in_child(SL_DOLPHIN_OS_RESET_HOTRESET, 1, &hot_final);
    REQUIRE(WIFEXITED(hot));
    CHECK_EQ(WEXITSTATUS(hot), 0);
    CHECK(hot_final);

    bool restart_final = false;
    const int restart = reset_in_child(SL_DOLPHIN_OS_RESET_RESTART, 1, &restart_final);
    REQUIRE(WIFEXITED(restart));
    CHECK_EQ(WEXITSTATUS(restart), 0);
    CHECK(restart_final);

    // Without the menu the same reset launches the program again through the reset handler.
    bool relaunch_final = false;
    const int relaunched = reset_in_child(SL_DOLPHIN_OS_RESET_HOTRESET, 0, &relaunch_final);
    REQUIRE(WIFEXITED(relaunched));
    CHECK_EQ(WEXITSTATUS(relaunched), 3);
    CHECK(relaunch_final);
}

TEST_CASE("the start of another program of the disc boots the disc again") {
    // A game's launcher or browser is not the port's to run: the reset functions run and the program is launched
    // again at the game's start, through the reset handler, as the console booted the disc when that program ended.
    bool final_ran = false;
    const int started = reset_in_child(0, 0, &final_ran, "switcher.dol");
    REQUIRE(WIFEXITED(started));
    CHECK_EQ(WEXITSTATUS(started), 3);
    CHECK(final_ran);
}
#endif

TEST_CASE("interrupts disable and restore as they nest") {
    Boot boot;
    REQUIRE(boot.sdk);
    const int outer = OSDisableInterrupts();
    CHECK(outer != 0);
    const int inner = OSDisableInterrupts();
    CHECK_EQ(inner, 0);
    CHECK_EQ(OSRestoreInterrupts(inner), 0);
    // Still disabled after the inner restore.
    CHECK_EQ(OSDisableInterrupts(), 0);
    CHECK_EQ(OSRestoreInterrupts(outer), 0);
    CHECK(OSDisableInterrupts() != 0);
    CHECK_EQ(OSEnableInterrupts(), 0);
    CHECK(OSEnableInterrupts() != 0);
}

TEST_CASE("OSLink links no module and returns FALSE") {
    Boot boot;
    REQUIRE(boot.sdk);
    alignas(32) unsigned char module[64] = {0, 0, 0, 7};
    alignas(32) unsigned char bss[32] = {};
    CHECK_EQ(OSLink(module, bss), 0);
    CHECK_EQ(OSLink(module, bss), 0);
    CHECK_EQ(OSUnlink(module), 0);
}
