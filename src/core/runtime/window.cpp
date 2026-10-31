#include "runtime/window.hpp"

#include "input/input.hpp"
#include "runtime/settings.hpp"

#include <platform/platform.hpp>

#include <sonar/base/log.h>
#include <sonar/base/time.h>
#include <sonar/runtime.h>

#include <algorithm>
#include <cstring>

namespace sonar {
namespace {

constexpr const char* log_module = "window";

static_assert(Pacer::swap_fifo == platform::swap_fifo && Pacer::swap_mailbox == platform::swap_mailbox &&
                  Pacer::swap_immediate == platform::swap_immediate,
              "the presenter and the platform number swap modes alike");

// Events taken from the platform per poll, and the most polls per pump: a pump always ends, even under a flood.
constexpr uint32_t poll_batch = 32;
constexpr uint32_t max_polls = 64;
// A virtual window's largest side: the largest 2D texture GPUs guarantee.
constexpr uint32_t max_virtual_size = 16384;

platform::WindowMode to_platform(sl_window_mode mode) {
    switch (mode) {
    case SL_WINDOW_BORDERLESS: return platform::WindowMode::borderless;
    case SL_WINDOW_EXCLUSIVE: return platform::WindowMode::exclusive;
    case SL_WINDOW_WINDOWED:
    default: return platform::WindowMode::windowed;
    }
}

sl_window_mode from_platform(platform::WindowMode mode) {
    switch (mode) {
    case platform::WindowMode::borderless: return SL_WINDOW_BORDERLESS;
    case platform::WindowMode::exclusive: return SL_WINDOW_EXCLUSIVE;
    case platform::WindowMode::windowed:
    default: return SL_WINDOW_WINDOWED;
    }
}

bool valid_mode(sl_window_mode mode) {
    return mode == SL_WINDOW_WINDOWED || mode == SL_WINDOW_BORDERLESS || mode == SL_WINDOW_EXCLUSIVE;
}

bool valid_pacing(sl_pacing pacing) {
    return pacing == SL_PACING_VSYNC || pacing == SL_PACING_MAILBOX || pacing == SL_PACING_IMMEDIATE ||
           pacing == SL_PACING_LIMITER;
}

// A limit is a rate or {0, 0}.
bool valid_limit(sl_rate rate) { return sl_rate_is_valid(rate) || (rate.num == 0 && rate.den == 0); }

// Host clock times become the runtime's: each keeps its age as of host_now, measured back from rt_now.
struct TimeMap {
    uint64_t host_now;
    uint64_t rt_now;

