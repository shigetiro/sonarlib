// SPDX-License-Identifier: GPL-3.0-or-later
// The C API over the library's one runtime: host or virtual time, the tick boundary's work, the game's retrace
// callbacks, and the CPU token for game threads (os.h). With os started, retraces raise an interrupt that runs the
// callbacks and wakes game threads waiting for a retrace, as the console's video interrupt did; in deterministic
// mode the thread driving ticks delivers it at a fixed point with the CPU held. In deterministic mode, while the
// tick thread waits in os and no game thread can run, the idle driver moves time instead, one retrace at a time;
// in normal mode, while the tick thread waits in os, it fires each retrace at its wall deadline.
#include "dump/dump.hpp"
#include "fs/dispatch.h"
#include "fs/file_system.hpp"
#include "input/input.hpp"
#include "os/cpu.hpp"
#include "os/hold.h"
#include "render/render.hpp"
#include "runtime/runtime.hpp"
#include "runtime/settings.hpp"
#include "runtime/window.hpp"

#include <sonar/base/sized.h>
#include <sonar/fs.h>
#include <sonar/os.h>
#include <sonar/runtime.h>
#include <sonar/window.h>

#include <atomic>
#include <mutex>

namespace sonar {
namespace {

thread_local bool t_in_callbacks = false;
// Inside one of sl_runtime_run's callbacks, where waiting for a tick or retrace would break the loop's order.
thread_local bool t_in_loop = false;

// The game's retrace callbacks, in the order added.
class RetraceCallbacks {
  public:
    static constexpr uint32_t capacity = 16;

    // False when full, or from inside a callback.
    bool add(sl_retrace_fn fn, void* user) {
        if (t_in_callbacks)
            return false;
        std::lock_guard lock(mutex_);
        if (count_ == capacity)
            return false;
        entries_[count_++] = {fn, user};
        return true;
    }
    // False when not found, or from inside a callback. Once it returns the callback is not running and never runs
    // again.
    bool remove(sl_retrace_fn fn, void* user) {
        if (t_in_callbacks)
            return false;
        std::lock_guard lock(mutex_);
        for (uint32_t i = 0; i < count_; ++i) {
            if (entries_[i].fn == fn && entries_[i].user == user) {
                for (--count_; i < count_; ++i)
                    entries_[i] = entries_[i + 1];
                return true;
            }
        }
        return false;
    }
    void run(uint64_t retrace) {
        std::lock_guard lock(mutex_);
        t_in_callbacks = true;
        for (uint32_t i = 0; i < count_; ++i)
            entries_[i].fn(entries_[i].user, retrace);
        t_in_callbacks = false;
    }
    void clear() {
        std::lock_guard lock(mutex_);
        count_ = 0;
    }

