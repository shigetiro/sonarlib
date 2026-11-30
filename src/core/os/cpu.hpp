// SPDX-License-Identifier: GPL-3.0-or-later
// The console CPU model's internals: one lock over every scheduler object, the token, the ready list, interrupt sources
// and the alarm list. The public API is include/sonar/os.h.
//
// The token. `running` is the game thread that holds it. Game code runs only on that thread's host thread, without
// the lock; every os call takes the lock, does its work and then reaches a handoff point (handoff()), where the
// thread delivers pending interrupts and gives the token to a ready thread that outranks it. Handing over is a
// write to `running` and a notify of the new holder's own condition variable, under the lock, so everything the
// old holder wrote happens-before what the new one reads.
//
// Interrupt context. dispatch() runs alarms and raised interrupts on whichever host thread delivers them, with
// irq_active set so no thread takes the token meanwhile, and the lock released around each callback. The
// interrupted thread (or none) stays in `running`.
#pragma once

#include <sonar/base/handle_pool.hpp>
#include <sonar/os.h>

#include "os/host_thread.hpp"
#include "os/time_source.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

namespace sonar::os {

struct Thread;
struct Mutex;

// Threads in priority order, highest first, and in insertion order within a priority. Intrusive: a thread is in
// at most one list, the ready list or the wait list of the object it waits on.
struct ThreadList {
    Thread* head = nullptr;
    Thread* tail = nullptr;

    void insert(Thread* thread);
    void remove(Thread* thread);
    Thread* front() const { return head; }
    bool empty() const { return head == nullptr; }
};

// One entry in the alarm list: a public alarm, or a thread's sleep. Ordered by due time, then serial (creation
// order). Times are system ticks: the time base without the game's clock offset, so setting the clock never
// moves a pending alarm in real time.
struct AlarmNode {
    AlarmNode* prev = nullptr;
    AlarmNode* next = nullptr;
    uint64_t start = 0;  // occurrence 0
    uint64_t period = 0; // 0: one-shot
    uint64_t index = 0;  // the occurrence `due` names
    uint64_t due = 0;
    uint64_t serial = 0;
    bool armed = false;
    Thread* sleeper = nullptr; // a thread's sleep, or nullptr for a public alarm
    uint32_t alarm_id = 0;
};

enum class ThreadState : uint8_t { Created, Ready, Running, Waiting, Host, Exited };

struct Thread {
    Thread* prev = nullptr;
    Thread* next = nullptr;
    ThreadList* list = nullptr;

    uint32_t id = 0;
    int32_t base_priority = 0;
    int32_t priority = 0; // effective: base raised by mutex waiters
    uint32_t suspend_count = 0;
    ThreadState state = ThreadState::Created;
    bool irq_disabled = false;
    bool attached = false;  // an adopted host thread (sl_os_thread_attach)
    bool started = false;   // sl_os_thread_start was called
    bool entered = false;   // game code is on the host thread's stack
    bool cancelled = false; // never runs game code again
    bool host_done = false; // the host thread finished without running game code, or returned from it
    bool parked = false;    // the host thread is parked for good and touches nothing of ours
    bool destroying = false;

    sl_os_thread_fn entry = nullptr;
    void* arg = nullptr;
    void* exit_value = nullptr;
    size_t stack_size = 0;

    ThreadList joiners;
    AlarmNode sleep;
    Mutex* owned = nullptr;         // mutexes this thread owns, linked through Mutex::owned_next
    Mutex* waiting_mutex = nullptr; // the mutex this thread waits for, for priority inheritance

