// SPDX-License-Identifier: GPL-3.0-or-later
// Measured runs (measure.h): the hand-over of each measured frame to the main thread, which presents and times it.
// One mutex guards the hand-over, as goldens.cpp's does: the game thread posts its frame with the runtime's time and
// the next tick's deadline, and waits; the main thread takes it, presents it at each of its display times, each
// present but the last followed by a wait for the GPU, times and counts it, and marks it done, then waits for the GPU
// to finish its last present while the game makes the next. A frame left no display time is marked done at once. A
// frame taken is always finished, so the game thread never submits another before the one it posted is done.
#include "render/render.hpp"

#include <sonar/dev/render.h>
#include <sonar/log.h>
#include <sonar/rate.h>
#include <sonar/settings.h>
#include <sonar/time.h>
#include <sonar/window.h>
#include <sonar/base/vector.hpp>
#include <sonar/dev/measure.h>
#include <sonar/render.h>
#include <sonar/runtime.h>

#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <iterator>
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
    std::condition_variable changed; // a frame posted or done, a stop, or a frame call returned

    // Under mutex.
    bool open = false;
    bool stopped = false;
    sl_result failure = SL_OK; // the first present, or wait for the GPU, that failed
    uint32_t in_frame = 0;     // sl_measure_frame calls running
    bool pending = false, taken = false, done = false;
    bool request_timed = false; // the posted frame has a game time
    uint64_t request_game_ns = 0;
    uint64_t request_at = 0;       // the runtime's time at the hand-over
    uint64_t request_deadline = 0; // the next tick's, then
    uint64_t frames = 0;
    Time game, prepare, present, gpu;
    uint64_t presents = 0, held = 0, late = 0, dropped = 0, backward = 0, pairs = 0, unexplained = 0;
    uint64_t snaps[SL_SNAP_CAUSE_COUNT] = {};
    Vector<uint64_t> scratch; // for the medians, reserved at open

    // Set at open, read by the main thread.
    sl_rate present_rate{0, 0};

    // The game thread's.
    bool started = false; // a frame was done, so the next has a game time
    uint64_t game_start = 0;

    // The main thread's.
    sl_window display{}; // sl_measure_display's virtual window; zero handle with none
    uint64_t last_prepare_ns = 0;
    bool based = false; // the first frame was handed over, at base_ns
    uint64_t base_ns = 0;
    uint64_t next_display = 0; // the index of the next display time not passed
    bool shown = false;        // a present was made, of last_serial at last_alpha
    uint64_t last_serial = 0;
    float last_alpha = 0.0f;
    render::Presented resolved; // the latest present's, from the renderer
};

Measure& measure() {
    static Measure m;
    return m;
}

// Everything open set up, released.
void reset(Measure& m) {
    m.display = {};
    m.open = m.stopped = m.pending = m.taken = m.done = m.request_timed = m.started = false;
    m.failure = SL_OK;
    m.in_frame = 0;
    m.request_game_ns = m.request_at = m.request_deadline = m.frames = m.game_start = m.last_prepare_ns = 0;
    for (Time* time : {&m.game, &m.prepare, &m.present, &m.gpu}) {
        time->values.reset();
        time->count = time->total = time->max = 0;
    }
    m.presents = m.held = m.late = m.dropped = m.backward = m.pairs = m.unexplained = 0;
    std::fill(std::begin(m.snaps), std::end(m.snaps), uint64_t{0});
    m.scratch.reset();
    m.present_rate = {0, 0};
    m.based = m.shown = false;
    m.base_ns = m.next_display = m.last_serial = 0;
    m.last_alpha = 0.0f;
    m.resolved = render::Presented{};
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

// Display time j: base_ns + sl_rate_time_ns(present_rate, j), saturating.
uint64_t display_time(const Measure& m, uint64_t j) {
    const uint64_t t = sl_rate_time_ns(m.present_rate, j);
    return t > UINT64_MAX - m.base_ns ? UINT64_MAX : m.base_ns + t;
}

// The index of the first display time at or after time_ns.
uint64_t first_display_from(const Measure& m, uint64_t time_ns) {
    if (time_ns <= m.base_ns)
        return 0;
    const uint64_t since = time_ns - m.base_ns;
    const uint64_t latest = sl_rate_count_at_ns(m.present_rate, since); // the latest at or before it
    return latest == UINT64_MAX || sl_rate_time_ns(m.present_rate, latest) == since ? latest : latest + 1;
}

// Counts a present asked for at alpha, from the resolved frame it showed; first is the frame's first present.
void count_present(Measure& m, float alpha, bool first) {
    const render::Presented& r = m.resolved;
    ++m.presents;
    if (r.alpha == 1.0f && alpha < 1.0f)
        ++m.held;
    if (m.shown && (r.serial < m.last_serial || (r.serial == m.last_serial && r.alpha < m.last_alpha)))
        ++m.backward;
    m.shown = true;
    m.last_serial = r.serial;
    m.last_alpha = r.alpha;
    if (!first || r.previous_serial == 0)
        return;
    ++m.pairs;
    for (uint32_t c = 0; c < SL_SNAP_CAUSE_COUNT; ++c)
        m.snaps[c] += r.snap_counts[c];
    m.unexplained += uint64_t{r.snap_counts[SL_SNAP_ROTATION]} + r.snap_counts[SL_SNAP_DISTANCE] +
                     r.snap_counts[SL_SNAP_DUPLICATE] + r.snap_counts[SL_SNAP_AUTO_CUT];
}

} // namespace
} // namespace sonar

