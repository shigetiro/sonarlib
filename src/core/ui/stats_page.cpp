// SPDX-License-Identifier: GPL-3.0-or-later
// The Statistics page and its live source.
#include "mem/arena.hpp"
#include "render/dynamic_resolution.hpp"
#include "render/render.hpp"
#include "ui/graph.hpp"
#include "ui/pages.hpp"

#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>

namespace sonar::ui {
namespace {

// Copies a name into a fixed field, truncated.
template <size_t N>
void copy_name(char (&to)[N], const char* from) {
    std::snprintf(to, N, "%s", from ? from : "");
}

class HeapCollector final : public mem::ArenaVisitor {
  public:
    HeapCollector(HeapRow* out, uint32_t capacity) : out_(out), capacity_(capacity) {}

    bool arena(const mem::ArenaView& arena) override {
        arena_ = arena.name;
        return true;
    }
    bool heap(const mem::HeapView& heap) override {
        if (count_ == capacity_) {
            more_ = true;
            return false;
        }
        HeapRow& row = out_[count_++];
        copy_name(row.arena, arena_);
        copy_name(row.name, heap.name);
        row.size = heap.size;
        row.used = heap.used;
        row.high_water = heap.high_water;
        return true;
    }
    bool end() override { return true; }

    uint32_t count() const { return count_; }
    bool more() const { return more_; }

  private:
    HeapRow* out_;
    uint32_t capacity_;
    uint32_t count_ = 0;
    bool more_ = false;
    const char* arena_ = nullptr;
};

class LiveStats final : public StatsSource {
  public:
    uint32_t frame_records(sl_window window, sl_window_frame_record* out, uint32_t capacity) override {
        return window.id ? std::min(sl_window_frame_records(window, out, capacity), capacity) : 0;
    }
    void render_stats(sl_render_stats& out) override { sl_render_get_stats(&out); }
    bool target_layout(sl_target_layout& out) override { return sl_render_get_target_layout(&out) == SL_OK; }
    uint32_t heaps(HeapRow* out, uint32_t capacity, bool& more) override {
        HeapCollector collector(out, capacity);
        (void)mem::visit_arenas(collector);
        more = collector.more();
        return collector.count();
    }
    bool snap_counts(uint32_t (&out)[SL_SNAP_CAUSE_COUNT]) override {
        render::Presented presented;
        if (!render_presented(presented))
            return false;
        std::memcpy(out, presented.snap_counts, sizeof out);
        return true;
    }
};

constexpr const char* snap_names[SL_SNAP_CAUSE_COUNT] = {
    "Blended", "Unmatched", "Explicit", "Forgotten", "Camera cut", "Snap all", "Duplicate id", "Rotation", "Distance",
};

double ms(uint64_t ns) { return static_cast<double>(ns) / 1e6; }

// Bytes as KiB or MiB, into `out`.
const char* size_text(char* out, size_t capacity, uint64_t bytes) {
    const double value = static_cast<double>(bytes);
    if (bytes >= (uint64_t{1} << 20))
        std::snprintf(out, capacity, "%.1f MiB", value / (1024.0 * 1024.0));
    else
        std::snprintf(out, capacity, "%.1f KiB", value / 1024.0);
    return out;
}

// A tile: a value in the mono face, its unit and what it is.
void tile(Markup& m, const char* value, const char* unit, const char* label) {
    m.raw("<div class=\"tile\"><div><span class=\"v\">");
    m.text(value);
    m.raw("</span>");
    if (unit && unit[0]) {
        m.raw("<span class=\"u\">");
        m.text(unit);
        m.raw("</span>");
    }
    m.raw("</div><div class=\"l\">");
    m.text(label);
    m.raw("</div></div>");
}

void section(Markup& m, const char* id, const char* title) {
    m.open("div", id, "section");
    m.leaf("h2", nullptr, nullptr);
    m.text(title);
}

void empty(Markup& m, const char* text) {
    m.leaf("div", nullptr, "lines");
    m.raw("<div class=\"line\">");
    m.text(text);
    m.raw("</div>");
}

} // namespace

StatsSource& live_stats() {
    static LiveStats source;
    return source;
}

double GameRate::sample(uint64_t submitted, uint64_t at_ns) {
    // A source that began again, its clock or its count behind the last sample's, begins the samples again.
    if (count_ && (at_ns < samples_[count_ - 1].at_ns || submitted < samples_[count_ - 1].submitted))
        count_ = 0;
    if (!count_ || at_ns > samples_[count_ - 1].at_ns) {
        if (count_ == capacity) {
            for (uint32_t i = 1; i < capacity; ++i)
                samples_[i - 1] = samples_[i];
            --count_;
        }
        samples_[count_++] = Sample{submitted, at_ns};
    }
    if (count_ < 2)
        return -1.0;
    // From the oldest sample within the span, or the one before the latest when they are further apart.
    const Sample& last = samples_[count_ - 1];
    uint32_t from = count_ - 2;
    while (from > 0 && last.at_ns - samples_[from - 1].at_ns <= span_ns)
        --from;
    const Sample& first = samples_[from];
    return static_cast<double>(last.submitted - first.submitted) * 1e9 / static_cast<double>(last.at_ns - first.at_ns);
}

void StatsPage::sample(StatsSource& source, sl_window window, const uint32_t* snap_counts) {
    sampled_source_ = &source;
    window_ = window.id != 0;
    frames_ = plot_count_;
    render_ = sl_render_stats{};
    source.render_stats(render_);
    game_rate_ = -1.0;
    if (frames_) {
        uint64_t cpu = 0, interval = 0, wait = 0, worst = 0;
        uint32_t intervals = 0;
        for (uint32_t i = 0; i < frames_; ++i) {
            const sl_window_frame_record& r = records_[i];
            cpu += r.cpu_ns;
            wait += r.wait_ns;
            if (r.interval_ns) {
                interval += r.interval_ns;
                worst = r.interval_ns > worst ? r.interval_ns : worst;
                ++intervals;
            }
        }
        const sl_window_frame_record& last = records_[frames_ - 1];
        gpu_ = ms(last.gpu_ns);
        interval_ = intervals ? ms(interval) / intervals : 0.0;
        rate_ = interval_ > 0.0 ? 1000.0 / interval_ : 0.0;
        worst_interval_ = ms(worst);
        cpu_ = ms(cpu) / frames_;
        wait_ = ms(wait) / frames_;
        alpha_ = static_cast<double>(last.alpha);
        last_index_ = last.index;
        last_interval_ = ms(last.interval_ns);
        game_rate_ = game_.sample(render_.frames_submitted, last.present_ns);
    }
    layout_ = sl_target_layout{};
    layout_valid_ = render_.resolution_target_ns && source.target_layout(layout_);
    snaps_valid_ = snap_counts != nullptr;
    for (uint32_t i = 0; i < SL_SNAP_CAUSE_COUNT; ++i)
        snaps_[i] = snap_counts ? snap_counts[i] : 0;
    heap_count_ = source.heaps(heaps_, max_heaps, more_heaps_);
}

void StatsPage::write(Markup& m, StatsSource& source, sl_window window, const uint32_t* snap_counts, double now,
                      bool opened, bool hud) {
    char value[64];

    // The HUD's switch (sonar.ui.hud), the page's first stop.
    section(m, "st-hud", "Performance HUD");
    m.leaf("div", "st-hud-lines", "lines");
    m.raw("<div class=\"line\">The presented and the game's own frame rates, the frame's and the GPU's time and the "
          "picture's size, in a corner while the overlay is closed.</div>");
    m.stop("div", "st-hud-btn", hud ? "btn small" : "btn small primary", action_stop(StopKind::button, "hud", nullptr));
    m.text(hud ? "Hide the HUD" : "Show the HUD");
    m.close();

    // The graph's points, every frame.
    const uint32_t count = source.frame_records(window, records_, SL_WINDOW_FRAME_RECORDS);
    plot_count_ = count;
    uint64_t worst = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const uint64_t interval = records_[i].interval_ns;
        worst = interval > worst ? interval : worst;
        plot_[i] = static_cast<float>(ms(interval));
    }
    worst_ = static_cast<float>(ms(worst));
    if (opened || &source != sampled_source_ || now >= next_sample_ || (window.id != 0) != window_ ||
        (count == 0) != (frames_ == 0) || (snap_counts != nullptr) != snaps_valid_) {
        sample(source, window, snap_counts);
        next_sample_ = now + sample_seconds;
    }