  private:
    struct Entry {
        sl_retrace_fn fn;
        void* user;
    };
    std::mutex mutex_;
    Entry entries_[capacity] = {};
    uint32_t count_ = 0;
};

struct State {
    Runtime runtime;
    RetraceCallbacks callbacks;
    // os was started when the runtime started. Written only by start and stop, while no wait runs.
    std::atomic<bool> os{false};
    bool deterministic = false;
    // With os: the retrace interrupt, the file-system interrupt runner (real-time mode), and the condition game
    // threads wait on for retraces.
    sl_os_irq retrace_irq{};
    sl_os_irq fs_irq{};
    struct FsWork {
        void (*fn)(void*);
        void* arg;
    };
    static constexpr uint32_t fs_queue_cap = 64;
    std::mutex fs_mutex;
    FsWork fs_queue[fs_queue_cap] = {};
    uint32_t fs_head = 0;
    uint32_t fs_tail = 0;
    sl_os_mutex wait_mutex{};
    sl_os_cond wait_cond{};
    std::atomic<uint64_t> delivered{0};
    bool waits_open = false;
    // Callback mode: a loop runs, and sl_runtime_quit asked it to return.
    std::atomic<bool> looping{false};
    std::atomic<bool> quit{false};
    // With os: the idle driver, and the flag that stops it. Written only by start and stop.
    os::HostThread driver{};
    std::atomic<bool> driver_stop{false};
    bool driver_running = false;
};

State& state() {
    static State instance;
    return instance;
}

// A wait from interrupt context would block the thread it interrupted.
bool in_interrupt() { return sl_os_is_started() && sl_os_is_irq_active(); }

bool on_game_thread() { return sl_os_is_started() && sl_os_thread_current().id != 0; }

// A game thread holding the CPU token gives it up while it blocks, so the game's other threads run.
bool release_token(void*) {
    if (!on_game_thread())
        return false;
    sl_os_token_release();
    return true;
}

void acquire_token(void*) { sl_os_token_acquire(); }

// Deterministic mode: nothing runs while virtual time moves and what it raises is delivered.
bool hold_cpu(void* user) {
    if (!static_cast<State*>(user)->os.load(std::memory_order_acquire))
        return false;
    sl_os_hold_begin();
    return true;
}

void release_cpu(void*) { sl_os_hold_end(); }

// Delivers the retrace interrupts raised so far before the driving thread moves on. A thread outside the game
// leaves that to os's service thread in normal mode, rather than wait for the game's threads to block. A game
// thread is inside its wait here, where the retraces came while it waited, so in normal mode they are delivered
// whatever its own interrupt state, as deterministic mode's hold delivers them: a game that waits for a retrace with
// interrupts disabled reads the same count in both.
void deliver_interrupts(void* user) {
    const State& s = *static_cast<State*>(user);
    if (!s.os.load(std::memory_order_acquire))
        return;
    if (s.deterministic)
        (void)sl_os_irq_dispatch();
    else if (on_game_thread())
        (void)os::irq_dispatch_waiting();
}

// Input's partitions begin here, under the runtime's lock, before anything the game runs for the tick or retrace.
void begin_input_tick(void*, const Runtime::Tick& tick) { input_begin_tick(tick.wall_ns); }

void on_retrace(void* user, uint64_t retrace, uint64_t deadline_ns) {
    State& s = *static_cast<State*>(user);
    input_begin_retrace(deadline_ns);
    if (s.os.load(std::memory_order_acquire)) {
        os::check_token_hold();
        // Under the runtime's lock: a handoff here would keep it while the game's other threads ran, and one that
        // reached the runtime would wait on it for good. So the raise is only pended, and the fixed point after the
        // retrace delivers it (deliver_interrupts), before the driving thread blocks, ticks or returns.
        (void)os::irq_raise(s.retrace_irq, false);
    } else {
        s.callbacks.run(retrace);
    }
}

// The retrace interrupt, in interrupt context: one run per retrace, in order.
void retrace_interrupt(void* user) {
    State& s = *static_cast<State*>(user);
    const uint64_t retrace = s.delivered.load(std::memory_order_relaxed);
    s.delivered.store(retrace + 1, std::memory_order_release);
    s.callbacks.run(retrace);
    sl_os_cond_broadcast(s.wait_cond);
}

// A dump comes first, so it holds the state the game left at the end of the tick before, and the state hash of
// that same state next. Input's settings go around the TICK settings' apply: a replay's and a script's before it,
// a recording's of what it changed after.
void run_tick_boundary(void* user, const Runtime::Tick& tick) {
    dump_tick_boundary(tick.index);
    state_tick_boundary(tick.index);
    render_tick_boundary(tick.sim_ns, static_cast<State*>(user)->deterministic);
    input_boundary_before();
    settings_apply(SL_SETTING_APPLY_TICK);
    input_boundary_after();
    (void)sl_fs_dispatch();
}

// The idle step's check, inside its hold: still nothing in the game can run.
bool idle_quiescent(void*) { return os::quiescent(); }

// The real-time step's check: the tick thread still waits in os.
bool tick_waiting(void*) { return os::tick_thread_waiting(); }

// Normal mode: fires each retrace at its wall deadline while the tick thread waits in os, as the console's video
// interrupt came whatever its CPU did, so a main thread that waits on a queue for the retrace's messages gets them.
void realtime_driver(State& s) {
    while (os::wait_tick_waiting(s.driver_stop)) {
        const sl_result result = s.runtime.realtime_retrace(s.driver_stop);
        if (result == SL_ERROR_NOT_INITIALIZED)
            break;
        if ((result == SL_ERROR_BUSY || result == SL_ERROR_UNSUPPORTED) && !s.runtime.wait_steppable(s.driver_stop))
            break;
    }
}

// Deterministic mode: moves time one retrace at a time while every game thread waits, as the tick thread's own
// retrace wait would, so an alarm, a retrace or a timeout it waits for still comes.
void idle_driver(void* user) {
    State& s = *static_cast<State*>(user);
    os::host_thread_set_name("sl-idle-driver");
    if (!s.deterministic) {
        realtime_driver(s);
        return;
    }
    while (os::wait_quiescent(s.driver_stop)) {
        const sl_result result = s.runtime.idle_retrace();
        if (result == SL_ERROR_NOT_INITIALIZED)
            break;
        // A thread drives ticks, or the clock is paused: nothing to step until that ends.
        if ((result == SL_ERROR_BUSY || result == SL_ERROR_UNSUPPORTED) && !s.runtime.wait_steppable(s.driver_stop))
            break;
    }
}

// The file-system interrupt runner (real-time mode): queues a finished async read and raises fs_irq so its
// callback runs in interrupt context on the game CPU without blocking the I/O worker.
void post_fs_interrupt(void* user, void (*fn)(void*), void* arg) {
    State& s = *static_cast<State*>(user);
    bool queued = false;
    {
        std::lock_guard lock(s.fs_mutex);
        const uint32_t next = (s.fs_tail + 1u) % State::fs_queue_cap;
        if (next != s.fs_head) {
            s.fs_queue[s.fs_tail] = {fn, arg};
            s.fs_tail = next;
            queued = true;
        }
    }
    if (queued)
        (void)sl_os_irq_raise(s.fs_irq);
    else
        fn(arg);
}

void fs_interrupt(void* user) {
    State& s = *static_cast<State*>(user);
    for (;;) {
        State::FsWork work{};
        {
            std::lock_guard lock(s.fs_mutex);
            if (s.fs_head == s.fs_tail)
                return;
            work = s.fs_queue[s.fs_head];
            s.fs_head = (s.fs_head + 1u) % State::fs_queue_cap;
        }
        work.fn(work.arg);
    }
}

bool start_driver(State& s) {
    s.driver_stop.store(false, std::memory_order_release);
#if defined(SL_PLATFORM_DREAMCAST)
    constexpr size_t driver_stack = 16 * 1024;
#else
    const size_t driver_stack = os::host_thread_default_stack();
#endif
    s.driver_running = os::host_thread_start(s.driver, idle_driver, &s, driver_stack);
    return s.driver_running;
}

// Joins the driver, giving a game thread's CPU token up meanwhile, as the driver's step may wait for it.
void stop_driver(State& s) {
    if (!s.driver_running)
        return;
    s.driver_stop.store(true, std::memory_order_release);
    if (os::Cpu* c = os::cpu()) {
        os::Lock lock(c->m);
        c->idle_cv.notify_all();
    }
    s.runtime.wake_steppable();
    const bool released = release_token(nullptr);
    os::host_thread_join(s.driver);
    if (released)
        acquire_token(nullptr);
    s.driver_running = false;
}

sl_tick_info to_info(const Runtime::Tick& tick) {
    return {.index = tick.index,
            .sim_time_ns = tick.sim_ns,
            .elapsed_ns = tick.elapsed_ns,
            .deadline_ns = tick.wall_ns,
            .rate = tick.rate,
            .dropped = tick.dropped};
}

bool open_os_objects(State& s) {
    sl_os_irq_desc irq{};
    irq.fn = retrace_interrupt;
    irq.user = &s;
    irq.name = "retrace";
    sl_os_mutex_desc mutex{};
    mutex.name = "retrace-wait";
    sl_os_cond_desc cond{};
    cond.name = "retrace-wait";
    s.retrace_irq = sl_os_irq_create(&irq);
    if (!s.deterministic) {
        sl_os_irq_desc fs_desc{};
        fs_desc.fn = fs_interrupt;
        fs_desc.user = &s;
        fs_desc.name = "fs";
        s.fs_irq = sl_os_irq_create(&fs_desc);
        if (s.fs_irq.id)
            fs::global_file_system().set_interrupt_runner({post_fs_interrupt, &s});
    }
    s.wait_mutex = sl_os_mutex_create(&mutex);
    s.wait_cond = sl_os_cond_create(&cond);
    s.delivered.store(0, std::memory_order_release);
    s.waits_open = true;
    return s.retrace_irq.id && s.wait_mutex.id && s.wait_cond.id && (s.deterministic || s.fs_irq.id);
}

// Wakes the game threads waiting for a retrace, then destroys what they waited on. The CPU is held meanwhile, so
// no game thread is between checking waits_open and blocking.
void close_os_objects(State& s) {
    if (s.fs_irq.id)
        fs::global_file_system().set_interrupt_runner({});
    sl_os_hold_begin();
    s.waits_open = false;
    sl_os_cond_broadcast(s.wait_cond);
    sl_os_irq_destroy(s.retrace_irq);
    if (s.fs_irq.id)
        sl_os_irq_destroy(s.fs_irq);
    sl_os_cond_destroy(s.wait_cond);
    sl_os_mutex_destroy(s.wait_mutex);
    sl_os_hold_end();
    {
        std::lock_guard lock(s.fs_mutex);
        s.fs_head = s.fs_tail = 0;
    }
    s.retrace_irq = {};
    s.fs_irq = {};
    s.wait_cond = {};
    s.wait_mutex = {};
}

// A game thread other than the tick thread waits on the retrace interrupt, as on the console, so in deterministic
// mode it is ready exactly when the interrupt runs.
sl_result wait_retrace_interrupt(State& s, uint64_t* count) {
    const sl_os_mutex mutex = s.wait_mutex;
    const sl_os_cond cond = s.wait_cond;
    if (sl_os_mutex_lock(mutex) != SL_OK)
        return SL_ERROR_NOT_INITIALIZED;
    const uint64_t target = s.delivered.load(std::memory_order_relaxed) + 1;
    while (s.waits_open && s.delivered.load(std::memory_order_relaxed) < target)
        (void)sl_os_cond_wait(cond, mutex);
    const uint64_t delivered = s.delivered.load(std::memory_order_relaxed);
    (void)sl_os_mutex_unlock(mutex);
    if (delivered < target)
        return SL_ERROR_NOT_INITIALIZED;
    if (count)
        *count = delivered;
    return SL_OK;
}

class LoopScope {
  public:
    LoopScope() { t_in_loop = true; }
    ~LoopScope() { t_in_loop = false; }
    LoopScope(const LoopScope&) = delete;
    LoopScope& operator=(const LoopScope&) = delete;
};

void pump_loop(void* user, uint64_t now) {
    const auto& desc = *static_cast<const sl_loop_desc*>(user);
    LoopScope scope;
    desc.pump(desc.user, now);
}

// The first of present_rate's event times after now, counting from base.
uint64_t next_present(sl_rate rate, uint64_t base, uint64_t now) {
    const uint64_t index = now < base ? 0 : sl_rate_count_at_ns(rate, now - base) + 1;
    return base + sl_rate_time_ns(rate, index);
}

// A window's pacing paces the images. Due ticks begin first; then the image waits in the window's frame_begin, and
// the ticks due by the time it returns begin before it is drawn, so its alpha is for the time it is shown.
//
// With interpolation off the loop presents once after each tick, at alpha 1, the frame its tick callback drew; its
// frame_begin waits for no frame, as the loop's thread is the tick thread. It looks again at least once a retrace,
// so a change of the setting or the overlay shown takes effect while no tick begins. Paused, or with the overlay
// shown, it presents at the pacing, at alpha 1.
sl_result run_window_loop(State& s, const sl_loop_desc& desc) {
    const Runtime::Pump pump = desc.pump ? Runtime::Pump{pump_loop, const_cast<sl_loop_desc*>(&desc)} : Runtime::Pump{};
    uint64_t frame_ns = 0; // the image waiting to be drawn; 0 while none is
    while (!s.quit.load(std::memory_order_acquire)) {
        const bool each_frame = frame_ns == 0 && !sl_clock_is_paused() && window_presents_each_frame(desc.window);
        const uint64_t until = each_frame ? s.runtime.now() + sl_rate_period_ns(sl_clock_get_video_rate()) : 0;
        Runtime::Tick tick;
        bool began = false;
        const sl_result result = s.runtime.wait_event(until, pump, &tick, &began);
        if (result != SL_OK)
            return result;
        LoopScope scope;
        if (began) {
            const sl_tick_info info = to_info(tick);
            desc.tick(desc.user, &info);
            if (!each_frame)
                continue;
            const uint64_t ns = sl_window_frame_begin(desc.window);
            if (ns == 0)
                return SL_ERROR_INVALID_ARGUMENT; // the window was destroyed
            desc.present(desc.user, 1.0, ns);
            (void)sl_window_present(desc.window, 1.0f);
            continue;
        }
        if (each_frame)
            continue;
        if (frame_ns == 0) {
            frame_ns = sl_window_frame_begin(desc.window);
            if (frame_ns == 0)
                return SL_ERROR_INVALID_ARGUMENT; // the window was destroyed
            continue;
        }
        const float alpha = window_interpolates(desc.window) ? static_cast<float>(s.runtime.alpha(frame_ns)) : 1.0f;
        desc.present(desc.user, alpha, frame_ns);
        frame_ns = 0;
        (void)sl_window_present(desc.window, alpha);
    }
    return SL_OK;
}

sl_result run_loop(State& s, const sl_loop_desc& desc) {
    if (desc.window.id)
        return run_window_loop(s, desc);
    const bool paced = desc.present && !desc.uncapped && sl_rate_is_valid(desc.present_rate);
    const Runtime::Pump pump = desc.pump ? Runtime::Pump{pump_loop, const_cast<sl_loop_desc*>(&desc)} : Runtime::Pump{};
    const uint64_t base = s.runtime.now();
    uint64_t present_at = base;
    while (!s.quit.load(std::memory_order_acquire)) {
        uint64_t until = UINT64_MAX;
        if (desc.present && desc.uncapped)
            until = 0;
        else if (paced)
            until = present_at;
        Runtime::Tick tick;
        bool began = false;
        const sl_result result = s.runtime.wait_event(until, pump, &tick, &began);
        if (result != SL_OK)
            return result;
        LoopScope scope;
        if (began) {
            const sl_tick_info info = to_info(tick);
            desc.tick(desc.user, &info);
            if (desc.present && !paced && !desc.uncapped)
                desc.present(desc.user, 1.0f, s.runtime.now());
            continue;
        }
        const uint64_t now = s.runtime.now();
        desc.present(desc.user, static_cast<float>(s.runtime.alpha(now)), now);
        if (paced)
            present_at = next_present(desc.present_rate, base, now);
    }
    return SL_OK;
}

void stop(State& s) {
    stop_driver(s);
    s.runtime.stop();
    input_runtime_stopped();
    if (s.deterministic)
        fs::global_file_system().set_time({}, false);
    if (s.os.load(std::memory_order_acquire)) {
        if (sl_os_is_started())
            close_os_objects(s);
        s.os.store(false, std::memory_order_release);
    }
    s.callbacks.clear();
}

} // namespace

void runtime_shutdown() { stop(state()); }

uint64_t runtime_frame_time(uint64_t host_ns) { return state().runtime.frame_time(host_ns); }

uint64_t runtime_next_partition_deadline() { return state().runtime.next_partition_deadline(); }

bool runtime_is_tick_thread() { return state().runtime.is_tick_thread(); }

bool runtime_is_unpaced_virtual() { return state().runtime.unpaced_virtual(); }

TickClock::Shown runtime_shown(uint64_t present_ns, double delay) { return state().runtime.shown(present_ns, delay); }

bool runtime_tick_fraction(uint64_t host_ns, double* out) { return state().runtime.tick_fraction(host_ns, out); }

} // namespace sonar