    std::condition_variable cv; // signalled when this thread receives the token or is cancelled
    HostThread host;
    std::thread::id host_id; // the host thread, once it has run game code or attached
    // The host thread's stack, for state dumps, set where entered is: its lowest address as the host gives it (0:
    // none given), and an anchor above every frame of game code, taken in the thread's first frame of sonarlib's.
    uintptr_t stack_low = 0;
    uintptr_t stack_anchor = 0;
    char name[32] = {};
};

struct Queue {
    void** slots = nullptr;
    uint32_t capacity = 0;
    uint32_t head = 0;
    uint32_t count = 0;
    bool owns_slots = false;
    ThreadList senders;
    ThreadList receivers;
    char name[32] = {};
};

struct Mutex {
    Thread* owner = nullptr;
    uint32_t count = 0;
    Mutex* owned_next = nullptr;
    ThreadList waiters;
    char name[32] = {};
};

struct Cond {
    ThreadList waiters;
    char name[32] = {};
};

struct Alarm {
    AlarmNode node;
    sl_os_alarm_fn fn = nullptr;
    void* user = nullptr;
    char name[32] = {};
};

struct Irq {
    Irq* prev = nullptr; // creation order
    Irq* next = nullptr;
    sl_os_irq_fn fn = nullptr;
    void* user = nullptr;
    uint32_t pending = 0;
    char name[32] = {};
};

struct Cpu {
    std::mutex m;
    std::condition_variable idle_cv;    // the CPU became idle, a thread exited, a host thread parked, the
                                        // tick thread changed, blocked or was suspended, os began stopping
    std::condition_variable service_cv; // work for the service thread

    ThreadList ready;
    Thread* running = nullptr;
    bool irq_active = false;
    bool held = false; // sl_os_hold_begin
    bool stopping = false;
    bool alarm_due = false; // normal mode: the service thread saw the first alarm come due
    uint32_t raised = 0;    // pending raises over every source
    AlarmNode* alarms = nullptr;
    Irq* irq_first = nullptr;
    Irq* irq_last = nullptr;
    uint64_t serial = 0;

    HandlePool<Thread> threads;
    HandlePool<Queue> queues;
    HandlePool<Mutex> mutexes;
    HandlePool<Cond> conds;
    HandlePool<Alarm> alarm_pool;
    HandlePool<Irq> irqs;

    TimeSource time;
    uint32_t hz = SL_OS_TIME_BASE_GAMECUBE;
    bool deterministic = false;
    uint64_t epoch_ns = 0;    // the time source at start
    uint64_t start_ticks = 0; // the system time base at start: local time since 2000 in ticks
    size_t stack_size = 0;

    HostThread service;
    bool service_running = false;

    std::thread::id tick_thread; // the runtime's tick thread (set_tick_thread); none when no runtime runs

