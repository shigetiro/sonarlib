// Measured runs (measure.h): the hand-off of each measured frame to the main thread, which presents and times it.
// One mutex guards the hand-off, as goldens.cpp's does: the game thread posts its frame and waits, the main thread
// takes it, presents, times it and marks it done, then waits for the GPU to finish it while the game makes the next.
// A frame taken is always finished, so the game thread never submits another before the one it posted is presented.
#include <sonar/base/time.h>
#include <sonar/base/vector.hpp>
#include <sonar/measure.h>
#include <sonar/render.h>

#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <mutex>

namespace sonar {
namespace {

struct Time {
    Vector<uint64_t> values; // the first max_frames, reserved at open
    uint64_t count = 0, total = 0, max = 0;

    void add(uint64_t ns) {
        if (values.size() < values.capacity())
            (void)values.push_back(ns); // reserved
        ++count;
        total += ns;
        max = std::max(max, ns);
    }
};

struct Measure {
    std::mutex mutex;
    std::condition_variable changed; // a frame posted or presented, a stop, or a frame call returned

    // Under mutex.
    bool open = false;
    bool stopped = false;
    sl_result failure = SL_OK; // the first present, or wait for the GPU, that failed
    uint32_t in_frame = 0;     // sl_measure_frame calls running
    bool pending = false, taken = false, done = false;
    bool request_timed = false; // the posted frame has a game time
    uint64_t request_game_ns = 0;
    uint64_t frames = 0;
    Time game, prepare, present, gpu;
    Vector<uint64_t> scratch; // for the medians, reserved at open

    // The game thread's.
    bool started = false; // a frame was presented, so the next has a game time
    uint64_t game_start = 0;

    // The main thread's.
    uint64_t last_prepare_ns = 0;
};

Measure& measure() {
    static Measure m;
    return m;
}

// Everything open set up, released.
void reset(Measure& m) {
    m.open = m.stopped = m.pending = m.taken = m.done = m.request_timed = m.started = false;
    m.failure = SL_OK;
    m.in_frame = 0;
    m.request_game_ns = m.frames = m.game_start = m.last_prepare_ns = 0;
    for (Time* time : {&m.game, &m.prepare, &m.present, &m.gpu}) {
        time->values.reset();
        time->count = time->total = time->max = 0;
    }
    m.scratch.reset();
}

sl_measure_time summary(Measure& m, const Time& time) {
    sl_measure_time out{time.count, time.total, 0, time.max};
    if (!time.values.empty()) {
        (void)m.scratch.resize(time.values.size()); // reserved for max_frames
        std::copy(time.values.begin(), time.values.end(), m.scratch.begin());
        uint64_t* middle = m.scratch.data() + (m.scratch.size() - 1) / 2;
        std::nth_element(m.scratch.begin(), middle, m.scratch.end());
        out.median_ns = *middle;
    }
    return out;
}

} // namespace
} // namespace sonar

using namespace sonar;

