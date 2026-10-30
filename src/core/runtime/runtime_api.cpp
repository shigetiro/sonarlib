// The C API over the library's one runtime: host or virtual time, the tick boundary's work, and the CPU token
// handoff for game threads that block in a wait.
#include "runtime/runtime.hpp"
#include "runtime/settings.hpp"

#include <sonar/fs.h>
#include <sonar/os.h>
#include <sonar/runtime.h>

namespace sonar {
namespace {

struct State {
    Runtime runtime;
    VirtualTime virtual_time;
};

State& state() {
    static State instance;
    return instance;
}

// A wait from interrupt context would block the thread it interrupted.
bool in_interrupt() { return sl_os_is_started() && sl_os_irq_active(); }

// A game thread holding the CPU token gives it up while it blocks, so the game's other threads run.
bool release_token(void*) {
    if (!sl_os_is_started() || sl_os_thread_current().id == 0)
        return false;
    sl_os_token_release();
    return true;
}

void acquire_token(void*) { sl_os_token_acquire(); }

void run_tick_boundary(void*, const Runtime::Tick&) {
    settings_apply(SL_SETTING_APPLY_TICK);
    (void)sl_fs_dispatch();
}

sl_tick_info to_info(const Runtime::Tick& tick) {
    return {tick.index, tick.sim_ns, tick.elapsed_ns, tick.wall_ns, tick.rate, tick.dropped};
}

} // namespace

void runtime_shutdown() { state().runtime.stop(); }

} // namespace sonar

using namespace sonar;

extern "C" {

sl_result sl_runtime_start(const sl_runtime_desc* desc) {
    const sl_runtime_desc defaults{};
    if (!desc)
        desc = &defaults;
    if (!sl_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    if (desc->tick_mode != SL_TICK_FIXED && desc->tick_mode != SL_TICK_VARIABLE)
        return SL_ERROR_INVALID_ARGUMENT;
    Runtime::Desc rd;
    rd.tick.rate = desc->tick_rate;
    rd.tick.mode = desc->tick_mode == SL_TICK_VARIABLE ? TickClock::Mode::variable : TickClock::Mode::fixed;
    rd.tick.catch_up_limit = desc->catch_up_limit;
    rd.video_rate = desc->video_rate;
    if (desc->deterministic) {
        // Only while stopped, so no wait still reads the old time.
        if (state().runtime.running())
            return SL_ERROR_ALREADY_INITIALIZED;
        state().virtual_time.set(0);
        rd.clock = state().virtual_time.clock();
    }
    rd.hooks.tick = run_tick_boundary;
    rd.hooks.block_begin = release_token;
    rd.hooks.block_end = acquire_token;
    return state().runtime.start(rd);
}

void sl_runtime_stop(void) { state().runtime.stop(); }

int sl_runtime_is_running(void) { return state().runtime.running() ? 1 : 0; }

uint64_t sl_runtime_time_ns(void) { return state().runtime.running() ? state().runtime.now() : 0; }

sl_result sl_tick_wait(sl_tick_info* info) {
    if (in_interrupt())
        return SL_ERROR_UNSUPPORTED;
    Runtime::Tick tick;
    const sl_result result = state().runtime.wait_tick(&tick);
    if (result == SL_OK && info)
        *info = to_info(tick);
    return result;
}

uint64_t sl_tick_count(void) { return state().runtime.tick_count(); }

sl_result sl_retrace_wait(uint64_t* count) {
    if (in_interrupt())
        return SL_ERROR_UNSUPPORTED;
    return state().runtime.wait_retrace(count);
}

uint64_t sl_retrace_count(void) { return state().runtime.retrace_count(); }

sl_result sl_retrace_add_callback(sl_retrace_fn fn, void* user) {
    if (!fn)
        return SL_ERROR_INVALID_ARGUMENT;
    if (!state().runtime.running())
        return SL_ERROR_NOT_INITIALIZED;
    return state().runtime.add_retrace_callback(fn, user) ? SL_OK : SL_ERROR_BUSY;
}

sl_result sl_retrace_remove_callback(sl_retrace_fn fn, void* user) {
    if (!state().runtime.running())
        return SL_ERROR_NOT_INITIALIZED;
    return state().runtime.remove_retrace_callback(fn, user) ? SL_OK : SL_ERROR_NOT_FOUND;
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

sl_rate sl_clock_rate(void) { return state().runtime.rate(); }

sl_rate sl_clock_video_rate(void) { return state().runtime.video_rate(); }

void sl_clock_pause(void) { state().runtime.pause(); }

void sl_clock_resume(void) { state().runtime.resume(); }

int sl_clock_is_paused(void) { return state().runtime.paused() ? 1 : 0; }

} // extern "C"