using namespace sonar;

extern "C" {

sl_result sl_runtime_start(const sl_runtime_desc* desc) {
    const sl_runtime_desc defaults{};
    sl_runtime_desc scratch;
    desc = desc ? SL_SIZED_READ(sl_runtime_desc, desc, &scratch) : &defaults;
    if (!desc)
        return SL_ERROR_INVALID_ARGUMENT;
    if (!sl_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    State& s = state();
    if (s.runtime.running())
        return SL_ERROR_ALREADY_INITIALIZED;
    const bool os = sl_os_is_started() != 0;
    const bool deterministic = desc->deterministic != 0;
    if (desc->tick_mode != SL_TICK_FIXED && desc->tick_mode != SL_TICK_VARIABLE)
        return SL_ERROR_INVALID_ARGUMENT;
    if (os && (sl_os_is_deterministic() != 0) != deterministic)
        return SL_ERROR_INVALID_ARGUMENT;
    // Pacing schedules virtual time on the host, and real time is the host's already.
    if (desc->paced && !deterministic)
        return SL_ERROR_INVALID_ARGUMENT;
    // A device script's steps are stamped at its retraces' virtual times.
    if (sl_rate script_rate; input_script_rate(script_rate)) {
        const sl_rate video =
            desc->video_rate.num == 0 && desc->video_rate.den == 0 ? sl_rate{60000, 1001} : desc->video_rate;
        if (!deterministic || !sl_rate_equal(script_rate, video))
            return SL_ERROR_INVALID_ARGUMENT;
    }
    Runtime::Desc rd;
    rd.tick.rate = desc->tick_rate;
    rd.tick.mode = desc->tick_mode == SL_TICK_VARIABLE ? TickClock::Mode::variable : TickClock::Mode::fixed;
    rd.tick.catch_up_limit = desc->catch_up_limit;
    rd.video_rate = desc->video_rate;
    if (deterministic) {
        // os already reads this time, and it never goes backward; otherwise each run starts from 0.
        if (!os)
            deterministic_time().set(0);
        rd.clock = virtual_clock(deterministic_time());
        rd.paced = desc->paced != 0;
    }
    rd.hooks.tick = run_tick_boundary;
    rd.hooks.tick_locked = begin_input_tick;
    rd.hooks.retrace = on_retrace;
    rd.hooks.block_begin = release_token;
    rd.hooks.block_end = acquire_token;
    rd.hooks.hold_begin = hold_cpu;
    rd.hooks.hold_end = release_cpu;
    rd.hooks.fixed_point = deliver_interrupts;
    rd.hooks.quiescent = idle_quiescent;
    rd.hooks.tick_waiting = tick_waiting;
    rd.hooks.user = &s;

    s.deterministic = deterministic;
    // Reads complete at the first boundary after their submission, at virtual time, whatever the disk took.
    if (deterministic)
        fs::global_file_system().set_time(deterministic_time().source(), true);
    if (os && !open_os_objects(s)) {
        close_os_objects(s);
        return SL_ERROR_OUT_OF_MEMORY;
    }
    s.os.store(os, std::memory_order_release);
    sl_result result = s.runtime.start(rd);
    if (result == SL_OK && os && !start_driver(s))
        result = SL_ERROR_OUT_OF_MEMORY;
    if (result != SL_OK)
        stop(s);
    return result;
}

void sl_runtime_stop(void) { stop(state()); }

int sl_runtime_is_running(void) { return state().runtime.running() ? 1 : 0; }

uint64_t sl_runtime_time_ns(void) { return state().runtime.running() ? state().runtime.now() : 0; }

sl_result sl_tick_wait(sl_tick_info* info) {
    if (in_interrupt() || t_in_loop)
        return SL_ERROR_UNSUPPORTED;
    if (info && !SL_SIZED_CHECK(sl_tick_info, info))
        return SL_ERROR_INVALID_ARGUMENT;
    Runtime::Tick tick;
    const sl_result result = state().runtime.wait_tick(&tick);
    if (result == SL_OK && info) {
        const sl_tick_info value = to_info(tick);
        SL_SIZED_WRITE(sl_tick_info, info, value);
    }
    return result;
}

uint64_t sl_tick_count(void) { return state().runtime.tick_count(); }

sl_result sl_retrace_wait(uint64_t* count) {
    if (in_interrupt() || t_in_loop)
        return SL_ERROR_UNSUPPORTED;
    State& s = state();
    if (s.os.load(std::memory_order_acquire) && on_game_thread() && !s.runtime.is_tick_thread())
        return wait_retrace_interrupt(s, count);
    const sl_result result = s.runtime.wait_retrace(nullptr);
    if (result == SL_OK && count)
        *count = sl_retrace_count();
    return result;
}

uint64_t sl_retrace_count(void) {
    const State& s = state();
    return s.os.load(std::memory_order_acquire) ? s.delivered.load(std::memory_order_acquire)
                                                : s.runtime.retrace_count();
}

sl_result sl_retrace_add_callback(sl_retrace_fn fn, void* user) {
    if (!fn)
        return SL_ERROR_INVALID_ARGUMENT;
    if (!state().runtime.running())
        return SL_ERROR_NOT_INITIALIZED;
    return state().callbacks.add(fn, user) ? SL_OK : SL_ERROR_BUSY;
}

sl_result sl_retrace_remove_callback(sl_retrace_fn fn, void* user) {
    if (!state().runtime.running())
        return SL_ERROR_NOT_INITIALIZED;
    return state().callbacks.remove(fn, user) ? SL_OK : SL_ERROR_NOT_FOUND;
}

sl_result sl_clock_set_rate(sl_rate rate) {
    if (!state().runtime.running())
        return SL_ERROR_NOT_INITIALIZED;
    return state().runtime.set_rate(rate) ? SL_OK : SL_ERROR_INVALID_ARGUMENT;
}

sl_result sl_clock_set_retraces_per_tick(uint32_t retraces) {
    if (retraces == 0)
        return SL_ERROR_INVALID_ARGUMENT;
    const sl_rate video = state().runtime.video_rate();
    if (!sl_rate_is_valid(video))
        return SL_ERROR_NOT_INITIALIZED;
    return sl_clock_set_rate(sl_rate_divide(video, retraces));
}

sl_rate sl_clock_get_rate(void) { return state().runtime.rate(); }

sl_rate sl_clock_get_video_rate(void) { return state().runtime.video_rate(); }

void sl_clock_pause(void) { state().runtime.pause(); }

void sl_clock_resume(void) { state().runtime.resume(); }

int sl_clock_is_paused(void) { return state().runtime.paused() ? 1 : 0; }

float sl_clock_alpha(uint64_t present_ns) {
    const Runtime& runtime = state().runtime;
    return runtime.running() ? static_cast<float>(runtime.alpha(present_ns)) : 1.0f;
}

uint64_t sl_tick_next_deadline_ns(void) { return state().runtime.next_tick_deadline(); }

sl_result sl_runtime_run(const sl_loop_desc* desc) {
    if (in_interrupt() || t_in_loop)
        return SL_ERROR_UNSUPPORTED;
    State& s = state();
    if (!s.runtime.running())
        return SL_ERROR_NOT_INITIALIZED;
    sl_loop_desc scratch;
    if (desc)
        desc = SL_SIZED_READ(sl_loop_desc, desc, &scratch);
    if (!desc || !desc->tick)
        return SL_ERROR_INVALID_ARGUMENT;
    if (desc->present && !desc->uncapped && !(desc->present_rate.num == 0 && desc->present_rate.den == 0) &&
        !sl_rate_is_valid(desc->present_rate))
        return SL_ERROR_INVALID_ARGUMENT;
    // Virtual time moves only to a deadline, and an uncapped loop has none to give it.
    if (desc->present && desc->uncapped && s.deterministic)
        return SL_ERROR_INVALID_ARGUMENT;
    // A window paces on the host clock, and it is the only pacing the loop has.
    if (desc->window.id) {
        sl_window_info info{};
        if (!desc->present || desc->uncapped || desc->present_rate.num || desc->present_rate.den || s.deterministic ||
            sl_window_get_info(desc->window, &info) != SL_OK)
            return SL_ERROR_INVALID_ARGUMENT;
    }
    if (s.looping.exchange(true))
        return SL_ERROR_BUSY;
    s.quit.store(false, std::memory_order_release);
    const sl_result result = run_loop(s, *desc);
    s.looping.store(false, std::memory_order_release);
    return result;
}

void sl_runtime_quit(void) { state().quit.store(true, std::memory_order_release); }

} // extern "C"
