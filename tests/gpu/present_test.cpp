// SPDX-License-Identifier: GPL-3.0-or-later
// Windows presenting through a GPU swapchain: the swapchain target's swap modes, presents and failing presents on a
// bare SDL window, then window system windows created on a device, moved back to their software surface and to a
// device again, and the GPU sink's main target following a window bound to the settings through a resize and into
// fullscreen. Needs a GPU and a video driver that can present with it: SDL's offscreen driver, which needs a Vulkan
// driver with headless surfaces such as lavapipe, so that no window appears on the desktop. SONAR_GPU_TEST_VIDEO_DRIVER
// names another (wayland or x11, to watch the windows).
#include <sonar/render.h>
#include <sonar/runtime.h>
#include <sonar/settings.h>
#include <sonar/window.h>

#include <sonar/base/math.hpp>

#include <gpu/device.hpp>

#include "runtime/swapchain_target.hpp"
#include "runtime/window.hpp"

#include "sl_test.hpp"

#include <SDL3/SDL.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace gpu = sonar::gpu;

namespace {

const char* video_driver() {
    const char* name = std::getenv("SONAR_GPU_TEST_VIDEO_DRIVER");
    return name && *name ? name : "offscreen";
}

gpu::Device* open() {
    gpu::DeviceDesc desc{};
    desc.backend = gpu::Backend::sdlgpu;
    desc.debug = true;
    gpu::Device* device = nullptr;
    REQUIRE_EQ(gpu::create_device(desc, &device), SL_OK);
    REQUIRE(device != nullptr);
    return device;
}

// Counts the window module's reports of presents failing and working again, with the console quiet meanwhile.
class PresentReports {
  public:
    PresentReports() {
        REQUIRE_EQ(sl_log_add_sink(on_record, &counts_, &sink_), SL_OK);
        sl_log_set_console(0);
    }
    ~PresentReports() {
        sl_log_set_console(1);
        sl_log_remove_sink(sink_);
    }
    PresentReports(const PresentReports&) = delete;
    PresentReports& operator=(const PresentReports&) = delete;
    int failing() const { return counts_.failing; }
    int working() const { return counts_.working; }

  private:
    struct Counts {
        int failing = 0, working = 0;
    };
    static void on_record(void* user, const sl_log_record* record) {
        Counts& counts = *static_cast<Counts*>(user);
        if (std::strcmp(record->module, "window") != 0)
            return;
        if (record->level == SL_LOG_ERROR && std::strstr(record->message, "presents failed"))
            ++counts.failing;
        if (record->level == SL_LOG_INFO && std::strstr(record->message, "presents work again"))
            ++counts.working;
    }
    Counts counts_;
    sl_log_sink sink_{};
};

} // namespace

TEST_CASE("gpu present: a swapchain target's modes and presents") {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, video_driver());
    REQUIRE(SDL_InitSubSystem(SDL_INIT_VIDEO));
    SDL_Window* window = SDL_CreateWindow("gpu present test", 160, 120, 0);
    REQUIRE(window != nullptr);
    gpu::Device* device = open();
    {
        sonar::SwapchainTarget target;
        CHECK(!target.attached());
        CHECK(!target.present());
        CHECK_EQ(target.attach(*device, nullptr), SL_ERROR_INVALID_ARGUMENT);
        REQUIRE_EQ(target.attach(*device, window), SL_OK);
        CHECK(target.attached());
        // FIFO always; the others as the driver offers them, in the pacer's bits.
        const uint32_t modes = device->present_modes(window);
        CHECK((modes & gpu::present_vsync) != 0);
        uint32_t swaps = sonar::Pacer::swap_fifo;
        if (modes & gpu::present_mailbox)
            swaps |= sonar::Pacer::swap_mailbox;
        if (modes & gpu::present_immediate)
            swaps |= sonar::Pacer::swap_immediate;
        CHECK_EQ(target.swap_modes(), swaps);
        CHECK(gpu::format_info(device->swapchain_format(window)).block_bytes == 4);

        // A second claim of the same window is refused.
        sonar::SwapchainTarget other;
        CHECK_EQ(other.attach(*device, window), SL_ERROR_INVALID_ARGUMENT);

        for (uint32_t swap : {sonar::Pacer::swap_immediate, sonar::Pacer::swap_mailbox, sonar::Pacer::swap_fifo}) {
            if (!(swaps & swap)) {
                CHECK(!target.set_swap(swap));
                continue;
            }
            CHECK(target.set_swap(swap));
            for (int frame = 0; frame < 3; ++frame)
                CHECK(target.present());
        }
        CHECK(!target.set_swap(0));
        CHECK(!target.set_swap(sonar::Pacer::swap_fifo | sonar::Pacer::swap_mailbox));
        target.detach();
        CHECK(!target.attached());
        CHECK_EQ(target.swap_modes(), 0u);
        CHECK_EQ(device->present_modes(window), 0u);
        // Claimed again after the release; the target's destructor releases it.
        REQUIRE_EQ(target.attach(*device, window), SL_OK);
        CHECK(target.present());
    }
    CHECK_EQ(device->present_modes(window), 0u);
    CHECK_EQ(device->live_objects(), 0u);
    device->destroy();
    SDL_DestroyWindow(window);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
}