using namespace sonar;

extern "C" {

sl_result sl_measure_open(const sl_measure_desc* desc) {
    if (!sl_render_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    Measure& m = measure();
    std::unique_lock lock(m.mutex);
    if (m.open)
        return SL_ERROR_ALREADY_INITIALIZED;
    uint32_t width = 0, height = 0;
    if (sl_render_get_target_size(&width, &height) == SL_ERROR_UNSUPPORTED)
        return SL_ERROR_UNSUPPORTED;
    if (!desc || desc->max_frames == 0)
        return SL_ERROR_INVALID_ARGUMENT;
    const sl_rate rate = desc->present_rate;
    if ((rate.num != 0 || rate.den != 0) && !sl_rate_is_valid(rate))
        return SL_ERROR_INVALID_ARGUMENT;
    const uint32_t max_frames = desc->max_frames;
    if (!m.game.values.reserve(max_frames) || !m.prepare.values.reserve(max_frames) ||
        !m.present.values.reserve(max_frames) || !m.gpu.values.reserve(max_frames) || !m.scratch.reserve(max_frames)) {
        reset(m);
        return SL_ERROR_OUT_OF_MEMORY;
    }
    m.present_rate = rate;
    m.open = true;
    lock.unlock();
    // A measured run draws what a player's draws once its shaders are made, whatever the host's speed: the wait on,
    // then specialized shaders, in floats as a window's are, so that open returns once the pipeline list's are made
    // and each frame waits for its own. A host measuring the general shader or GX's exact steps turns the switch
    // after.
    (void)sl_render_set_shader_wait(1);
    (void)sl_render_set_specialized_shaders(1);
    (void)sl_render_set_exact_materials(0);
    return SL_OK;
}

sl_result sl_measure_display(uint32_t width, uint32_t height) {
    Measure& m = measure();
    {
        std::lock_guard lock(m.mutex);
        if (!m.open)
            return SL_ERROR_NOT_INITIALIZED;
    }
    if (!sl_window_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    if (m.display.id)
        return SL_ERROR_ALREADY_INITIALIZED;
    constexpr uint32_t max_side = 16384;
    if (width == 0 || height == 0 || width > max_side || height > max_side)
        return SL_ERROR_INVALID_ARGUMENT;
    sl_window_desc desc{};
    desc.title = "measure";
    desc.width = width;
    desc.height = height;
    desc.flags = SL_WINDOW_VIRTUAL;
    desc.pacing = SL_WINDOW_PACING_IMMEDIATE;
    const sl_window window = sl_window_create(&desc);
    if (!window.id)
        return SL_ERROR_UNSUPPORTED;
    const sl_result result = sl_window_settings_bind(window);
    if (result != SL_OK) {
        sl_window_destroy(window);
        return result;
    }
    SL_INFO("measure", "a display of %u x %u", width, height);
    const sl_setting packs = sl_settings_find("sonar.video.texture_packs");
    (void)sl_render_set_texture_packs(packs.id && sl_settings_get_bool(packs) != 0);
    sonar::render_take_display_texture_detail();
    sonar::render_take_display_effects();
    const auto on = [](const char* key) {
        const sl_setting setting = sl_settings_find(key);
        return setting.id && sl_settings_get_bool(setting) != 0;
    };
    (void)sl_render_set_lighting((on("sonar.video.pixel_lighting") ? SL_LIGHTING_PER_PIXEL : 0u) |
                                 (on("sonar.video.made_normals") ? SL_LIGHTING_MADE_NORMALS : 0u) |
                                 (on("sonar.video.added_lights") ? SL_LIGHTING_ADDED : 0u) |
                                 (on("sonar.video.improved_effects") ? SL_LIGHTING_IMPROVED_EFFECTS : 0u));
    const sl_setting shadows = sl_settings_find("sonar.video.shadows");
    const char* const shadows_name =
        shadows.id ? sl_settings_get_choice_name(shadows, sl_settings_get_choice(shadows)) : nullptr;
    constexpr const char* shadows_names[] = {"off", "low", "medium", "high", "rays"};
    for (uint32_t i = 0; shadows_name && i < std::size(shadows_names); ++i)
        if (!std::strcmp(shadows_name, shadows_names[i]))
            (void)sl_render_set_shadows(static_cast<sl_shadows>(i));
    const sl_setting reflections = sl_settings_find("sonar.video.reflections");
    const char* const reflections_name =
        reflections.id ? sl_settings_get_choice_name(reflections, sl_settings_get_choice(reflections)) : nullptr;
    constexpr const char* reflections_names[] = {"off", "planar", "screen", "rays"};
    for (uint32_t i = 0; reflections_name && i < std::size(reflections_names); ++i)
        if (!std::strcmp(reflections_name, reflections_names[i]))
            (void)sl_render_set_reflections(static_cast<sl_reflections>(i));
    (void)sl_window_frame_begin(window);
    sonar::render_follow_display();
    m.display = window;
    return SL_OK;
}

sl_result sl_measure_frame(void) {
    const uint64_t now = sl_time_now_ns();
    // The hand-over's time and the next tick's deadline, which the game's time stands still at while it waits.
    const uint64_t at = sl_runtime_time_ns();
    const uint64_t deadline = sl_tick_next_deadline_ns();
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
    m.request_at = at;
    m.request_deadline = deadline;
    m.changed.notify_all();
    // A failed wait for the GPU fails a frame posted while it ran, which serve then leaves.
    m.changed.wait(lock, [&] { return m.done || m.failure != SL_OK || (m.stopped && !m.taken); });
    const bool done = m.done && m.failure == SL_OK; // presented, or dropped
    const sl_result result = m.failure;
    m.pending = m.taken = m.done = false;
    if (--m.in_frame == 0)
        m.changed.notify_all();
    lock.unlock();
    m.started = done;
    if (done)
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
        if (!m.pending || m.taken) {
            m.changed.wait(lock);
            continue;
        }
        // The game thread waits until the frame is done; a stop now lets its presents finish.
        m.taken = true;
        // The display times the frame takes, [from, to). At no present rate, or with no tick due, it takes none and
        // is presented once at alpha 1.
        const bool at_rate = sl_rate_is_valid(m.present_rate) != 0;
        if (at_rate && !m.based) {
            m.based = true;
            m.base_ns = m.request_at;
        }
        const bool displayed = at_rate && m.request_deadline != UINT64_MAX;
        uint64_t from = 0, to = 1;
        if (displayed) {
            from = std::max(m.next_display, first_display_from(m, m.request_at));
            m.late += from - m.next_display;
            to = std::max(from, first_display_from(m, m.request_deadline));
            m.next_display = to;
        }
        if (from == to) {
            // Dropped: the next frame blends from it, and its preparation is timed with the next frame presented.
            ++m.dropped;
            if (m.request_timed)
                m.game.add(m.request_game_ns);
            m.done = true;
            m.changed.notify_all();
            continue;
        }
        const bool timed = m.request_timed;
        const uint64_t game_ns = m.request_game_ns;
        lock.unlock();
        sl_result result = SL_OK;
        uint64_t present_ns = 0, gpu_ns = 0;
        sl_render_stats after{};
        for (uint64_t j = from; j < to; ++j) {
            const float alpha = displayed ? sl_clock_alpha(display_time(m, j)) : 1.0f;
            sl_render_stats before{};
            sl_render_get_stats(&before);
            const uint64_t start = sl_time_now_ns();
            if (m.display.id)
                (void)sl_window_frame_begin(m.display);
            result = sl_render_present(alpha);
            if (result == SL_OK && m.display.id)
                result = sl_window_present(m.display, alpha);
            const uint64_t end = sl_time_now_ns();
            sl_render_get_stats(&after);
            if (result != SL_OK)
                break;
            render_presented(m.resolved);
            const uint64_t waited =
                after.present_wait_ns - before.present_wait_ns + after.gpu_wait_ns - before.gpu_wait_ns;
            const uint64_t took = end - start;
            present_ns += took > waited ? took - waited : 0;
            lock.lock();
            count_present(m, alpha, j == from);
            lock.unlock();
            if (j + 1 == to)
                break;
            // The GPU's time for this present, before the next while the game thread still waits.
            uint64_t ns = 0;
            result = sl_render_wait_gpu(&ns);
            if (result != SL_OK)
                break;
            gpu_ns += ns;
        }
        lock.lock();
        if (result != SL_OK) {
            m.failure = result;
            m.done = true;
            m.changed.notify_all();
            continue;
        }
        if (timed)
            m.game.add(game_ns);
        if (m.frames > 0)
            m.prepare.add(after.prepare_ns - m.last_prepare_ns);
        m.present.add(present_ns);
        m.last_prepare_ns = after.prepare_ns;
        ++m.frames;
        m.done = true;
        m.changed.notify_all();
        // The GPU's time for the last present, while the game makes the next frame: the next present then begins
        // with none unfinished.
        lock.unlock();
        uint64_t ns = 0;
        const sl_result waited = sl_render_wait_gpu(&ns);
        lock.lock();
        if (waited == SL_OK) {
            m.gpu.add(gpu_ns + ns);
        } else {
            m.failure = waited;
            m.changed.notify_all();
        }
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
    out->presents = m.presents;
    out->held = m.held;
    out->late = m.late;
    out->dropped = m.dropped;
    out->backward = m.backward;
    out->pairs = m.pairs;
    std::copy(std::begin(m.snaps), std::end(m.snaps), out->snaps);
    out->unexplained = m.unexplained;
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
    const sl_window display = m.display;
    reset(m);
    lock.unlock();
    if (display.id)
        sl_window_destroy(display);
    // The wait open turned on; the switch stays.
    (void)sl_render_set_shader_wait(0);
}

} // extern "C"
