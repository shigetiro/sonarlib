// The Statistics page and its live source.
#include "mem/arena.hpp"
#include "render/dynamic_resolution.hpp"
#include "ui/pages.hpp"

#include <imgui.h>

#include <cfloat>
#include <cinttypes>
#include <cstdio>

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
    uint32_t frame_records(sl_window window, sl_frame_record* out, uint32_t capacity) override {
        return window.id ? sl_window_frame_records(window, out, capacity) : 0;
    }
    void render_stats(sl_render_stats& out) override { sl_render_get_stats(&out); }
    bool target_layout(sl_target_layout& out) override { return sl_render_get_target_layout(&out) == SL_OK; }
    uint32_t heaps(HeapRow* out, uint32_t capacity, bool& more) override {
        HeapCollector collector(out, capacity);
        (void)mem::visit_arenas(collector);
        more = collector.more();
        return collector.count();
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

} // namespace

StatsSource& live_stats() {
    static LiveStats source;
    return source;
}

void StatsPage::draw(StatsSource& source, sl_window window, const uint32_t* snap_counts) {
    ImGui::SeparatorText("Presented frames");
    const uint32_t count = source.frame_records(window, records_, SL_WINDOW_FRAME_RECORDS);
    if (count == 0) {
        ImGui::TextDisabled(window.id ? "No frames presented yet." : "No window.");
    } else {
        uint64_t cpu = 0, interval = 0, wait = 0, worst = 0;
        uint32_t intervals = 0;
        for (uint32_t i = 0; i < count; ++i) {
            const sl_frame_record& r = records_[i];
            cpu += r.cpu_ns;
            wait += r.wait_ns;
            if (r.interval_ns) {
                interval += r.interval_ns;
                worst = r.interval_ns > worst ? r.interval_ns : worst;
                ++intervals;
            }
            plot_[i] = static_cast<float>(ms(r.interval_ns));
        }
        const sl_frame_record& last = records_[count - 1];
        const double average_interval = intervals ? ms(interval) / intervals : 0.0;
        ImGui::Text("Frame %" PRIu64 ", the last %u shown", last.index, count);
        ImGui::Text("CPU time: %.2f ms average, %.2f ms last", ms(cpu) / count, ms(last.cpu_ns));
        ImGui::Text("Present interval: %.2f ms average (%.1f fps), %.2f ms worst", average_interval,
                    average_interval > 0.0 ? 1000.0 / average_interval : 0.0, ms(worst));
        ImGui::Text("Limiter wait: %.2f ms average, %.2f ms last", ms(wait) / count, ms(last.wait_ns));
        ImGui::Text("Alpha: %.3f last", static_cast<double>(last.alpha));
        std::snprintf(text_, sizeof text_, "interval, %.2f ms last", ms(last.interval_ns));
        ImGui::PlotLines("##intervals", plot_, static_cast<int>(count), 0, text_, 0.0f, FLT_MAX,
                         ImVec2(-FLT_MIN, 64.0f));
    }

    ImGui::SeparatorText("Renderer");
    sl_render_stats stats{};
    source.render_stats(stats);
    ImGui::Text("Frames: %" PRIu64 " submitted, %" PRIu64 " presented, %" PRIu64 " invalid", stats.frames_submitted,
                stats.frames_presented, stats.frames_invalid);
    ImGui::Text("Problems: %" PRIu64 ", overflows: %" PRIu64, stats.problems, stats.overflows);
    ImGui::Text("Meshes: %u, materials: %u, pending releases: %u", stats.meshes, stats.materials,
                stats.pending_releases);
    ImGui::Text("Preparation: %.3f ms a frame on average",
                stats.frames_submitted ? ms(stats.prepare_ns) / static_cast<double>(stats.frames_submitted) : 0.0);
    ImGui::Text("Waits for it: %" PRIu64 " presents, %.2f ms in all; %" PRIu64 " begins, %.2f ms in all",
                stats.present_waits, ms(stats.present_wait_ns), stats.begin_waits, ms(stats.begin_wait_ns));
    // Dynamic resolution, while on: the draw scale against its ceiling, the whole target's, as percentages of a
    // logical pixel.
    sl_target_layout layout{};
    if (stats.resolution_target_ns && source.target_layout(layout)) {
        const uint32_t ceiling = render::draw_scale_ceiling(layout.width + layout.added_columns, layout.height,
                                                            layout.target_width, layout.target_height);
        ImGui::Text("Dynamic resolution: %u%% of %u%%, GPU %.2f ms of %.2f ms, %" PRIu64 " of %" PRIu64 " over",
                    layout.draw_scale * 100 / 16, ceiling * 100 / 16, ms(stats.gpu_present_ns),
                    ms(stats.resolution_target_ns), stats.presents_over, stats.presents_timed);
    }

    ImGui::SeparatorText("Snaps in the last presented frame");
    if (!snap_counts) {
        ImGui::TextDisabled("No frame resolved yet.");
    } else if (ImGui::BeginTable("snaps", 2, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
        for (uint32_t i = 0; i < SL_SNAP_CAUSE_COUNT; ++i) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(snap_names[i]);
            ImGui::TableNextColumn();
            ImGui::Text("%u", snap_counts[i]);
        }
        ImGui::EndTable();
    }

    ImGui::SeparatorText("Heaps");
    bool more = false;
    const uint32_t heaps = source.heaps(heaps_, SL_UI_MAX_HEAPS, more);
    if (heaps == 0) {
        ImGui::TextDisabled("No heaps registered.");
    } else if (ImGui::BeginTable("heaps", 5, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("Arena");
        ImGui::TableSetupColumn("Heap");
        ImGui::TableSetupColumn("Size");
        ImGui::TableSetupColumn("Used");
        ImGui::TableSetupColumn("High water");
        ImGui::TableHeadersRow();
        for (uint32_t i = 0; i < heaps; ++i) {
            const HeapRow& row = heaps_[i];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(row.arena);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(row.name);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(size_text(text_, sizeof text_, row.size));
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(size_text(text_, sizeof text_, row.used));
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(size_text(text_, sizeof text_, row.high_water));
        }
        ImGui::EndTable();
    }
    if (more)
        ImGui::TextDisabled("More heaps than the %d shown.", SL_UI_MAX_HEAPS);
}

} // namespace sonar::ui