TEST_CASE("gpu present: presents that keep failing are reported once and tried once in a while") {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, video_driver());
    REQUIRE(SDL_InitSubSystem(SDL_INIT_VIDEO));
    SDL_Window* window = SDL_CreateWindow("gpu present test", 160, 120, 0);
    REQUIRE(window != nullptr);
    gpu::Device* device = open();
    {
        const PresentReports reports;
        sonar::SwapchainTarget target;
        REQUIRE_EQ(target.attach(*device, window), SL_OK);
        CHECK(target.present());
        CHECK(target.shown());
        // The swapchain dropped behind the target's back: each present fails and shows nothing, reported once.
        device->release_window(window);
        constexpr uint32_t every = sonar::SwapchainTarget::retry_every;
        for (uint32_t i = 0; i < every * 3 + 5; ++i) {
            CHECK(!target.present());
            CHECK(!target.shown());
        }
        CHECK_EQ(reports.failing(), 1);
        // A swapchain again: presents keep failing until the next try, every - 5 later, then work.
        REQUIRE_EQ(device->claim_window(window), SL_OK);
        uint32_t failed = 0;
        while (failed < every && !target.present())
            ++failed;
        CHECK_EQ(failed, every - 5);
        CHECK(target.shown());
        CHECK_EQ(reports.working(), 1);
        CHECK(target.present());
        CHECK_EQ(reports.failing(), 1);
    }
    CHECK_EQ(device->live_objects(), 0u);
    device->destroy();
    SDL_DestroyWindow(window);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
}

TEST_CASE("gpu present: a window moves to a swapchain and back") {
    sl_init_desc init{};
    init.log_level = SL_LOG_WARN;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    sl_window_init_desc window_init{};
    window_init.video_driver = video_driver();
    REQUIRE_EQ(sl_window_init(&window_init), SL_OK);
    sonar::WindowSystem* windows = sonar::window_system();
    REQUIRE(windows != nullptr);
    // The device after the window system, so it shares the system's video driver.
    gpu::Device* device = open();
    windows->set_default_gpu_device(device);
    sl_window_desc desc{};
    desc.title = "gpu present test";
    desc.width = 160;
    desc.height = 120;
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    REQUIRE(windows->gpu_device(window) == device);
    windows->set_default_gpu_device(nullptr);
    const sl_window plain = sl_window_create(&desc);
    REQUIRE(plain.id != 0);
    CHECK(windows->gpu_device(plain) == nullptr);
    CHECK_EQ(windows->set_gpu_device(sl_window{0xDEAD}, device), SL_ERROR_INVALID_ARGUMENT);
    CHECK(windows->gpu_device(sl_window{0xDEAD}) == nullptr);

    sl_window_info info{};
    REQUIRE_EQ(sl_window_get_info(window, &info), SL_OK);
    CHECK_EQ(info.present_wait, 1); // vsync pacing on the swapchain's FIFO
    // Frames present through the swapchain and are recorded as before.
    CHECK_EQ(sl_window_set_pacing(window, SL_WINDOW_PACING_IMMEDIATE, sl_rate{0, 0}), SL_OK);
    for (int frame = 0; frame < 4; ++frame) {
        CHECK(sl_window_frame_begin(window) != 0);
        CHECK_EQ(sl_window_present(window, 0.5f), SL_OK);
    }
    CHECK_EQ(sl_window_set_pacing(window, SL_WINDOW_PACING_VSYNC, sl_rate{0, 0}), SL_OK);
    REQUIRE_EQ(sl_window_get_info(window, &info), SL_OK);
    CHECK_EQ(info.present_wait, 1);
    CHECK(sl_window_frame_begin(window) != 0);
    CHECK_EQ(sl_window_present(window, 1.0f), SL_OK);
    sl_window_frame_record records[8];
    CHECK_EQ(sl_window_frame_records(window, records, 8), 5u);

    // Back to the software surface, and to the swapchain again. A window that made a surface takes a swapchain on
    // X11; on Wayland the driver may refuse, and the window then keeps presenting through its surface.
    REQUIRE_EQ(windows->set_gpu_device(window, nullptr), SL_OK);
    CHECK(windows->gpu_device(window) == nullptr);
    CHECK(sl_window_frame_begin(window) != 0);
    CHECK_EQ(sl_window_present(window, 0.0f), SL_OK);
    for (sl_window w : {window, plain}) {
        const sl_result moved = windows->set_gpu_device(w, device);
        CHECK(moved == SL_OK || moved == SL_ERROR_UNSUPPORTED);
        CHECK(windows->gpu_device(w) == (moved == SL_OK ? device : nullptr));
        CHECK(sl_window_frame_begin(w) != 0);
        CHECK_EQ(sl_window_present(w, 0.0f), SL_OK);
    }

    // Destroying the windows releases their swapchains before the device goes.
    sl_window_destroy(plain);
    sl_window_destroy(window);
    CHECK_EQ(device->live_objects(), 0u);
    device->destroy();
    sl_shutdown();
}