extern "C" {

sl_result sl_measure_open(uint32_t max_frames) {
    if (!sl_render_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    Measure& m = measure();
    std::lock_guard lock(m.mutex);
    if (m.open)
        return SL_ERROR_ALREADY_INITIALIZED;
    uint32_t width = 0, height = 0;
    if (sl_render_get_target_size(&width, &height) == SL_ERROR_UNSUPPORTED)
        return SL_ERROR_UNSUPPORTED;
    if (max_frames == 0)
        return SL_ERROR_INVALID_ARGUMENT;
    if (!m.game.values.reserve(max_frames) || !m.prepare.values.reserve(max_frames) ||
        !m.present.values.reserve(max_frames) || !m.gpu.values.reserve(max_frames) || !m.scratch.reserve(max_frames)) {
        reset(m);
        return SL_ERROR_OUT_OF_MEMORY;
    }
    m.open = true;
    return SL_OK;
}

sl_result sl_measure_frame(void) {
    const uint64_t now = sl_time_now_ns();
    Measure& m = measure();
    std::unique_lock lock(m.mutex);
    if (!m.open)
        return SL_ERROR_NOT_INITIALIZED;
    if (m.failure != SL_OK)
        return m.failure;
    if (m.stopped)
        return SL_OK;
    ++m.in_frame;
    m.pending = true;
    m.taken = m.done = false;
    m.request_timed = m.started;
    m.request_game_ns = m.started ? now - m.game_start : 0;
    m.changed.notify_all();
    // A failed wait for the GPU fails a frame posted while it ran, which serve then leaves.
    m.changed.wait(lock, [&] { return m.done || m.failure != SL_OK || (m.stopped && !m.taken); });
    const bool presented = m.done && m.failure == SL_OK;
    const sl_result result = m.failure;
    m.pending = m.taken = m.done = false;
    if (--m.in_frame == 0)
        m.changed.notify_all();
    lock.unlock();
    m.started = presented;
    if (presented)
        m.game_start = sl_time_now_ns();
    return result;
}

sl_result sl_measure_serve(void) {
    Measure& m = measure();
    std::unique_lock lock(m.mutex);
    if (!m.open)
        return SL_ERROR_NOT_INITIALIZED;
    for (;;) {
        if (m.failure != SL_OK)
            return m.failure;
        if (m.stopped)
            return SL_OK;
        if (m.pending && !m.taken) {
            m.taken = true;
            // The game thread waits until the frame is done.
            lock.unlock();
            sl_render_stats before{}, after{};
            sl_render_get_stats(&before);
            const uint64_t start = sl_time_now_ns();
            const sl_result result = sl_render_present(1.0f, nullptr);
            const uint64_t end = sl_time_now_ns();
            sl_render_get_stats(&after);
            lock.lock();
            if (result == SL_OK) {
                const uint64_t waited =
                    after.present_wait_ns - before.present_wait_ns + after.gpu_wait_ns - before.gpu_wait_ns;
                const uint64_t took = end - start;
                if (m.request_timed)
                    m.game.add(m.request_game_ns);
                if (m.frames > 0)
                    m.prepare.add(after.prepare_ns - m.last_prepare_ns);
                m.present.add(took > waited ? took - waited : 0);
                m.last_prepare_ns = after.prepare_ns;
                ++m.frames;
            } else {
                m.failure = result;
            }
            m.done = true;
            m.changed.notify_all();
            if (result != SL_OK)
                continue;
            // The GPU's time for the frame, while the game makes the next: the next present then begins with none
            // unfinished.
            lock.unlock();
            uint64_t gpu_ns = 0;
            const sl_result waited = sl_render_wait_gpu(&gpu_ns);
            lock.lock();
            if (waited == SL_OK) {
                m.gpu.add(gpu_ns);
            } else {
                m.failure = waited;
                m.changed.notify_all();
            }
            continue;
        }
        m.changed.wait(lock);
    }
}

void sl_measure_stop(void) {
    Measure& m = measure();
    std::lock_guard lock(m.mutex);
    if (!m.open)
        return;
    m.stopped = true;
    m.changed.notify_all();
}

sl_result sl_measure_get_stats(sl_measure_stats* out) {
    Measure& m = measure();
    std::lock_guard lock(m.mutex);
    if (!m.open)
        return SL_ERROR_NOT_INITIALIZED;
    if (!out)
        return SL_ERROR_INVALID_ARGUMENT;
    out->frames = m.frames;
    out->game = summary(m, m.game);
    out->prepare = summary(m, m.prepare);
    out->present = summary(m, m.present);
    out->gpu = summary(m, m.gpu);
    return SL_OK;
}

void sl_measure_close(void) {
    Measure& m = measure();
    std::unique_lock lock(m.mutex);
    if (!m.open)
        return;
    m.stopped = true;
    m.changed.notify_all();
    m.changed.wait(lock, [&] { return m.in_frame == 0; });
    reset(m);
}

} // extern "C"
