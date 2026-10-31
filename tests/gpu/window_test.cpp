// Virtual windows (window.h, SL_WINDOW_VIRTUAL) presenting the GPU sink's main target, headless: no platform
// window opens. A 16 x 16 target letterboxed into windows of other shapes, windows made before and after the
// sink, and the overlay drawn over the letterboxed frame. Needs a GPU.
//
// SDL's GPU device needs a video driver with Vulkan, so not "dummy": SONAR_GPU_TEST_VIDEO_DRIVER names one, such
// as "offscreen" on lavapipe, else the platform's default runs. Either way no window appears: virtual windows have
// none.
#include <sonar/render.h>
#include <sonar/sonar.h>
#include <sonar/window.h>
#if SONAR_TEST_UI
#include <sonar/ui.h>
#endif

#include <sonar/base/math.hpp>

#include "sl_test.hpp"

#include <cstdint>
#include <cstdlib>
#include <vector>

namespace {

constexpr uint32_t size = 16;

struct Rgba {
    int r, g, b, a;
};

class Library {
  public:
    Library() {
        sl_init_desc init{};
        init.api_version = SL_API_VERSION;
        init.app_name = "gpu-window-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        sl_window_init_desc windows{};
        const char* driver = std::getenv("SONAR_GPU_TEST_VIDEO_DRIVER");
        windows.video_driver = driver && *driver ? driver : nullptr;
        REQUIRE_EQ(sl_window_init(&windows), SL_OK);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    static void start_render() {
        sl_render_desc desc{};
        desc.sink = SL_RENDER_SINK_GPU;
        desc.width = desc.height = size;
        desc.pipeline_cache = "";
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    }
};

sl_window virtual_window(uint32_t width, uint32_t height) {
    sl_window_desc desc{};
    desc.flags = SL_WINDOW_VIRTUAL;
    desc.width = width;
    desc.height = height;
    desc.pacing = SL_PACING_IMMEDIATE;
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    return window;
}

// A window's latest present.
class Pixels {
  public:
    Pixels(sl_window window, uint32_t width, uint32_t height) : width_(width), data_(size_t{width} * height * 4) {
        REQUIRE_EQ(sl_window_read_pixels(window, data_.data(), 0), SL_OK);
    }
    Rgba at(uint32_t x, uint32_t y) const {
        const uint8_t* p = data_.data() + (size_t{y} * width_ + x) * 4;
        return {p[0], p[1], p[2], p[3]};
    }
    bool operator==(const Pixels& other) const { return data_ == other.data_; }

  private:
    uint32_t width_;
    std::vector<uint8_t> data_;
};

bool near(Rgba a, Rgba b) {
    return std::abs(a.r - b.r) <= 1 && std::abs(a.g - b.g) <= 1 && std::abs(a.b - b.b) <= 1 && std::abs(a.a - b.a) <= 1;
}
#define CHECK_PIXEL(pixels, x, y, ...) CHECK(near((pixels).at(x, y), Rgba{__VA_ARGS__}))

// One frame of a full view cleared to red, presented by the sink.
void render_red() {
    sl_frame* frame = sl_frame_begin();
    REQUIRE(frame != nullptr);
    sl_view_desc v{};
    v.camera.view = sonar::Mat34{};
    v.camera.projection = sonar::Mat44{};
    v.flags = SL_VIEW_CLEAR_COLOR;
    v.clear_color = {1.0f, 0.0f, 0.0f, 1.0f};
    (void)sl_frame_view(frame, &v);
    REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    REQUIRE_EQ(sl_render_present(1.0f, nullptr), SL_OK);
}

void present(sl_window window) {
    CHECK(sl_window_frame_begin(window) != 0);
    REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
}

} // namespace

TEST_CASE("gpu window: a virtual window shows the main target letterboxed") {
    Library lib;
    // Made before the sink: it moves to the sink's device when the sink starts.
    const sl_window wide = virtual_window(2 * size, size);
    Library::start_render();
    // Made after: it starts on the device.
    const sl_window tall = virtual_window(size, 2 * size);

    // Black until a present draws into it.
    const Pixels before(wide, 2 * size, size);
    CHECK_PIXEL(before, 16, 8, 0, 0, 0, 255);

    render_red();
    present(wide);
    present(tall);
    const Pixels w(wide, 2 * size, size);
    CHECK_PIXEL(w, 0, 0, 0, 0, 0, 255);
    CHECK_PIXEL(w, 7, 8, 0, 0, 0, 255);
    CHECK_PIXEL(w, 8, 0, 255, 0, 0, 255);
    CHECK_PIXEL(w, 23, 15, 255, 0, 0, 255);
    CHECK_PIXEL(w, 24, 8, 0, 0, 0, 255);
    CHECK_PIXEL(w, 31, 15, 0, 0, 0, 255);
    const Pixels t(tall, size, 2 * size);
    CHECK_PIXEL(t, 8, 7, 0, 0, 0, 255);
    CHECK_PIXEL(t, 0, 8, 255, 0, 0, 255);
    CHECK_PIXEL(t, 15, 23, 255, 0, 0, 255);
    CHECK_PIXEL(t, 8, 24, 0, 0, 0, 255);

    sl_frame_record records[4];
    CHECK_EQ(sl_window_frame_records(wide, records, 4), 1u);

    // Without the sink it presents black again.
    sl_render_shutdown();
    present(wide);
    const Pixels after(wide, 2 * size, size);
    CHECK_PIXEL(after, 16, 8, 0, 0, 0, 255);
}

#if SONAR_TEST_UI
TEST_CASE("gpu window: the overlay draws over a virtual window") {
    Library lib;
    Library::start_render();
    constexpr uint32_t width = 320, height = 240;
    const sl_window window = virtual_window(width, height);
    REQUIRE_EQ(sl_ui_init(nullptr), SL_OK);

    sl_ui_frame_desc ui{};
    ui.width = width;
    ui.height = height;
    ui.window = window;
    render_red();
    REQUIRE_EQ(sl_ui_frame(&ui), SL_OK); // hidden: draws nothing
    present(window);
    const Pixels hidden(window, width, height);
    CHECK_PIXEL(hidden, 0, 0, 0, 0, 0, 255);
    CHECK_PIXEL(hidden, 160, 120, 255, 0, 0, 255);

    REQUIRE_EQ(sl_ui_show(), SL_OK);
    for (int i = 0; i < 2; ++i) { // ImGui lays a new window out on its second frame
        render_red();
        REQUIRE_EQ(sl_ui_frame(&ui), SL_OK);
        present(window);
    }
    const Pixels shown(window, width, height);
    CHECK(!(shown == hidden));
}
#endif
