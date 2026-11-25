// SPDX-License-Identifier: GPL-3.0-or-later
// The Dolphin SDK's video library on the runtime's retrace clock. The state is in atomics. With os the CPU token
// orders the game's calls against the retrace's interrupt, as disabling interrupts did; without os a flush that
// races a retrace on another thread lands at that retrace or the next.
#include <sonar/os.h>
#include <sonar/runtime.h>
#include <sonar/kit/vi/vi.h>
#include <sonar/base/sized.h>

#include <atomic>
#include <cstdint>

namespace {

struct State {
    std::atomic<bool> started{false};
    std::atomic<uint32_t> tv_format{SL_VI_TV_NTSC};
    std::atomic<sl_vi_retrace_callback> pre{nullptr};
    std::atomic<sl_vi_retrace_callback> post{nullptr};
    // As set, as the last flush took them, and in effect.
    std::atomic<void*> next{nullptr};
    std::atomic<int> black{0};
    std::atomic<void*> flushed_next{nullptr};
    std::atomic<int> flushed_black{0};
    std::atomic<bool> flush_pending{false};
    std::atomic<void*> current{nullptr};
    std::atomic<int> black_in_effect{0};
    // VIConfigurePan's rectangle, x in bits 0-15, y, width and height above it, once pan_set is.
    std::atomic<uint64_t> pan{0};
    std::atomic<bool> pan_set{false};
};

State& state() {
    static State s;
    return s;
}

// Everything but started, as init leaves it (black in effect) or as shutdown clears it.
void reset(State& s, uint32_t tv_format, int black) {
    s.tv_format.store(tv_format, std::memory_order_relaxed);
    s.pre.store(nullptr, std::memory_order_relaxed);
    s.post.store(nullptr, std::memory_order_relaxed);
    s.next.store(nullptr, std::memory_order_relaxed);
    s.black.store(black, std::memory_order_relaxed);
    s.flushed_next.store(nullptr, std::memory_order_relaxed);
    s.flushed_black.store(black, std::memory_order_relaxed);
    s.flush_pending.store(false, std::memory_order_relaxed);
    s.current.store(nullptr, std::memory_order_relaxed);
    s.pan_set.store(false, std::memory_order_relaxed);
    s.pan.store(0, std::memory_order_relaxed);
    s.black_in_effect.store(black, std::memory_order_release);
}

// The SDK's retrace interrupt (vi.c's __VIRetraceHandler); the runtime has counted the retrace already.
void on_retrace(void*, uint64_t retrace) {
    State& s = state();
    const auto count = static_cast<uint32_t>(retrace + 1);
    if (sl_vi_retrace_callback pre = s.pre.load(std::memory_order_acquire))
        pre(count);
    if (s.flush_pending.exchange(false, std::memory_order_acq_rel)) {
        s.current.store(s.flushed_next.load(std::memory_order_relaxed), std::memory_order_release);
        s.black_in_effect.store(s.flushed_black.load(std::memory_order_relaxed), std::memory_order_release);
    }
    if (sl_vi_retrace_callback post = s.post.load(std::memory_order_acquire))
        post(count);
}

} // namespace

sl_result sl_vi_init(const sl_vi_desc* desc) {
    if (!sl_runtime_is_running())
        return SL_ERROR_NOT_INITIALIZED;
    State& s = state();
    if (s.started.load(std::memory_order_acquire))
        return SL_ERROR_ALREADY_INITIALIZED;
    sl_vi_desc scratch;
    if (desc && !(desc = SL_SIZED_READ(sl_vi_desc, desc, &scratch)))
        return SL_ERROR_INVALID_ARGUMENT;
    const uint32_t tv_format = desc ? desc->tv_format : SL_VI_TV_NTSC;
    if (tv_format > SL_VI_TV_EURGB60)
        return SL_ERROR_INVALID_ARGUMENT;
    reset(s, tv_format, 1);
    const sl_result result = sl_retrace_add_callback(on_retrace, nullptr);
    if (result != SL_OK)
        return result;
    s.started.store(true, std::memory_order_release);
    return SL_OK;
}

void sl_vi_shutdown(void) {
    State& s = state();
    if (!s.started.exchange(false, std::memory_order_acq_rel))
        return;
    (void)sl_retrace_remove_callback(on_retrace, nullptr);
    reset(s, SL_VI_TV_NTSC, 0);
}

sl_result sl_vi_wait_for_retrace(void) { return sl_retrace_wait(nullptr); }

uint32_t sl_vi_retrace_count(void) { return static_cast<uint32_t>(sl_retrace_count()); }

sl_vi_retrace_callback sl_vi_set_pre_retrace_callback(sl_vi_retrace_callback callback) {
    return state().pre.exchange(callback, std::memory_order_acq_rel);
}

sl_vi_retrace_callback sl_vi_set_post_retrace_callback(sl_vi_retrace_callback callback) {
    return state().post.exchange(callback, std::memory_order_acq_rel);
}

void sl_vi_set_next_frame_buffer(void* frame_buffer) { state().next.store(frame_buffer, std::memory_order_release); }

void sl_vi_set_black(int black) { state().black.store(black, std::memory_order_release); }

void sl_vi_flush(void) {
    State& s = state();
    s.flushed_next.store(s.next.load(std::memory_order_acquire), std::memory_order_relaxed);
    s.flushed_black.store(s.black.load(std::memory_order_acquire), std::memory_order_relaxed);
    s.flush_pending.store(true, std::memory_order_release);
}

void* sl_vi_next_frame_buffer(void) { return state().next.load(std::memory_order_acquire); }

void* sl_vi_current_frame_buffer(void) { return state().current.load(std::memory_order_acquire); }

int sl_vi_black(void) { return state().black_in_effect.load(std::memory_order_acquire); }

uint32_t sl_vi_tv_format(void) {
    const uint32_t format = state().tv_format.load(std::memory_order_acquire);
    if (format == SL_VI_TV_DEBUG)
        return SL_VI_TV_NTSC;
    if (format == SL_VI_TV_DEBUG_PAL)
        return SL_VI_TV_PAL;
    return format;
}

void sl_vi_configure_pan(uint16_t x, uint16_t y, uint16_t width, uint16_t height) {
    State& s = state();
    s.pan.store(uint64_t{x} | uint64_t{y} << 16 | uint64_t{width} << 32 | uint64_t{height} << 48,
                std::memory_order_relaxed);
    s.pan_set.store(true, std::memory_order_release);
}

sl_result sl_vi_get_pan(sl_vi_pan* out) {
    if (!out)
        return SL_ERROR_INVALID_ARGUMENT;
    State& s = state();
    if (!s.pan_set.load(std::memory_order_acquire))
        return SL_ERROR_NOT_FOUND;
    const uint64_t pan = s.pan.load(std::memory_order_relaxed);
    out->x = static_cast<uint16_t>(pan);
    out->y = static_cast<uint16_t>(pan >> 16);
    out->width = static_cast<uint16_t>(pan >> 32);
    out->height = static_cast<uint16_t>(pan >> 48);
    return SL_OK;
}

uint32_t sl_vi_dtv_status(void) {
    sl_os_settings settings;
    sl_os_settings_get(&settings);
    return settings.component_cable == SL_OS_TOGGLE_ON ? 1u : 0u;
}
