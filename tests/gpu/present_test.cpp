// Windows presenting through a GPU swapchain: the swapchain target's swap modes and presents on a bare SDL window,
// then window system windows created on a device, moved back to their software surface and to a device again. Needs a
// GPU and a video driver that can present with it: SDL's offscreen driver, which needs a Vulkan driver with headless
// surfaces such as lavapipe, so that no window appears on the desktop. SONAR_GPU_TEST_VIDEO_DRIVER names another
// (wayland or x11, to watch the windows).
#include <sonar/runtime.h>
#include <sonar/window.h>

#include <gpu/device.hpp>

#include "runtime/swapchain_target.hpp"
#include "runtime/window.hpp"

#include "sl_test.hpp"

#include <SDL3/SDL.h>

#include <cstdint>
#include <cstdlib>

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

TEST_CASE("gpu present: a window moves to a swapchain and back") {
    sl_init_desc init{};
    init.api_version = SL_API_VERSION;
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
    CHECK_EQ(sl_window_set_pacing(window, SL_PACING_IMMEDIATE, sl_rate{0, 0}), SL_OK);
    for (int frame = 0; frame < 4; ++frame) {
        CHECK(sl_window_frame_begin(window) != 0);
        CHECK_EQ(sl_window_present(window, 0.5f), SL_OK);
    }
    CHECK_EQ(sl_window_set_pacing(window, SL_PACING_VSYNC, sl_rate{0, 0}), SL_OK);
    REQUIRE_EQ(sl_window_get_info(window, &info), SL_OK);
    CHECK_EQ(info.present_wait, 1);
    CHECK(sl_window_frame_begin(window) != 0);
    CHECK_EQ(sl_window_present(window, 1.0f), SL_OK);
    sl_frame_record records[8];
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
    init.api_version = SL_API_VERSION;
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