    // Debug builds' check of a thread that holds the token across a retrace (check_token_hold).
    uint64_t handoffs = 0;               // handoff points reached and tokens granted
    const Thread* hold_thread = nullptr; // the holder at the last check
    uint64_t hold_handoffs = 0;          // handoffs then
    bool hold_reported = false;          // this hold was reported
};

using Lock = std::unique_lock<std::mutex>;

// The started CPU, or nullptr.
Cpu* cpu();
// The CPU's storage, for host threads that belong to it whatever sl_os_stop has done.
Cpu& cpu_instance();

// The calling host thread's game thread, whether or not it holds the token; nullptr outside the model.
extern thread_local Thread* tls_thread;
// The calling host thread is running interrupt context.
extern thread_local bool tls_irq;

// Who is calling, judged under the lock.
enum class Context { Outside, Game, Irq };
Context context(const Cpu& c);
// The calling game thread, when it holds the token.
Thread* self(const Cpu& c);

// The scheduler, all with the lock held.
void make_ready(Cpu& c, Thread* thread);
// Takes a thread out of the list, alarm and mutex it waits on.
void stop_waiting(Cpu& c, Thread* thread);
// Gives a free token to the first ready thread, or reports the CPU idle.
void grant(Cpu& c);
// The token is free: delivers pending interrupts on the calling host thread, then grants.
void pass_token(Lock& lock, Cpu& c);
// Waits until `thread` holds the token; a cancelled thread is abandoned instead.
void wait_token(Lock& lock, Cpu& c, Thread* thread);
// Ends the calling host thread's part in the model for good: it parks without unwinding.
[[noreturn]] void abandon(Lock& lock, Cpu& c, Thread* thread);
void handoff(Lock& lock, Cpu& c, Thread* self, bool yield = false);
// Debug builds, at each retrace, from the thread that drives retraces: warns once when a game thread has held the token
// since the last call without reaching a handoff point, as a spin loop does. Nothing when the caller holds the token
// itself, and nothing in release builds.
void check_token_hold();
// sl_os_irq_raise. On a game thread holding the token the raise is a handoff point when hand_off is true, as
// sl_os_irq_raise's is; false only pends it, for a caller that may not block, as the runtime's retrace hook under the
// runtime's lock may not, and the thread's next handoff point delivers it (sl_os_irq_dispatch at the runtime's fixed
// point is one). Elsewhere hand_off changes nothing.
sl_result irq_raise(sl_os_irq irq, bool hand_off);
// sl_os_irq_dispatch for a game thread inside a wait of the runtime's, in normal mode: to the game the thread still
// waits, so the alarms due and the pending raises run on it whatever its own interrupt state, as they do while a
// thread that waits with interrupts disabled has given the token up, and a higher-priority thread they readied takes
// the token. SL_ERROR_UNSUPPORTED from a thread that does not hold the token.
sl_result irq_dispatch_waiting();
void block(Lock& lock, Cpu& c, Thread* self, ThreadList* list);
// After an operation by `ctx` that may have readied threads: a game thread reaches a handoff point, interrupt
// context does nothing (returning from it is the handoff point), and an outside thread gives a free token away.
void after_change(Lock& lock, Cpu& c, Context ctx);
void dispatch(Lock& lock, Cpu& c);
void update_priority(Cpu& c, Thread* thread);
void release_mutexes(Cpu& c, Thread* thread);
bool idle(const Cpu& c);

// Time, with the lock held.
uint64_t system_ticks(const Cpu& c);
// The time base the game sees: system ticks plus the clock offset, and back, saturating.
uint64_t to_public(uint64_t system);
uint64_t to_system(uint64_t ticks);
// The game's clock offset (sl_os_settings.clock_offset_ticks), under the settings lock. Lock order: Cpu::m first.
int64_t clock_offset();
void set_clock_offset(int64_t offset);
// The system time base at start: `calendar` or the host's local time, at `hz`.
uint64_t calendar_start_ticks(const sl_os_calendar* calendar, uint32_t hz);
// The calendar the running CPU model started at, as sl_os_start resolved it, for recordings (input.h). False when
// os is not started. Any thread.
bool start_calendar(sl_os_calendar& out);
void arm(Cpu& c, AlarmNode* node, uint64_t due, uint64_t period);
void disarm(Cpu& c, AlarmNode* node);

// Floor and ceiling conversions between ticks and nanoseconds at `hz`, exact, saturating.
uint64_t ns_to_ticks(uint64_t ns, uint32_t hz);
uint64_t ticks_to_ns(uint64_t ticks, uint32_t hz);

// For the library's own schedules, such as audio's frame alarm: the time base without the game's clock offset, which
// sl_os_set_ticks never moves, and a one-shot alarm armed on it. Take the lock. 0 and SL_ERROR_NOT_INITIALIZED when
// stopped.
uint64_t system_now();
sl_result alarm_set_system(sl_os_alarm alarm, uint64_t due);

// Deterministic mode's idle driver (runtime_api.cpp), which moves time while every game thread waits. It may step
// when the CPU is idle, the tick thread is a game thread that waits in os or is suspended, and no game thread is
// ready, running, in interrupt context or in a blocking host call.
//
// The runtime's tick thread, which the runtime sets wherever it assigns its own, under its mutex (lock order: the
// runtime's mutex, then Cpu::m), and clears when it stops. Nothing when os is stopped.
void set_tick_thread(std::thread::id id);
// Blocks until stop is set, os is stopping, or the driver may step; true in the last case. It waits on idle_cv,
// which every change it reads notifies. Any thread outside the model.
bool wait_quiescent(const std::atomic<bool>& stop);
// The same check, with the CPU held by the caller (sl_os_hold_begin).
bool quiescent();
// Normal mode's driver (runtime_api.cpp), which fires retraces on time while the tick thread waits in os: blocks
// until stop is set or os is stopping (false), or the tick thread is a game thread that waits in os or is
// suspended (true), whatever the other game threads do. It waits on idle_cv, which every change it reads notifies.
// Any thread outside the model.
bool wait_tick_waiting(const std::atomic<bool>& stop);
// The same check, once. Any thread outside the model, under the runtime's mutex too.
bool tick_thread_waiting();

// Copies a name into a fixed buffer.
void copy_name(char (&out)[32], const char* name);

} // namespace sonar::os
