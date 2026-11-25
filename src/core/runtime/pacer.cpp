// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime/pacer.hpp"

#include <algorithm>

namespace sonar {

Pacer::Plan Pacer::plan(sl_window_pacing mode, uint32_t swaps, sl_rate limit, sl_rate refresh) {
    const sl_rate display = sl_rate_is_valid(refresh) ? refresh : sl_rate{60, 1};
    const auto has = [swaps](uint32_t swap) { return (swaps & swap) != 0; };
    // The swap mode that waits least, for modes that pace with the limiter or not at all.
    const uint32_t fastest = has(swap_immediate) ? swap_immediate
                             : has(swap_mailbox) ? swap_mailbox
                             : has(swap_fifo)    ? swap_fifo
                                                 : swap_immediate;
    switch (mode) {
    case SL_WINDOW_PACING_MAILBOX:
        if (has(swap_mailbox))
            return {swap_mailbox, {0, 0}, display};
        return {has(swap_fifo) ? swap_fifo : swap_immediate, display, display};
    case SL_WINDOW_PACING_IMMEDIATE: return {fastest, {0, 0}, display};
    case SL_WINDOW_PACING_LIMITER: return {fastest, sl_rate_is_valid(limit) ? limit : display, display};
    case SL_WINDOW_PACING_VSYNC:
    default:
        if (has(swap_fifo))
            return {swap_fifo, {0, 0}, display};
        return {has(swap_mailbox) ? swap_mailbox : swap_immediate, display, display};
    }
}

uint64_t Pacer::frame_ns(const Plan& plan, sl_rate refresh, sl_rate ticks) {
    const sl_rate display = sl_rate_is_valid(refresh) ? refresh : sl_rate{60, 1};
    const uint64_t frame = sl_rate_period_ns(sl_rate_is_valid(plan.limit) ? plan.limit : display);
    return sl_rate_is_valid(ticks) ? std::max(frame, sl_rate_period_ns(ticks)) : frame;
}

void Pacer::set_plan(const Plan& plan) {
    if (!sl_rate_equal(plan.limit, plan_.limit) || sl_rate_is_valid(plan.limit) != sl_rate_is_valid(plan_.limit))
        started_ = false;
    plan_ = plan;
}

uint64_t Pacer::wait_for_present(uint64_t now) {
    uint64_t due = now;
    if (sl_rate_is_valid(plan_.limit)) {
        if (!started_) {
            started_ = true;
            anchor_ = now;
            scheduled_ = 0;
        }
        due = anchor_ + sl_rate_time_ns(plan_.limit, scheduled_);
        // More than a period late: begin a new schedule here rather than rush frames out to catch up.
        if (now > due && now - due > sl_rate_period_ns(plan_.limit)) {
            anchor_ = now;
            scheduled_ = 0;
            due = now;
        }
        ++scheduled_;
    }
    // The last frame waited for no swap: hold this one to the display's rate, under a faster limiter too.
    if (unshown_) {
        const sl_rate refresh = sl_rate_is_valid(plan_.refresh) ? plan_.refresh : sl_rate{60, 1};
        due = std::max(due, begin_ns_ + sl_rate_period_ns(refresh));
    }
    uint64_t begin = now;
    wait_ns_ = 0;
    if (due > now) {
        clock_.sleep_until(clock_.sleep_user, due);
        begin = std::max(clock_.now(), due);
        wait_ns_ = begin - now;
    }
    begun_ = true;
    begin_ns_ = begin;
    return begin;
}

void Pacer::presented(uint64_t submit_ns, uint64_t present_ns, float alpha, bool shown, uint64_t gpu_ns) {
    if (!begun_) {
        begin_ns_ = submit_ns;
        wait_ns_ = 0;
    }
    begun_ = false;
    sl_window_frame_record& r = records_[frames_ % SL_WINDOW_FRAME_RECORDS];
    r = sl_window_frame_record{};
    r.index = frames_;
    r.start_ns = begin_ns_;
    r.present_ns = present_ns;
    r.cpu_ns = submit_ns > begin_ns_ ? submit_ns - begin_ns_ : 0;
    r.gpu_ns = gpu_ns;
    r.interval_ns = frames_ && present_ns > last_present_ns_ ? present_ns - last_present_ns_ : 0;
    r.wait_ns = wait_ns_;
    r.alpha = alpha;
    last_present_ns_ = present_ns;
    unshown_ = !shown;
    ++frames_;
}

uint32_t Pacer::records(sl_window_frame_record* out, uint32_t cap) const {
    const uint64_t held = std::min<uint64_t>(frames_, SL_WINDOW_FRAME_RECORDS);
    const uint64_t count = out ? std::min<uint64_t>(held, cap) : 0;
    const uint64_t first = frames_ - count;
    for (uint64_t i = 0; i < count; ++i)
        out[i] = records_[(first + i) % SL_WINDOW_FRAME_RECORDS];
    return static_cast<uint32_t>(held);
}

} // namespace sonar