    section(m, "st-frames", "Presented frames");
    if (frames_ == 0) {
        empty(m, window_ ? "No frames presented yet." : "No window.");
    } else {
        m.leaf("div", "st-tiles", "tiles");
        std::snprintf(value, sizeof value, "%.1f", rate_);
        tile(m, value, "fps", "Present rate");
        // The game's own frames, which the presents interpolate between.
        if (game_rate_ >= 0.0) {
            std::snprintf(value, sizeof value, "%.1f", game_rate_);
            tile(m, value, "fps", "Game rate");
        }
        std::snprintf(value, sizeof value, "%.2f", interval_);
        tile(m, value, "ms", "Present interval");
        std::snprintf(value, sizeof value, "%.2f", worst_interval_);
        tile(m, value, "ms", "Worst interval");
        std::snprintf(value, sizeof value, "%.2f", cpu_);
        tile(m, value, "ms", "CPU time");
        // The GPU's time, while the sink times its presents (the HUD or dynamic resolution wants it).
        if (gpu_ > 0.0) {
            std::snprintf(value, sizeof value, "%.2f", gpu_);
            tile(m, value, "ms", "GPU time");
        }
        std::snprintf(value, sizeof value, "%.2f", wait_);
        tile(m, value, "ms", "Limiter wait");
        std::snprintf(value, sizeof value, "%.3f", alpha_);
        tile(m, value, "", "Alpha");
        m.open("div", "st-graph-box", "graph");
        m.leaf("div", "st-legend", "legend");
        m.format("Present interval of the last %u frames, to frame %" PRIu64 ": %.2f ms last", frames_, last_index_,
                 last_interval_);
        m.leaf("sl-graph", "st-graph", nullptr);
        m.close();
    }
    m.close();