    static TimeMap now() {
        const uint64_t host = sl_time_now_ns();
        return {host, sl_runtime_is_running() ? sl_runtime_time_ns() : host};
    }
    uint64_t operator()(uint64_t host_ns) const {
        const uint64_t age = host_now - std::min(host_ns, host_now);
        return rt_now - std::min(age, rt_now);
    }
};

} // namespace

// ---- The surface target ---------------------------------------------------------------------------------------------

void WindowSystem::SurfaceTarget::reset() {
    modes_ = window_ ? platform::surface_swap_modes(window_) : Pacer::swap_immediate;
}

bool WindowSystem::SurfaceTarget::set_swap(uint32_t swap) {
    return window_ ? platform::surface_set_swap(window_, swap) : swap == Pacer::swap_immediate;
}

bool WindowSystem::SurfaceTarget::present() { return window_ ? platform::surface_present(window_) : true; }

// ---- Lifetime -------------------------------------------------------------------------------------------------------

sl_result WindowSystem::init(const sl_window_init_desc& desc) {
    const sl_result result = platform::init(desc.video_driver);
    if (result != SL_OK)
        return result;
    initialized_ = true;
    quit_ = false;
    // Input that is already running gets the devices at the first pump.
    input_generation_ = 0;
    return SL_OK;
}

void WindowSystem::shutdown() {
    if (!initialized_)
        return;
    const uint64_t now = TimeMap::now().rt_now;
    for (Device& d : devices_) {
        if (d.backend_id && d.input.id)
            sl_input_device_remove(d.input, now);
        d = Device{};
    }
    windows_.for_each([](uint32_t, Window& w) {
        w.swapchain.detach();
        if (!w.is_virtual)
            platform::destroy_window(w.id);
    });
    windows_.clear();
    platform::shutdown();
    default_gpu_ = image_device_ = nullptr;
    image_ = nullptr;
    overlay_ = nullptr;
    initialized_ = false;
}

// ---- Displays -------------------------------------------------------------------------------------------------------

uint32_t WindowSystem::display_list(sl_display* out, uint32_t capacity) const {
    // Display ids are 32-bit, so the platform writes straight into the handles.
    static_assert(sizeof(sl_display) == sizeof(uint32_t));
    uint32_t ids[16];
    const uint32_t count = platform::displays(ids, 16);
    for (uint32_t i = 0; out && i < capacity && i < count && i < 16; ++i)
        out[i] = sl_display{ids[i]};
    return count;
}

sl_result WindowSystem::display_info(sl_display display, sl_display_info* out) const {
    if (!out)
        return SL_ERROR_INVALID_ARGUMENT;
    platform::DisplayInfo info;
    if (!platform::display_info(display.id, &info))
        return SL_ERROR_NOT_FOUND;
    *out = sl_display_info{};
    static_assert(sizeof(out->name) == sizeof(info.name));
    std::memcpy(out->name, info.name, sizeof(out->name));
    out->x = info.x;
    out->y = info.y;
    out->width = info.width;
    out->height = info.height;
    out->pixel_width = info.pixel_width;
    out->pixel_height = info.pixel_height;
    out->refresh_rate = info.refresh;
    out->content_scale = info.content_scale;
    out->vrr = static_cast<sl_display_vrr>(info.vrr);
    return SL_OK;
}

// ---- Windows --------------------------------------------------------------------------------------------------------

sl_window WindowSystem::create(const sl_window_desc& desc) {
    const bool is_virtual = (desc.flags & SL_WINDOW_VIRTUAL) != 0;
    if (!valid_mode(desc.mode) || !valid_pacing(desc.pacing) || !valid_limit(desc.frame_limit) ||
        !valid_limit(desc.refresh_rate) ||
        (desc.flags & ~(SL_WINDOW_NO_HIGH_DPI | SL_WINDOW_FIXED_SIZE | SL_WINDOW_VIRTUAL)) != 0) {
        SL_ERROR(log_module, "invalid window descriptor");
        return {0};
    }
    const uint32_t width = desc.width ? desc.width : 1280;
    const uint32_t height = desc.height ? desc.height : desc.width ? desc.width * 3 / 4 : 960;
    if (is_virtual && (width > max_virtual_size || height > max_virtual_size || !height)) {
        SL_ERROR(log_module, "a virtual window of %u x %u pixels", width, height);
        return {0};
    }
    platform::DisplayInfo display;
    const uint32_t display_id = desc.display.id ? desc.display.id : platform::primary_display();
    if (!is_virtual && !platform::display_info(display_id, &display)) {
        SL_ERROR(log_module, "no display %u", display_id);
        return {0};
    }
    if (windows_.size() == SL_WINDOW_MAX) {
        SL_ERROR(log_module, "%u windows are open already", SL_WINDOW_MAX);
        return {0};
    }
    uint32_t platform_id = 0;
    if (!is_virtual) {
        platform::WindowDesc pd{};
        pd.title = desc.title ? desc.title : "sonarlib";
        pd.width = width;
        pd.height = height;
        pd.mode = to_platform(desc.mode);
        pd.display = display_id;
        pd.high_dpi = (desc.flags & SL_WINDOW_NO_HIGH_DPI) == 0;
        pd.resizable = (desc.flags & SL_WINDOW_FIXED_SIZE) == 0;
        platform_id = platform::create_window(pd);
        if (!platform_id)
            return {0};
    }
    const uint32_t id = windows_.create(platform_id);
    Window* w = windows_.get(id);
    if (!w) {
        if (platform_id)
            platform::destroy_window(platform_id);
        return {0};
    }
    if (is_virtual) {
        w->is_virtual = true;
        w->width = width;
        w->height = height;
        w->refresh = sl_rate_is_valid(desc.refresh_rate) ? desc.refresh_rate : sl_rate{60, 1};
        w->vrr = SL_DISPLAY_VRR_OFF;
    }
    // A new window has no surface to release before its swapchain claims it.
    if (default_gpu_ &&
        (is_virtual ? w->swapchain.attach_offscreen(*default_gpu_, width, height)
                    : w->swapchain.attach(*default_gpu_, platform::native_window(platform_id))) != SL_OK)
        SL_WARN(log_module, "%s %u: no swapchain, it presents through its surface",
                is_virtual ? "virtual window" : "window", is_virtual ? id : platform_id);
    if (!w->swapchain.attached())
        w->surface.reset();
    else if (default_gpu_ == image_device_)
        w->swapchain.set_image(image_, overlay_);
    w->pacing = desc.pacing;
    w->frame_limit = desc.frame_limit;
    refresh_display(*w, true);
    return {id};
}

void WindowSystem::destroy(sl_window window) {
    if (Window* w = windows_.get(window)) {
        w->swapchain.detach();
        if (!w->is_virtual)
            platform::destroy_window(w->id);
        windows_.destroy(window);
    }
}

sl_result WindowSystem::set_mode(sl_window window, sl_window_mode mode, sl_display display) {
    Window* w = windows_.get(window);
    if (!w || !valid_mode(mode))
        return SL_ERROR_INVALID_ARGUMENT;
    if (w->is_virtual)
        return SL_ERROR_UNSUPPORTED;
    platform::DisplayInfo info;
    if (display.id && !platform::display_info(display.id, &info))
        return SL_ERROR_NOT_FOUND;
    const sl_result result = platform::set_window_mode(w->id, to_platform(mode), display.id);
    refresh_display(*w, false);
    return result;
}

sl_result WindowSystem::info(sl_window window, sl_window_info* out) {
    const Window* w = windows_.get(window);
    if (!w || !out)
        return SL_ERROR_INVALID_ARGUMENT;
    platform::WindowState state{};
    if (w->is_virtual) {
        state.width = state.pixel_width = w->width;
        state.height = state.pixel_height = w->height;
        state.pixel_density = 1.0f;
        state.mode = platform::WindowMode::windowed;
        state.focused = true;
    } else if (!platform::window_state(w->id, &state)) {
        return SL_ERROR_INVALID_ARGUMENT;
    }
    *out = sl_window_info{};
    out->width = state.width;
    out->height = state.height;
    out->pixel_width = state.pixel_width;
    out->pixel_height = state.pixel_height;
    out->pixel_density = state.pixel_density;
    out->mode = from_platform(state.mode);
    out->display = sl_display{w->display};
    out->refresh_rate = w->refresh;
    out->vrr = w->vrr;
    out->pacing = w->pacing;
    out->frame_limit = w->pacer.plan().limit;
    out->focused = state.focused ? 1 : 0;
    out->minimized = state.minimized ? 1 : 0;
    out->close_requested = w->close_requested ? 1 : 0;
    out->present_wait = w->swap == Pacer::swap_fifo ? 1 : 0;
    return SL_OK;
}

WindowSystem::Window* WindowSystem::find_platform_window(uint32_t id) {
    Window* found = nullptr;
    windows_.for_each([&](uint32_t, Window& w) {
        if (id && w.id == id)
            found = &w;
    });
    return found;
}

void WindowSystem::refresh_display(Window& w, bool force) {
    if (w.is_virtual) { // its display never changes
        if (force)
            replan(w);
        return;
    }
    platform::WindowState state;
    uint32_t display = platform::window_state(w.id, &state) ? state.display : 0;
    if (!display)
        display = w.display;
    platform::DisplayInfo info{};
    const bool known = display && platform::display_info(display, &info);
    const sl_rate refresh = known ? info.refresh : sl_rate{0, 0};
    const bool changed = display != w.display || !sl_rate_equal(refresh, w.refresh) ||
                         sl_rate_is_valid(refresh) != sl_rate_is_valid(w.refresh);
    w.display = display;
    w.refresh = refresh;
    w.vrr = known ? static_cast<sl_display_vrr>(info.vrr) : SL_DISPLAY_VRR_UNKNOWN;
    if (changed || force)
        replan(w);
}

void WindowSystem::replan(Window& w) {
    const Pacer::Plan plan = Pacer::plan(w.pacing, w.target().swap_modes(), w.frame_limit, w.refresh);
    if (plan.swap != w.swap) {
        if (!w.target().set_swap(plan.swap))
            SL_WARN(log_module, "window %u: the target refused swap mode %u", w.id, plan.swap);
        w.swap = plan.swap;
    }
    w.pacer.set_plan(plan);
}

// ---- Events ---------------------------------------------------------------------------------------------------------

WindowSystem::Device* WindowSystem::find_device(uint64_t backend_id) {
    for (Device& d : devices_)
        if (d.backend_id == backend_id)
            return &d;
    return nullptr;
}

void WindowSystem::attach(Device& d, uint64_t time_ns) {
    sl_input_device_desc desc{};
    desc.kind = d.kind;
    desc.caps = d.caps;
    desc.backend_id = d.backend_id;
    desc.persistent_id = d.persistent_id;
    d.input = sl_input_device_add(&desc, time_ns);
    if (!d.input.id)
        return;
    sl_input_event held[max_snapshot];
    const uint32_t count = platform::device_snapshot(d.backend_id, time_ns, held, max_snapshot);
    for (uint32_t i = 0; i < count; ++i)
        sl_input_device_event(d.input, &held[i]);
}

sl_result WindowSystem::pump() {
    // Input started, or started again, since the last pump: every device joins it.
    const uint64_t generation = input_generation();
    if (generation != input_generation_) {
        input_generation_ = generation;
        if (sl_input_is_initialized()) {
            const uint64_t now = TimeMap::now().rt_now;
            for (Device& d : devices_)
                if (d.backend_id)
                    attach(d, now);
        }
    }

    platform::Event events[poll_batch];
    for (uint32_t poll = 0; poll < max_polls; ++poll) {
        const uint32_t count = platform::poll(events, poll_batch);
        // Sampled after the poll, so no event is younger than host_now.
        const TimeMap map = TimeMap::now();
        for (uint32_t i = 0; i < count; ++i) {
            const platform::Event& e = events[i];
            switch (e.kind) {
            case platform::EventKind::device_added: {
                Device* d = find_device(e.device);
                if (!d)
                    d = find_device(0);
                if (!d) {
                    SL_WARN(log_module, "more than %u devices; ignoring one", max_devices);
                    break;
                }
                if (d->backend_id == e.device && d->input.id)
                    sl_input_device_remove(d->input, map.rt_now);
                *d = Device{e.device, e.device_kind, e.caps, e.persistent_id, {0}};
                attach(*d, map.rt_now);
                break;
            }
            case platform::EventKind::device_removed:
                if (Device* d = find_device(e.device)) {
                    if (d->input.id)
                        sl_input_device_remove(d->input, map.rt_now);
                    *d = Device{};
                }
                break;
            case platform::EventKind::input:
                if (const Device* d = find_device(e.device); d && d->input.id) {
                    sl_input_event event = e.input;
                    event.time_ns = map(event.time_ns);
                    sl_input_device_event(d->input, &event);
                }
                break;
            case platform::EventKind::window_close:
                if (Window* w = find_platform_window(e.window))
                    w->close_requested = true;
                break;
            case platform::EventKind::window_display:
                if (Window* w = find_platform_window(e.window))
                    refresh_display(*w, false);
                break;
            case platform::EventKind::displays_changed:
                windows_.for_each([this](uint32_t, Window& w) { refresh_display(w, false); });
                break;
            case platform::EventKind::quit: quit_ = true; break;
            }
        }
        if (count < poll_batch)
            break;
    }
    sl_input_update();
    return SL_OK;
}

void WindowSystem::rumble(sl_input_device device, uint64_t backend_id, float intensity) {
    const Device* d = find_device(backend_id);
    if (backend_id && d && d->input.id == device.id)
        platform::rumble(backend_id, intensity);
}

// ---- Presentation ---------------------------------------------------------------------------------------------------

sl_result WindowSystem::set_pacing(sl_window window, sl_pacing pacing, sl_rate frame_limit) {
    Window* w = windows_.get(window);
    if (!w || !valid_pacing(pacing) || !valid_limit(frame_limit))
        return SL_ERROR_INVALID_ARGUMENT;
    w->pacing = pacing;
    w->frame_limit = frame_limit;
    replan(*w);
    w->pacer.restart();
    return SL_OK;
}

uint64_t WindowSystem::frame_begin(sl_window window) {
    Window* w = windows_.get(window);
    if (!w)
        return 0;
    // Settings that rebuild what frames use change between frames, all together.
    settings_apply(SL_SETTING_APPLY_FRAME);
    return w->pacer.wait_for_present();
}

sl_result WindowSystem::present(sl_window window, float alpha) {
    Window* w = windows_.get(window);
    if (!w)
        return SL_ERROR_INVALID_ARGUMENT;
    const uint64_t submit = w->pacer.clock().now();
    const bool ok = w->target().present();
    w->pacer.presented(submit, w->pacer.clock().now(), alpha);
    return ok ? SL_OK : SL_ERROR_IO;
}

uint32_t WindowSystem::frame_records(sl_window window, sl_frame_record* out, uint32_t capacity) const {
    const Window* w = windows_.get(window);
    return w ? w->pacer.records(out, capacity) : 0;
}

sl_result WindowSystem::read_pixels(sl_window window, void* out, uint32_t row_bytes) {
    Window* w = windows_.get(window);
    if (!w || !out)
        return SL_ERROR_INVALID_ARGUMENT;
    if (!w->is_virtual)
        return SL_ERROR_UNSUPPORTED;
    const uint32_t tight = w->width * 4;
    if (row_bytes == 0)
        row_bytes = tight;
    if (row_bytes < tight)
        return SL_ERROR_INVALID_ARGUMENT;
    if (w->swapchain.read_pixels(out, row_bytes))
        return SL_OK;
    // Nothing drawn on a device: black.
    auto* rows = static_cast<uint8_t*>(out);
    for (uint32_t y = 0; y < w->height; ++y) {
        uint8_t* row = rows + size_t{y} * row_bytes;
        std::memset(row, 0, tight);
        for (uint32_t x = 0; x < w->width; ++x)
            row[x * 4 + 3] = 0xff;
    }
    return SL_OK;
}

gpu::Device* WindowSystem::gpu_device(sl_window window) const {
    const Window* w = windows_.get(window);
    return w ? w->swapchain.device() : nullptr;
}

sl_result WindowSystem::set_gpu_device(sl_window window, gpu::Device* device) {
    Window* w = windows_.get(window);
    return w ? move_to(*w, device) : SL_ERROR_INVALID_ARGUMENT;
}

sl_result WindowSystem::move_to(Window& w, gpu::Device* device) {
    w.swapchain.detach();
    sl_result result = SL_OK;
    if (device) {
        result = attach_swapchain(w, *device);
        if (result != SL_OK)
            SL_WARN(log_module, "window %u: no swapchain, it keeps its surface", w.id);
    }
    if (!w.swapchain.attached())
        w.surface.reset();
    else if (device == image_device_)
        w.swapchain.set_image(image_, overlay_);
    w.swap = 0; // the new target has no swap mode set
    replan(w);
    return result;
}

sl_result WindowSystem::attach_swapchain(Window& w, gpu::Device& device) {
    if (w.is_virtual)
        return w.swapchain.attach_offscreen(device, w.width, w.height);
    // A window presents through one of the two: the surface goes before the swapchain claims the window.
    return platform::surface_release(w.id) ? w.swapchain.attach(device, platform::native_window(w.id))
                                           : SL_ERROR_UNSUPPORTED;
}

void WindowSystem::set_gpu_image(gpu::Device* device, gpu::Texture* image, SwapchainOverlay* overlay) {
    image_device_ = image || overlay ? device : nullptr;
    image_ = image_device_ ? image : nullptr;
    overlay_ = image_device_ ? overlay : nullptr;
    windows_.for_each([&](uint32_t, Window& w) {
        if (!w.swapchain.attached())
            return;
        if (w.swapchain.device() == image_device_)
            w.swapchain.set_image(image_, overlay_);
        else
            w.swapchain.set_image(nullptr);
    });
}

void WindowSystem::attach_gpu_device(gpu::Device* device) {
    default_gpu_ = device;
    windows_.for_each([&](uint32_t, Window& w) {
        if (w.swapchain.device() != device)
            (void)move_to(w, device); // logs a refusal
    });
}

void WindowSystem::drop_gpu_device(gpu::Device* device) {
    if (!device)
        return;
    windows_.for_each([&](uint32_t, Window& w) {
        if (w.swapchain.device() == device)
            (void)move_to(w, nullptr);
    });
    if (default_gpu_ == device)
        default_gpu_ = nullptr;
    if (image_device_ == device) {
        image_device_ = nullptr;
        image_ = nullptr;
        overlay_ = nullptr;
    }
}

} // namespace sonar
