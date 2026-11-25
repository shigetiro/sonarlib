// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/gpu_clock.hpp"

#include "render/dynamic_resolution.hpp"

#include <gpu/device.hpp>
#include <sonar/base/time.h>

namespace sonar::render {

bool GpuClock::start() {
    if (jobs_.running())
        return true;
    // The thread's state, before it exists.
    prev_end_ = 0;
    draw_present_ = 0;
    draw_ns_ = 0;
    draw_gap_ = true;
    window_present_ = 0;
    refused_ = false;
    // One worker runs the closes one at a time, in the order queued; the queue holds more than may be pending, so
    // a close never runs on the main thread.
    if (!jobs_.start(1, capacity * 2))
        return false;
    if (jobs_.worker_count() != 1) {
        jobs_.stop();
        return false;
    }
    return true;
}

void GpuClock::stop() {
    if (jobs_.running())
        jobs_.stop(); // runs what is queued, each polling its fence
    for (; used_; --used_, head_ = (head_ + 1) % capacity) {
        Slot& slot = slots_[head_];
        device_.release(slot.close.fence);
        slot.state.store(state_free, std::memory_order_relaxed);
        slot.found = 0;
    }
    head_ = 0;
}

bool GpuClock::open() {
    if (jobs_.running() && used_ < capacity)
        return true;
    refused_ = true;
    return false;
}

void GpuClock::close(const Close& close) {
    if (!close.fence || !jobs_.running() || used_ == capacity) {
        refused_ = true;
        if (close.fence)
            device_.release(close.fence);
        return;
    }
    Slot& slot = slots_[(head_ + used_) % capacity];
    ++used_;
    slot.close = close;
    slot.after_gap = refused_;
    slot.reports = false;
    slot.found = 0;
    slot.clock = this;
    refused_ = false;
    slot.state.store(state_queued, std::memory_order_relaxed);
    jobs_.submit(group_, &GpuClock::run, &slot);
}

uint32_t GpuClock::take(Report* out, uint32_t cap) {
    ++takes_;
    // The fences found done at the take before: SDL has cleaned up their command buffers at a submit since.
    while (used_ && slots_[head_].found && slots_[head_].found < takes_) {
        Slot& slot = slots_[head_];
        device_.release(slot.close.fence);
        slot.close.fence = nullptr;
        slot.found = 0;
        slot.state.store(state_free, std::memory_order_relaxed);
        head_ = (head_ + 1) % capacity;
        --used_;
    }
    uint32_t count = 0;
    for (uint32_t i = 0; i < used_; ++i) {
        Slot& slot = slots_[(head_ + i) % capacity];
        if (slot.found)
            continue;
        if (slot.state.load(std::memory_order_acquire) != state_done)
            break; // the thread times them in order
        slot.found = takes_;
        if (slot.reports && count < cap)
            out[count++] = slot.report;
    }
    return count;
}

void GpuClock::run(void* p) {
    Slot& slot = *static_cast<Slot*>(p);
    slot.clock->time(slot);
    slot.state.store(state_done, std::memory_order_release);
}

void GpuClock::time(Slot& slot) {
    const Close& c = slot.close;
    bool waited = true;
    const uint64_t end = poll(c.fence, c.target, waited);
    const uint64_t span = span_ns(c.start, prev_end_, end);
    prev_end_ = end;
    slot.reports = false;
    if (!c.window) {
        draw_present_ = c.present;
        draw_ns_ = span;
        draw_gap_ = !waited || slot.after_gap;
        if (!c.followed) {
            slot.report = {c.present, span, c.target, c.scale, c.ceiling, draw_gap_};
            slot.reports = true;
        }
        return;
    }
    if (!c.followed || c.present == window_present_)
        return; // a window close of a present not followed, or a second of one: its span is passed over
    window_present_ = c.present;
    const bool gap = !waited || slot.after_gap || draw_gap_ || draw_present_ != c.present;
    slot.report = {c.present, present_ns(draw_ns_, span, c.target), c.target, c.scale, c.ceiling, gap};
    slot.reports = true;
}

uint64_t GpuClock::poll(gpu::Fence* fence, uint64_t target, bool& ok) {
    ok = true;
    const uint64_t first = sl_time_now_ns();
    if (device_.signaled(fence))
        return first; // done before the thread looked
    const uint64_t interval = poll_interval_ns(target), span = poll_span_ns(target);
    for (uint64_t before = first;;) {
        sl_time_sleep_ns(interval);
        const uint64_t now = sl_time_now_ns();
        if (device_.signaled(fence))
            return signaled_ns(before, now);
        if (now - first >= span)
            break;
        before = now;
    }
    ok = device_.wait(fence); // long, or lost: a lost device's wait fails
    return sl_time_now_ns();
}

} // namespace sonar::render