TEST_CASE("gpu present: sl_shutdown releases swapchains") {
    sl_init_desc init{};
    init.log_level = SL_LOG_WARN;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    sl_window_init_desc window_init{};
    window_init.video_driver = video_driver();
    REQUIRE_EQ(sl_window_init(&window_init), SL_OK);
    gpu::Device* device = open();
    sonar::window_system()->set_default_gpu_device(device);
    sl_window_desc desc{};
    desc.width = 64;
    desc.height = 64;
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    REQUIRE(sonar::window_system()->gpu_device(window) == device);
    sl_window_info info{};
    REQUIRE_EQ(sl_window_get_info(window, &info), SL_OK);
    CHECK_EQ(info.present_wait, 1);
    CHECK(sl_window_frame_begin(window) != 0);
    CHECK_EQ(sl_window_present(window, 0.0f), SL_OK);
    sl_shutdown();
    CHECK(sonar::window_system() == nullptr);
    device->destroy();
}

// The sizes are the offscreen driver's, which applies a resize at once and whose one display is 1024 x 768. On a
// display's driver the window manager decides them, and a size it changes fails here.
TEST_CASE("gpu present: the main target follows a platform window") {
    sl_init_desc init{};
    init.log_level = SL_LOG_WARN;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    sl_window_init_desc window_init{};
    window_init.video_driver = video_driver();
    REQUIRE_EQ(sl_window_init(&window_init), SL_OK);
    sl_render_desc render{};
    render.sink = SL_RENDER_SINK_GPU;
    render.width = 640;
    render.height = 480;
    render.pipeline_cache = "";
    // One present in flight, which SDL_GPU takes: the sink says nothing of it, and presents go on as before.
    render.frames_in_flight = 1;
    struct Kept {
        static void count(void* user, const sl_log_record* record) {
            if (std::strstr(record->message, "frames in flight"))
                ++*static_cast<int*>(user);
        }
    };
    int kept = 0;
    sl_log_sink sink{};
    REQUIRE_EQ(sl_log_add_sink(&Kept::count, &kept, &sink), SL_OK);
    REQUIRE_EQ(sl_render_init(&render), SL_OK);
    sl_log_remove_sink(sink);
    CHECK_EQ(kept, 0);
    sl_window_desc desc{};
    desc.title = "gpu present test";
    desc.width = 640;
    desc.height = 480;
    desc.pacing = SL_WINDOW_PACING_IMMEDIATE;
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);

    // A pass of a port's main loop, with a frame of one cleared view.
    const auto pass = [window] {
        CHECK_EQ(sl_window_pump(), SL_OK);
        REQUIRE(sl_window_frame_begin(window) != 0);
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        sl_view_desc view{};
        view.camera.view = sonar::Mat34{};
        view.camera.projection = sonar::Mat44{};
        view.flags = SL_VIEW_CLEAR_COLOR;
        view.clear_color = {1.0f, 0.0f, 0.0f, 1.0f};
        (void)sl_frame_view(frame, &view);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
    };
    // Whether the window has the size, in pixels.
    const auto has = [window](uint32_t width, uint32_t height) {
        sl_window_info info{};
        REQUIRE_EQ(sl_window_get_info(window, &info), SL_OK);
        return info.pixel_width == width && info.pixel_height == height;
    };
    const auto target_is = [](uint32_t width, uint32_t height) {
        uint32_t w = 0, h = 0;
        REQUIRE_EQ(sl_render_get_target_size(&w, &h), SL_OK);
        return w == width && h == height;
    };

    REQUIRE(has(640, 480));
    pass();
    CHECK(target_is(640, 480));

    // A resize: 16:9 from the present after the window shows it.
    REQUIRE_EQ(sl_window_set_size(window, 854, 480), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);
    REQUIRE(has(854, 480));
    CHECK(target_is(640, 480));
    pass();
    CHECK(target_is(854, 480));

    // Borderless fullscreen, which the next frame applies: the display's 1024 x 768, whose box the target follows at
    // its own size.
    const sl_setting mode = sl_settings_find("sonar.video.mode");
    REQUIRE(mode.id != 0);
    REQUIRE_EQ(sl_settings_set_choice(mode, SL_WINDOW_BORDERLESS), SL_OK);
    for (int i = 0; i < 8 && !has(1024, 768); ++i)
        pass();
    REQUIRE(has(1024, 768));
    pass();
    CHECK(target_is(1024, 768));

    sl_shutdown();
}
