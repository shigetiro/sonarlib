// Virtual windows (window.h, SL_WINDOW_VIRTUAL) presenting the GPU sink's main target, headless: no platform
// window opens. A 16 x 16 target letterboxed into windows of other shapes, windows made before and after the
// sink, the 2D layer (SL_TARGET_LAYER) drawn over it at the window's resolution and placed by its anchors, and the
// overlay drawn over the letterboxed frame. Needs a GPU.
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

    static void start_render(uint32_t aspect_width = 0, uint32_t aspect_height = 0) {
        sl_render_desc desc{};
        desc.sink = SL_RENDER_SINK_GPU;
        desc.width = desc.height = size;
        desc.pipeline_cache = "";
        desc.aspect_width = aspect_width;
        desc.aspect_height = aspect_height;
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

// A view with an identity camera, so positions are clip coordinates, clearing its color.
sl_view_desc view(sl_vec4 clear, uint32_t target = SL_TARGET_MAIN) {
    sl_view_desc v{};
    v.camera.view = sonar::Mat34{};
    v.camera.projection = sonar::Mat44{};
    v.flags = SL_VIEW_CLEAR_COLOR;
    v.clear_color = clear;
    v.target = target;
    return v;
}

// One frame of a full view cleared to red, presented by the sink.
void render_red() {
    sl_frame* frame = sl_frame_begin();
    REQUIRE(frame != nullptr);
    const sl_view_desc v = view({1.0f, 0.0f, 0.0f, 1.0f});
    (void)sl_frame_view(frame, &v);
    REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    REQUIRE_EQ(sl_render_present(1.0f, nullptr), SL_OK);
}

// A rectangle in clip space, wound counter-clockwise.
sl_mesh quad(float x0, float y0, float x1, float y1) {
    static const sl_vertex_attribute position[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0}};
    const float v[] = {x0, y0, 0.5f, x1, y0, 0.5f, x1, y1, 0.5f, x0, y0, 0.5f, x1, y1, 0.5f, x0, y1, 0.5f};
    sl_mesh_desc desc{};
    desc.vertex_count = 6;
    desc.vertex_stride = 12;
    desc.attributes = position;
    desc.attribute_count = 1;
    desc.primitive = SL_PRIMITIVE_TRIANGLES;
    desc.vertices = v;
    const sl_mesh m = sl_mesh_create(&desc);
    REQUIRE(m.id != 0);
    return m;
}

sl_material opaque() {
    sl_material_desc desc{};
    desc.blend = SL_BLEND_OPAQUE;
    desc.cull = SL_CULL_BACK;
    const sl_material m = sl_material_create(&desc);
    REQUIRE(m.id != 0);
    return m;
}

void draw(sl_frame* frame, sl_view v, sl_mesh mesh, sl_material material, sl_vec4 color,
          sl_anchor anchor = SL_ANCHOR_CENTER) {
    sl_draw_desc desc{};
    desc.mesh = mesh;
    desc.material = material;
    desc.color = color;
    desc.anchor = anchor;
    REQUIRE_EQ(sl_draw(frame, v, &desc), SL_OK);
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

TEST_CASE("gpu window: the 2D layer draws over the main target at the window's resolution") {
    Library lib;
    Library::start_render();
    // The 16 x 16 target is letterboxed into the middle 32 x 32, two window pixels a side for each logical pixel.
    constexpr uint32_t width = 64, height = 32;
    const sl_window window = virtual_window(width, height);
    const sl_mesh sliver = quad(-1.0f, -1.0f, -0.875f, 1.0f); // half a logical column of the layer view
    const sl_material material = opaque();

    for (int i = 0; i < 2; ++i) { // a window of a format submit has not seen draws once the next submit makes it
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc main = view({1.0f, 0.0f, 0.0f, 1.0f});
        (void)sl_frame_view(frame, &main);
        sl_view_desc layer = view({0.0f, 1.0f, 0.0f, 1.0f}, SL_TARGET_LAYER);
        layer.viewport = {4.0f, 4.0f, 8.0f, 8.0f, 0.0f, 0.0f};
        const sl_view l = sl_frame_view(frame, &layer);
        REQUIRE(l.id != 0);
        draw(frame, l, sliver, material, {0.0f, 0.0f, 1.0f, 1.0f});
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f, nullptr), SL_OK);
        present(window);
    }
    const Pixels p(window, width, height);
    CHECK_PIXEL(p, 8, 16, 0, 0, 0, 255);    // the bar
    CHECK_PIXEL(p, 20, 4, 255, 0, 0, 255);  // the main target
    CHECK_PIXEL(p, 30, 12, 0, 255, 0, 255); // the layer's clear: logical 4 to 12, window 24 to 40
    CHECK_PIXEL(p, 39, 23, 0, 255, 0, 255);
    CHECK_PIXEL(p, 40, 16, 255, 0, 0, 255);
    CHECK_PIXEL(p, 24, 16, 0, 0, 255, 255); // the sliver: one window column, half a logical one
    CHECK_PIXEL(p, 25, 16, 0, 255, 0, 255);

    // The main target holds none of it.
    uint8_t target[size * size * 4];
    REQUIRE_EQ(sl_render_read_pixels(target, 0), SL_OK);
    const uint8_t* middle = target + (size_t{8} * size + 8) * 4;
    CHECK(near({middle[0], middle[1], middle[2], middle[3]}, {255, 0, 0, 255}));
}

