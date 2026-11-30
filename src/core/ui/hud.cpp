// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/hud.hpp"

#include <sonar/settings.h>

#include <cstdio>

namespace sonar::ui {
namespace {

constexpr uint64_t window_ns = 500'000'000; // the frames averaged: those presented in the last half second

double ms(uint64_t ns) { return static_cast<double>(ns) / 1e6; }

// The antialiasing's label: the post filter's, else multisampling's, else none.
const char* edges(char* out, size_t size) {
    const sl_setting aa = sl_settings_find("sonar.video.antialiasing");
    if (aa.id)
        if (const uint32_t choice = sl_settings_get_choice(aa); choice != 0)
            if (const char* label = sl_settings_get_choice_label(aa, choice))
                return label;
    const sl_setting msaa = sl_settings_find("sonar.video.msaa");
    if (msaa.id)
        if (const uint32_t choice = sl_settings_get_choice(msaa); choice != 0)
            if (const char* label = sl_settings_get_choice_label(msaa, choice)) {
                std::snprintf(out, size, "MSAA %s", label);
                return out;
            }
    return "No AA";
}

} // namespace

void Hud::write(StatsSource& source, sl_window window, char* out, size_t size) {
    if (!size)
        return;
    out[0] = '\0';
    size_t used = 0;
    const auto put = [&](const char* format, auto... args) {
        if (used >= size)
            return;
        int n = 0;
        if constexpr (sizeof...(args) == 0) // text alone, through "%s" (-Wformat-security)
            n = std::snprintf(out + used, size - used, "%s", format);
        else
            n = std::snprintf(out + used, size - used, format, args...);
        used = n < 0 ? size : used + static_cast<size_t>(n);
    };

    // The frames presented in the last half second before the latest.
    const uint32_t count = window.id ? source.frame_records(window, records_, SL_WINDOW_FRAME_RECORDS) : 0;
    uint64_t interval = 0;
    uint32_t intervals = 0;
    uint64_t gpu_sum = 0;
    uint32_t gpus = 0;
    if (count) {
        const uint64_t last = records_[count - 1].present_ns;
        for (uint32_t i = count; i-- > 0;) {
            const sl_window_frame_record& r = records_[i];
            if (last - r.present_ns > window_ns)
                break;
            if (r.interval_ns) {
                interval += r.interval_ns;
                ++intervals;
            }
            if (r.gpu_ns) { // a fence-timed present is coarse alone (render/gpu_clock.hpp): averaged too
                gpu_sum += r.gpu_ns;
                ++gpus;
            }
        }
    }
    const uint64_t gpu = gpus ? gpu_sum / gpus : 0;
    const double frame_ms = intervals ? ms(interval) / intervals : 0.0;
    if (frame_ms > 0.0)
        put("<div class=\"line\"><b>%.0f</b> fps · %.2f ms</div>", 1000.0 / frame_ms, frame_ms);
    else
        put("<div class=\"line\"><b>–</b> fps</div>");
    if (gpu && frame_ms > 0.0 && gpu < 100'000) // under 0.1 ms, in microseconds, not 0.00 ms
        put("<div class=\"line\">GPU %.0f µs · %.1f%%</div>", static_cast<double>(gpu) / 1e3,
            ms(gpu) / frame_ms * 100.0);
    else if (gpu && frame_ms > 0.0)
        put("<div class=\"line\">GPU %.2f ms · %.1f%%</div>", ms(gpu), ms(gpu) / frame_ms * 100.0);
    else
        put("<div class=\"line\">GPU –</div>");
    // The game's own frames, which the presents interpolate between.
    if (count) {
        sl_render_stats stats{};
        source.render_stats(stats);
        const double game = game_.sample(stats.frames_submitted, records_[count - 1].present_ns);
        if (game >= 0.0)
            put("<div class=\"line\">Game %.0f fps</div>", game);
    }

    sl_target_layout layout{};
    if (source.target_layout(layout) && layout.target_width) {
        char scale[16];
        if (layout.draw_scale % 16 == 0)
            std::snprintf(scale, sizeof scale, "%u×", layout.draw_scale / 16);
        else
            std::snprintf(scale, sizeof scale, "%.2f×", layout.draw_scale / 16.0);
        char label[48];
        put("<div class=\"line\">%u×%u · %s · %s</div>", layout.target_width, layout.target_height, scale,
            edges(label, sizeof label));
    }
}

} // namespace sonar::ui