    const sl_render_stats& stats = render_;
    section(m, "st-render", "Renderer");
    m.leaf("div", "st-render-tiles", "tiles");
    std::snprintf(value, sizeof value, "%" PRIu64, stats.frames_submitted);
    tile(m, value, "", "Submitted");
    std::snprintf(value, sizeof value, "%" PRIu64, stats.frames_presented);
    tile(m, value, "", "Presented");
    std::snprintf(value, sizeof value, "%" PRIu64, stats.frames_invalid);
    tile(m, value, "", "Invalid");
    std::snprintf(value, sizeof value, "%.3f",
                  stats.frames_submitted ? ms(stats.prepare_ns) / static_cast<double>(stats.frames_submitted) : 0.0);
    tile(m, value, "ms", "Preparation");
    std::snprintf(value, sizeof value, "%u", stats.meshes);
    tile(m, value, "", "Meshes");
    std::snprintf(value, sizeof value, "%u", stats.materials);
    tile(m, value, "", "Materials");
    m.leaf("div", "st-render-lines", "lines");
    if (const char* driver = render_active_driver(); driver && driver[0])
        m.format("<div class=\"line\">Graphics backend: %s</div>", driver);
    m.format("<div class=\"line\">Problems: %" PRIu64 ", overflows: %" PRIu64 ", pending releases: %u</div>",
             stats.problems, stats.overflows, stats.pending_releases);
    m.format("<div class=\"line\">Waits for it: %" PRIu64 " presents, %.2f ms in all; %" PRIu64
             " begins, %.2f ms in all</div>",
             stats.present_waits, ms(stats.present_wait_ns), stats.begin_waits, ms(stats.begin_wait_ns));
    // Dynamic resolution, while on: the draw scale against its ceiling, the whole target's, as percentages of a
    // logical pixel.
    if (layout_valid_) {
        const sl_target_layout& layout = layout_;
        const uint32_t ceiling = render::draw_scale_ceiling(layout.width + layout.added_columns, layout.height,
                                                            layout.target_width, layout.target_height);
        m.format("<div class=\"line\">Dynamic resolution: %u%% of %u%%, GPU %.2f ms of %.2f ms, %" PRIu64 " of %" PRIu64
                 " over</div>",
                 layout.draw_scale * 100 / 16, ceiling * 100 / 16, ms(stats.gpu_present_ns),
                 ms(stats.resolution_target_ns), stats.presents_over, stats.presents_timed);
    }
    m.close();

    section(m, "st-snaps", "Snaps in the last presented frame");
    if (!snaps_valid_) {
        empty(m, "No frame resolved yet.");
    } else {
        m.leaf("div", "st-snaps-box", "box");
        m.raw("<table class=\"t\"><tr><th>Cause</th><th class=\"n\">Snaps</th></tr>");
        for (uint32_t i = 0; i < SL_SNAP_CAUSE_COUNT; ++i)
            m.format("<tr><td>%s</td><td class=\"n\">%u</td></tr>", snap_names[i], snaps_[i]);
        m.raw("</table>");
    }
    m.close();

    section(m, "st-heaps", "Heaps");
    if (heap_count_ == 0) {
        empty(m, "No heaps registered.");
    } else {
        m.leaf("div", "st-heaps-box", "box");
        m.raw("<table class=\"t\"><tr><th>Arena</th><th>Heap</th><th class=\"n\">Size</th><th class=\"n\">Used</th>"
              "<th class=\"n\">High water</th></tr>");
        for (uint32_t i = 0; i < heap_count_; ++i) {
            const HeapRow& row = heaps_[i];
            m.raw("<tr><td>");
            m.text(row.arena);
            m.raw("</td><td>");
            m.text(row.name);
            m.format("</td><td class=\"n\">%s</td>", size_text(text_, sizeof text_, row.size));
            m.format("<td class=\"n\">%s</td>", size_text(text_, sizeof text_, row.used));
            m.format("<td class=\"n\">%s</td></tr>", size_text(text_, sizeof text_, row.high_water));
        }
        m.raw("</table>");
        if (more_heaps_)
            m.format("<div class=\"line\">More heaps than the %u shown.</div>", max_heaps);
    }
    m.close();
}

void StatsPage::after(Rml::Element* body) {
    if (!body || plot_count_ == 0)
        return;
    Rml::ElementDocument* document = body->GetOwnerDocument();
    if (Rml::Element* graph = document ? document->GetElementById("st-graph") : nullptr) {
        const float top = worst_ * 1.15f;
        graph_set_points(graph, plot_, plot_count_, top > 1.0f ? top : 1.0f);
    }
}

} // namespace sonar::ui