TEST_CASE("gpu window: the 2D layer is placed by its anchors on a wider display") {
    Library lib;
    Library::start_render(2, 1); // 32 x 16 logical, two window pixels a side in a 64 x 32 window
    constexpr uint32_t width = 64, height = 32;
    const sl_window window = virtual_window(width, height);
    const sl_mesh left_edge = quad(-1.0f, -1.0f, -0.5f, 1.0f); // logical columns 0 to 4
    const sl_material material = opaque();

    for (int i = 0; i < 2; ++i) {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc main = view({1.0f, 0.0f, 0.0f, 1.0f});
        (void)sl_frame_view(frame, &main);
        sl_view_desc left = view({0.0f, 1.0f, 0.0f, 1.0f}, SL_TARGET_LAYER);
        left.anchor = SL_ANCHOR_LEFT;
        left.viewport = {0.0f, 0.0f, 4.0f, 8.0f, 0.0f, 0.0f};
        (void)sl_frame_view(frame, &left);
        sl_view_desc right = view({0.0f, 0.0f, 1.0f, 1.0f}, SL_TARGET_LAYER);
        right.anchor = SL_ANCHOR_RIGHT;
        right.viewport = {12.0f, 0.0f, 4.0f, 8.0f, 0.0f, 0.0f};
        (void)sl_frame_view(frame, &right);
        // Stretched, with no clear: a draw keeps its logical width, moved by its own anchor.
        sl_view_desc stretched = view({}, SL_TARGET_LAYER);
        stretched.flags = 0;
        stretched.anchor = SL_ANCHOR_STRETCH;
        stretched.viewport = {0.0f, 8.0f, 16.0f, 8.0f, 0.0f, 0.0f};
        const sl_view s = sl_frame_view(frame, &stretched);
        draw(frame, s, left_edge, material, {1.0f, 1.0f, 0.0f, 1.0f}, SL_ANCHOR_RIGHT);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f, nullptr), SL_OK);
        present(window);
    }
    const Pixels p(window, width, height);
    CHECK_PIXEL(p, 4, 8, 0, 255, 0, 255);  // left: display columns 0 to 4
    CHECK_PIXEL(p, 12, 8, 0, 0, 0, 255);   // outside the main view
    CHECK_PIXEL(p, 20, 8, 255, 0, 0, 255); // the main view: display columns 8 to 24
    CHECK_PIXEL(p, 60, 8, 0, 0, 255, 255); // right: display columns 28 to 32
    CHECK_PIXEL(p, 52, 8, 0, 0, 0, 255);
    CHECK_PIXEL(p, 34, 24, 255, 255, 0, 255); // the draw: display columns 16 to 20 of the stretched rows
    CHECK_PIXEL(p, 30, 24, 255, 0, 0, 255);
    CHECK_PIXEL(p, 42, 24, 255, 0, 0, 255);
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
